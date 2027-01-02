// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/AppArtCache.h"

#include "architecture/TrackedMutex.h"
#include "core/Bits.h"

#include <QBuffer>
#include <QCache>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QRunnable>
#include <QSaveFile>
#include <QSet>
#include <QSize>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>
#include <vector>

namespace dish::source::screen {

namespace {

constexpr std::size_t kEvictWriteThrottleCount = 16U;

int clampedByteCost(const QImage& img) {
    const qsizetype bytes = img.sizeInBytes();
    if (bytes <= 0) { return 1; }
    const auto cap = static_cast<qsizetype>(std::numeric_limits<int>::max());
    return static_cast<int>(std::min(bytes, cap));
}

QSize computeTargetDecodeSize(const QSize& orig, const QSize& requested) {
    if (!orig.isValid() || orig.isEmpty()) { return {}; }
    constexpr int kMaxUnboundedDim = 1024;
    if (!requested.isValid() || requested.isEmpty()) {
        if (orig.width() <= kMaxUnboundedDim && orig.height() <= kMaxUnboundedDim) { return orig; }
        return orig.scaled(kMaxUnboundedDim, kMaxUnboundedDim, Qt::KeepAspectRatio);
    }
    const int reqW = std::clamp(requested.width(), 16, 2048);
    const int reqH = std::clamp(requested.height(), 16, 2048);
    // Do not upscale small artwork unnecessarily beyond source resolution.
    if (orig.width() <= reqW && orig.height() <= reqH) { return orig; }
    return orig.scaled(reqW, reqH, Qt::KeepAspectRatioByExpanding);
}

bool hasCompletePngBytes(const std::uint8_t* raw, std::size_t size) {
    static constexpr std::array<unsigned char, 8> kPngSig = {0x89U, 0x50U, 0x4EU, 0x47U,
                                                             0x0DU, 0x0AU, 0x1AU, 0x0AU};
    if (size < kPngSig.size() + 12U) { return false; }
    if (!std::equal(kPngSig.begin(), kPngSig.end(), raw)) { return false; }

    bool sawIhdr = false;
    bool sawIdat = false;
    std::size_t pos = kPngSig.size();
    while (pos + 12U <= size) {
        const std::uint32_t chunkLen = bits::loadBe32(raw + pos);
        const std::uint64_t next64 =
            static_cast<std::uint64_t>(pos) + 12ULL + static_cast<std::uint64_t>(chunkLen);
        if (next64 > static_cast<std::uint64_t>(size)) { return false; }
        const bool isIhdr = raw[pos + 4U] == 'I' && raw[pos + 5U] == 'H' && raw[pos + 6U] == 'D' &&
                            raw[pos + 7U] == 'R';
        const bool isIdat = raw[pos + 4U] == 'I' && raw[pos + 5U] == 'D' && raw[pos + 6U] == 'A' &&
                            raw[pos + 7U] == 'T';
        const bool isIend = raw[pos + 4U] == 'I' && raw[pos + 5U] == 'E' && raw[pos + 6U] == 'N' &&
                            raw[pos + 7U] == 'D';
        if (pos == kPngSig.size()) {
            if (!isIhdr || chunkLen != 13U) { return false; }
            sawIhdr = true;
        }
        if (isIdat) { sawIdat = true; }
        if (isIend) { return sawIhdr && sawIdat && chunkLen == 0U; }
        pos = static_cast<std::size_t>(next64);
    }
    return false;
}

bool hasCompleteJpegBytes(const std::uint8_t* raw, std::size_t size) {
    // Walk JPEG segments (SOI -> segments -> SOS entropy scan skipping FF 00 stuffing and RST
    // markers -> EOI FF D9). Tolerates trailing padding/MPF bytes after EOI while rejecting
    // truncated scans that libjpeg would otherwise decode partially with grey bottom rows.
    if (size < 4U || raw[0] != 0xFFU || raw[1] != 0xD8U) { return false; }
    bool sawSos = false;
    std::size_t pos = 2U;
    while (pos < size) {
        if (raw[pos] != 0xFFU) { return false; }
        while (pos < size && raw[pos] == 0xFFU) { ++pos; }
        if (pos >= size) { return false; }
        const std::uint8_t marker = raw[pos++];
        if (marker == 0xD9U) { return sawSos; }
        if (marker == 0xD8U) { return false; } // unexpected nested SOI
        if (marker == 0x01U || (marker >= 0xD0U && marker <= 0xD7U)) { continue; }
        if (pos + 2U > size) { return false; }
        const std::uint16_t segLen = bits::loadBe16(raw + pos);
        if (segLen < 2U || static_cast<std::uint64_t>(pos) + segLen > size) { return false; }
        pos += segLen;
        if (marker == 0xDAU) {
            sawSos = true;
            // Scan entropy-coded data until the next non-stuffed, non-RST marker.
            bool foundNextMarker = false;
            while (pos < size) {
                if (raw[pos] != 0xFFU) {
                    ++pos;
                    continue;
                }
                const std::size_t markerStart = pos;
                while (pos < size && raw[pos] == 0xFFU) { ++pos; }
                if (pos >= size) { return false; }
                const std::uint8_t next = raw[pos];
                if (next == 0x00U || (next >= 0xD0U && next <= 0xD7U)) {
                    ++pos;
                    continue;
                }
                if (next == 0xD9U) { return true; }
                pos = markerStart;
                foundNextMarker = true;
                break;
            }
            if (!foundNextMarker) { return false; }
        }
    }
    return false;
}

bool skipGifSubBlocks(const std::uint8_t* raw, std::size_t size, std::size_t& pos) {
    while (pos < size) {
        const std::uint8_t blockLen = raw[pos++];
        if (blockLen == 0U) { return true; }
        if (static_cast<std::size_t>(blockLen) > size - pos) { return false; }
        pos += blockLen;
    }
    return false;
}

bool hasCompleteGifBytes(const std::uint8_t* raw, std::size_t size) {
    if (size < 13U) { return false; }
    const bool isGif87 = raw[0] == 'G' && raw[1] == 'I' && raw[2] == 'F' && raw[3] == '8' &&
                         raw[4] == '7' && raw[5] == 'a';
    const bool isGif89 = raw[0] == 'G' && raw[1] == 'I' && raw[2] == 'F' && raw[3] == '8' &&
                         raw[4] == '9' && raw[5] == 'a';
    if (!isGif87 && !isGif89) { return false; }

    std::size_t pos = 13U;
    if ((raw[10] & 0x80U) != 0U) {
        const std::size_t gctSize = 3U * (std::size_t{1U} << ((raw[10] & 0x07U) + 1U));
        if (gctSize > size - pos) { return false; }
        pos += gctSize;
    }

    bool sawImage = false;
    while (pos < size) {
        const std::uint8_t introducer = raw[pos++];
        if (introducer == 0x3BU) { return sawImage; }
        if (introducer == 0x2CU) {
            if (9U > size - pos) { return false; }
            const std::uint8_t packed = raw[pos + 8U];
            pos += 9U;
            if ((packed & 0x80U) != 0U) {
                const std::size_t lctSize = 3U * (std::size_t{1U} << ((packed & 0x07U) + 1U));
                if (lctSize > size - pos) { return false; }
                pos += lctSize;
            }
            if (pos >= size) { return false; }
            ++pos; // LZW minimum code size
            if (!skipGifSubBlocks(raw, size, pos)) { return false; }
            sawImage = true;
            continue;
        }
        if (introducer == 0x21U) {
            if (pos >= size) { return false; }
            ++pos; // extension label
            if (!skipGifSubBlocks(raw, size, pos)) { return false; }
            continue;
        }
        return false;
    }
    return false;
}

bool hasCompleteWebpBytes(const std::uint8_t* raw, std::size_t size) {
    if (size < 12U) { return false; }
    const bool isRiffWebp = raw[0] == 'R' && raw[1] == 'I' && raw[2] == 'F' && raw[3] == 'F' &&
                            raw[8] == 'W' && raw[9] == 'E' && raw[10] == 'B' && raw[11] == 'P';
    if (!isRiffWebp) { return false; }
    const std::uint32_t riffLen = bits::loadLe32(raw + 4U);
    return riffLen >= 4U && static_cast<std::uint64_t>(size) >= 8ULL + riffLen;
}

bool hasCompleteBmpBytes(const std::uint8_t* raw, std::size_t size) {
    if (size < 26U || raw[0] != 'B' || raw[1] != 'M') { return false; }
    const std::uint32_t fileSize = bits::loadLe32(raw + 2U);
    const std::uint32_t pixelOffset = bits::loadLe32(raw + 10U);
    const std::uint32_t dibSize = bits::loadLe32(raw + 14U);
    if (dibSize < 12U) { return false; }
    const std::uint64_t headerEnd = 14ULL + static_cast<std::uint64_t>(dibSize);
    return static_cast<std::uint64_t>(fileSize) >= headerEnd &&
           static_cast<std::uint64_t>(pixelOffset) >= headerEnd &&
           static_cast<std::uint64_t>(pixelOffset) <= static_cast<std::uint64_t>(fileSize) &&
           static_cast<std::uint64_t>(size) >= static_cast<std::uint64_t>(fileSize);
}

bool hasCompleteIcoBytes(const std::uint8_t* raw, std::size_t size) {
    if (size < 6U) { return false; }
    const std::uint16_t reserved = bits::loadLe16(raw);
    const std::uint16_t type = bits::loadLe16(raw + 2U);
    const std::uint16_t count = bits::loadLe16(raw + 4U);
    if (reserved != 0U || (type != 1U && type != 2U) || count == 0U) { return false; }
    const std::uint64_t dirEnd = 6ULL + (static_cast<std::uint64_t>(count) * 16ULL);
    if (dirEnd > static_cast<std::uint64_t>(size)) { return false; }

    for (std::uint16_t i = 0U; i < count; ++i) {
        const std::size_t entryPos = 6U + (static_cast<std::size_t>(i) * 16U);
        const std::uint32_t imgBytes = bits::loadLe32(raw + entryPos + 8U);
        const std::uint32_t imgOffset = bits::loadLe32(raw + entryPos + 12U);
        if (imgBytes == 0U || static_cast<std::uint64_t>(imgOffset) < dirEnd) { return false; }
        const std::uint64_t entryEnd =
            static_cast<std::uint64_t>(imgOffset) + static_cast<std::uint64_t>(imgBytes);
        if (entryEnd > static_cast<std::uint64_t>(size)) { return false; }
        const std::uint8_t* payload = raw + imgOffset;
        if (imgBytes >= 8U && payload[0] == 0x89U && payload[1] == 0x50U && payload[2] == 0x4EU &&
            payload[3] == 0x47U) {
            if (!hasCompletePngBytes(payload, imgBytes)) { return false; }
        }
    }
    return true;
}

bool hasCompleteContainer(const QByteArray& format, const QByteArray& bytes) {
    const auto size = static_cast<std::size_t>(bytes.size());
    const auto* raw = reinterpret_cast<const std::uint8_t*>(bytes.constData());
    if (format == "png") { return hasCompletePngBytes(raw, size); }
    if (format == "jpeg") { return hasCompleteJpegBytes(raw, size); }
    if (format == "webp") { return hasCompleteWebpBytes(raw, size); }
    if (format == "gif") { return hasCompleteGifBytes(raw, size); }
    if (format == "bmp") { return hasCompleteBmpBytes(raw, size); }
    if (format == "ico") { return hasCompleteIcoBytes(raw, size); }
    return false;
}

QByteArray supportedArtworkFormat(const QByteArray& bytes) {
    QBuffer buf;
    buf.setData(bytes);
    if (!buf.open(QIODevice::ReadOnly)) { return {}; }
    QByteArray fmt = QImageReader::imageFormat(&buf).toLower();
    if (fmt == "png" || fmt == "jpeg" || fmt == "webp" || fmt == "gif" || fmt == "bmp" ||
        fmt == "ico") {
        return fmt;
    }
    return {};
}

bool isCompleteArtwork(const QByteArray& bytes) {
    if (bytes.isEmpty() ||
        static_cast<std::size_t>(bytes.size()) > AppArtCache::kMaxSingleArtBytes) {
        return false;
    }
    const QByteArray fmt = supportedArtworkFormat(bytes);
    if (fmt.isEmpty() || !hasCompleteContainer(fmt, bytes)) { return false; }

    QBuffer buf;
    buf.setData(bytes);
    if (!buf.open(QIODevice::ReadOnly)) { return false; }
    QImageReader reader(&buf, fmt);
    reader.setAutoTransform(true);
    const QImage img = reader.read();
    return !img.isNull() && reader.error() == QImageReader::UnknownError && img.width() > 0 &&
           img.height() > 0;
}

QImage decodeImageBytes(const QByteArray& bytes, const QSize& requestedSize) {
    if (bytes.isEmpty() ||
        static_cast<std::size_t>(bytes.size()) > AppArtCache::kMaxSingleArtBytes) {
        return {};
    }
    const QByteArray fmt = supportedArtworkFormat(bytes);
    if (fmt.isEmpty() || !hasCompleteContainer(fmt, bytes)) { return {}; }

    QBuffer buf;
    buf.setData(bytes);
    if (!buf.open(QIODevice::ReadOnly)) { return {}; }

    QImageReader reader(&buf, fmt);
    reader.setAutoTransform(true);
    const QSize origSize = reader.size();
    if (origSize.isValid() && !origSize.isEmpty()) {
        const QSize target = computeTargetDecodeSize(origSize, requestedSize);
        if (target.isValid() && !target.isEmpty() && target != origSize) {
            reader.setScaledSize(target);
        }
    }
    QImage img = reader.read();
    if (img.isNull() || reader.error() != QImageReader::UnknownError) { return {}; }
    if (requestedSize.isValid() && !requestedSize.isEmpty() &&
        (img.width() > requestedSize.width() * 2 || img.height() > requestedSize.height() * 2)) {
        img = img.scaled(requestedSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    }
    return img;
}

} // namespace

struct AppArtCache::SharedState {
    struct EntryMeta {
        QString hashKey;
        QString etag;
        QString aspect;
        std::uint64_t revision = 0ULL;
        bool presentOnDisk = false;
    };

    class EvictTask final : public QRunnable {
      public:
        explicit EvictTask(SharedState* state) : state_(state) { setAutoDelete(false); }
        void run() override {
            const thread::ScopedThreadRole role(thread::ThreadRole::Other);
            while (state_->evictionScheduled.exchange(false, std::memory_order_acq_rel) &&
                   !state_->shuttingDown.load(std::memory_order_acquire)) {
                AppArtCache::runSingleDiskEvictionPass(*state_);
            }
            state_->evictionDone.fetch_add(1U, std::memory_order_release);
        }

      private:
        SharedState* const state_;
    };

    SharedState() : evictTask(this) {}

    QString cacheDir;
    std::size_t maxDiskBytes = kDefaultMaxDiskBytes;

    mutable std::mutex mutex;
    QCache<QString, QImage> imageCache;
    QHash<QString, EntryMeta> entries;
    std::uint64_t purgeGeneration = 0ULL;
    std::size_t writesSinceEviction = 0U;
    std::size_t bytesWrittenSinceEviction = 0U;

    std::atomic<bool> evictionScheduled{false};
    std::atomic<std::uint64_t> evictionDone{0ULL};
    std::atomic<bool> shuttingDown{false};
    EvictTask evictTask;
    QThreadPool evictPool;
};

QString AppArtCache::cacheDir() const { return state_->cacheDir; }

AppArtCache::AppArtCache(QString cacheDir, std::size_t maxMemoryBytes, std::size_t maxDiskBytes)
    : state_(std::make_shared<SharedState>()) {
    state_->cacheDir = cacheDir.isEmpty() ? defaultCacheDir() : std::move(cacheDir);
    state_->maxDiskBytes = maxDiskBytes;
    state_->evictPool.setMaxThreadCount(1);
    const std::size_t memCap =
        std::clamp<std::size_t>(maxMemoryBytes, std::size_t{1024U} * 1024U,
                                static_cast<std::size_t>(std::numeric_limits<int>::max()));
    state_->imageCache.setMaxCost(static_cast<int>(memCap));
    QDir().mkpath(state_->cacheDir);
}

AppArtCache::~AppArtCache() {
    state_->shuttingDown.store(true, std::memory_order_release);
    state_->evictPool.clear();
    state_->evictPool.waitForDone();
    (void)state_->evictionDone.load(std::memory_order_acquire);
}

QString AppArtCache::defaultCacheDir() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (!base.isEmpty()) { return base + QStringLiteral("/com.tinkernorth.Dish/art"); }
    const QString fallback = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return fallback + QStringLiteral("/art");
}

QString AppArtCache::normalizeVariant(const QString& variant) {
    const QString v = variant.trimmed().toLower();
    if (v == QLatin1String("hero")) { return QStringLiteral("hero"); }
    if (v == QLatin1String("logo")) { return QStringLiteral("logo"); }
    if (v == QLatin1String("icon")) { return QStringLiteral("icon"); }
    // "capsule" is the D-99 alias for "cover".
    return QStringLiteral("cover");
}

ParsedArtRequest AppArtCache::parseRequestId(const QString& requestId) {
    ParsedArtRequest out;
    if (requestId.isEmpty()) { return out; }
    const qsizetype qMark = requestId.indexOf(QLatin1Char('?'));
    const QString pathPart = qMark >= 0 ? requestId.left(qMark) : requestId;

    const QStringList segs = pathPart.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segs.size() < 2) { return out; }

    out.connectionId = QUrl::fromPercentEncoding(segs.at(0).toUtf8());
    out.appId = QUrl::fromPercentEncoding(segs.at(1).toUtf8());
    out.variant = segs.size() >= 3 ? normalizeVariant(segs.at(2)) : QStringLiteral("cover");
    out.valid = !out.connectionId.isEmpty() && !out.appId.isEmpty();
    return out;
}

QString AppArtCache::logicalKey(const QString& connectionId, const QString& appId,
                                const QString& normVariant) {
    return connectionId + QLatin1Char('\x1f') + appId + QLatin1Char('\x1f') + normVariant;
}

QString AppArtCache::connDirName(const QString& connectionId) {
    return QString::fromLatin1(
        QCryptographicHash::hash(connectionId.toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(32));
}

QString AppArtCache::hashForLogicalKey(const QString& logical) {
    return QString::fromLatin1(
        QCryptographicHash::hash(logical.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString AppArtCache::imageCacheKey(const QString& hashKey, std::uint64_t revision,
                                   const QSize& requestedSize) {
    const int w = requestedSize.isValid() ? requestedSize.width() : 0;
    const int h = requestedSize.isValid() ? requestedSize.height() : 0;
    return QStringLiteral("%1#%2@%3x%4").arg(hashKey).arg(revision).arg(w).arg(h);
}

QString AppArtCache::connDirPath(const QString& connectionId) const {
    return state_->cacheDir + QLatin1Char('/') + connDirName(connectionId);
}

QString AppArtCache::binPathFor(const QString& connectionId, const QString& hashKey) const {
    return connDirPath(connectionId) + QLatin1Char('/') + hashKey + QStringLiteral(".bin");
}

QString AppArtCache::etagPathFor(const QString& connectionId, const QString& hashKey) const {
    return connDirPath(connectionId) + QLatin1Char('/') + hashKey + QStringLiteral(".etag");
}

QString AppArtCache::imageUrl(const QString& connectionId, const QString& appId,
                              const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const std::uint64_t rev = revisionFor(connectionId, appId, norm);
    const QString encConn = QString::fromLatin1(QUrl::toPercentEncoding(connectionId));
    const QString encApp = QString::fromLatin1(QUrl::toPercentEncoding(appId));
    // Concatenate directly rather than chaining QString::arg(): percent-encoded
    // IDs like "mid%3Apc1" contain "%3", which a chained .arg(rev) would rewrite!
    return QStringLiteral("image://dishart/") + encConn + QLatin1Char('/') + encApp +
           QLatin1Char('/') + norm + QStringLiteral("?v=") + QString::number(rev);
}

bool AppArtCache::put(const QString& connectionId, const QString& appId, const QString& variant,
                      const QByteArray& bytes, const QString& etag, const QString& aspect) {
    if (connectionId.isEmpty() || appId.isEmpty() || bytes.isEmpty()) { return false; }
    if (static_cast<std::size_t>(bytes.size()) > kMaxSingleArtBytes) { return false; }
    if (!isCompleteArtwork(bytes)) { return false; }

    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    const QString hash = hashForLogicalKey(logical);

    std::uint64_t startGen = 0ULL;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        startGen = state_->purgeGeneration;
    }

    QDir().mkpath(connDirPath(connectionId));
    const QString binPath = binPathFor(connectionId, hash);
    const QString etagPath = etagPathFor(connectionId, hash);

    {
        QSaveFile binFile(binPath);
        if (!binFile.open(QIODevice::WriteOnly)) { return false; }
        if (binFile.write(bytes) != bytes.size()) {
            binFile.cancelWriting();
            return false;
        }
        if (!binFile.commit()) { return false; }
    }

    if (!etag.isEmpty()) {
        QSaveFile etagFile(etagPath);
        if (etagFile.open(QIODevice::WriteOnly)) {
            const QByteArray etagBytes = etag.toUtf8();
            if (etagFile.write(etagBytes) == etagBytes.size()) { etagFile.commit(); }
        }
    } else {
        QFile::remove(etagPath);
    }

    bool shouldTriggerEvict = false;
    bool purgedMidWrite = false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->purgeGeneration != startGen) {
            purgedMidWrite = true;
        } else {
            SharedState::EntryMeta& meta = state_->entries[logical];
            meta.hashKey = hash;
            meta.etag = etag;
            if (!aspect.isEmpty()) { meta.aspect = aspect; }
            meta.presentOnDisk = true;
            ++meta.revision;
            ++state_->writesSinceEviction;
            state_->bytesWrittenSinceEviction += static_cast<std::size_t>(bytes.size());
            const std::size_t byteThreshold = std::max<std::size_t>(state_->maxDiskBytes / 4U, 1U);
            if (state_->maxDiskBytes > 0U &&
                (state_->writesSinceEviction >= kEvictWriteThrottleCount ||
                 state_->bytesWrittenSinceEviction >= byteThreshold)) {
                state_->writesSinceEviction = 0U;
                state_->bytesWrittenSinceEviction = 0U;
                shouldTriggerEvict = true;
            }
        }
    }
    if (purgedMidWrite) {
        QFile::remove(binPath);
        QFile::remove(etagPath);
        return false;
    }
    if (shouldTriggerEvict) { scheduleDiskEvictionIfNeeded(); }
    return true;
}

QString AppArtCache::aspectFor(const QString& connectionId, const QString& appId,
                               const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (const auto it = state_->entries.constFind(logical); it != state_->entries.constEnd()) {
        return it->aspect;
    }
    return {};
}

QImage AppArtCache::loadImage(const QString& connectionId, const QString& appId,
                              const QString& variant, const QSize& requestedSize) {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    const QString hash = hashForLogicalKey(logical);
    std::uint64_t rev = 0ULL;

    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (const auto it = state_->entries.constFind(logical); it != state_->entries.constEnd()) {
            rev = it->revision;
        }
        const QString imgKey = imageCacheKey(hash, rev, requestedSize);
        if (const QImage* hit = state_->imageCache.object(imgKey);
            hit != nullptr && !hit->isNull()) {
            return *hit;
        }
    }

    // Perform disk read and QImageReader decode strictly outside the mutex.
    const QString binPath = binPathFor(connectionId, hash);
    QFile file(binPath);
    if (!file.open(QIODevice::ReadOnly)) { return {}; }
    const QByteArray bytes = file.read(static_cast<qint64>(kMaxSingleArtBytes) + 1);
    file.close();
    if (bytes.isEmpty() || static_cast<std::size_t>(bytes.size()) > kMaxSingleArtBytes) {
        return {};
    }

    // Touch mtime on hit so disk eviction approximates true LRU (best-effort).
    QFile touchFile(binPath);
    if (touchFile.open(QIODevice::ReadWrite)) {
        touchFile.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
        touchFile.close();
    }

    QImage decoded = decodeImageBytes(bytes, requestedSize);
    if (decoded.isNull()) { return {}; }

    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        SharedState::EntryMeta& meta = state_->entries[logical];
        meta.hashKey = hash;
        meta.presentOnDisk = true;
        // Re-check latest revision in case a concurrent put() raced our disk read.
        const QString imgKey = imageCacheKey(hash, meta.revision, requestedSize);
        if (meta.revision == rev) {
            state_->imageCache.insert(imgKey, new QImage(decoded), clampedByteCost(decoded));
        }
    }
    return decoded;
}

QByteArray AppArtCache::rawBytes(const QString& connectionId, const QString& appId,
                                 const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const QString hash = hashForLogicalKey(logicalKey(connectionId, appId, norm));
    QFile file(binPathFor(connectionId, hash));
    if (!file.open(QIODevice::ReadOnly)) { return {}; }
    QByteArray bytes = file.read(static_cast<qint64>(kMaxSingleArtBytes) + 1);
    if (bytes.isEmpty() || static_cast<std::size_t>(bytes.size()) > kMaxSingleArtBytes) {
        return {};
    }
    if (!isCompleteArtwork(bytes)) { return {}; }
    return bytes;
}

bool AppArtCache::hasCachedArt(const QString& connectionId, const QString& appId,
                               const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return false; }
    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (const auto it = state_->entries.constFind(logical); it != state_->entries.constEnd()) {
            if (it->presentOnDisk) { return true; }
        }
    }
    const QString hash = hashForLogicalKey(logical);
    return QFileInfo::exists(binPathFor(connectionId, hash));
}

QString AppArtCache::etagFor(const QString& connectionId, const QString& appId,
                             const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (const auto it = state_->entries.constFind(logical);
            it != state_->entries.constEnd() && !it->etag.isEmpty()) {
            return it->etag;
        }
    }
    const QString hash = hashForLogicalKey(logical);
    QFile etagFile(etagPathFor(connectionId, hash));
    if (etagFile.open(QIODevice::ReadOnly)) {
        return QString::fromUtf8(etagFile.read(256)).trimmed();
    }
    return {};
}

std::uint64_t AppArtCache::revisionFor(const QString& connectionId, const QString& appId,
                                       const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return 0ULL; }
    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (const auto it = state_->entries.constFind(logical); it != state_->entries.constEnd()) {
        return it->revision;
    }
    return 0ULL;
}

void AppArtCache::purgeConnection(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    const QString prefix = connectionId + QLatin1Char('\x1f');
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        ++state_->purgeGeneration;
        for (auto it = state_->entries.begin(); it != state_->entries.end();) {
            if (it.key().startsWith(prefix)) {
                it = state_->entries.erase(it);
            } else {
                ++it;
            }
        }
        state_->imageCache.clear();
    }
    // Remove the entire connection subdirectory on disk so forgotten PCs leave
    // zero orphaned .bin/.etag files even after RAM eviction or app restart.
    QDir(connDirPath(connectionId)).removeRecursively();
}

void AppArtCache::clearAll() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        ++state_->purgeGeneration;
        state_->entries.clear();
        state_->imageCache.clear();
    }
    QDir dir(state_->cacheDir);
    const QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& sd : subdirs) { QDir(sd.absoluteFilePath()).removeRecursively(); }
    const QFileInfoList files = dir.entryInfoList(
        QStringList{QStringLiteral("*.bin"), QStringLiteral("*.etag")}, QDir::Files);
    for (const QFileInfo& fi : files) { QFile::remove(fi.absoluteFilePath()); }
}

void AppArtCache::waitForPendingEviction() const {
    state_->evictPool.waitForDone();
    (void)state_->evictionDone.load(std::memory_order_acquire);
}

void AppArtCache::scheduleDiskEvictionIfNeeded() {
    if (state_->maxDiskBytes == 0U || state_->shuttingDown.load(std::memory_order_acquire)) {
        return;
    }
    if (state_->evictionScheduled.exchange(true, std::memory_order_acq_rel)) { return; }
    state_->evictPool.start(&state_->evictTask);
}

void AppArtCache::runSingleDiskEvictionPass(SharedState& state) {
    if (state.shuttingDown.load(std::memory_order_acquire) || state.maxDiskBytes == 0U) { return; }
    struct DiskFile {
        QString binPath;
        QString etagPath;
        QString hash;
        std::size_t size = 0U;
        qint64 mtimeMs = 0;
    };
    std::vector<DiskFile> list;
    std::size_t totalBytes = 0U;

    // Scan filesystem strictly off state.mutex and off the GUI thread.
    QDirIterator it(state.cacheDir, QStringList{QStringLiteral("*.bin")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        const auto sz = static_cast<std::size_t>(std::max<qint64>(0, fi.size()));
        totalBytes += sz;
        const QString hash = fi.completeBaseName();
        const QString etagPath =
            fi.absolutePath() + QLatin1Char('/') + hash + QStringLiteral(".etag");
        list.push_back(DiskFile{fi.absoluteFilePath(), etagPath, hash, sz,
                                fi.lastModified().toMSecsSinceEpoch()});
    }

    if (totalBytes <= state.maxDiskBytes) { return; }
    std::sort(list.begin(), list.end(),
              [](const DiskFile& a, const DiskFile& b) { return a.mtimeMs < b.mtimeMs; });
    QSet<QString> evictedHashes;
    for (const DiskFile& f : list) {
        if (totalBytes <= state.maxDiskBytes ||
            state.shuttingDown.load(std::memory_order_acquire)) {
            break;
        }
        QFile::remove(f.binPath);
        QFile::remove(f.etagPath);
        totalBytes = totalBytes >= f.size ? (totalBytes - f.size) : 0U;
        evictedHashes.insert(f.hash);
    }

    if (!evictedHashes.isEmpty()) {
        std::lock_guard<std::mutex> lock(state.mutex);
        for (auto& entry : state.entries) {
            if (evictedHashes.contains(entry.hashKey)) { entry.presentOnDisk = false; }
        }
    }
}

} // namespace dish::source::screen
