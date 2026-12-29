// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/AppArtCache.h"

#include "core/screen/AppLibraryLogic.h"
#include "core/thread/WorkerWake.h"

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
#include <QSaveFile>
#include <QSet>
#include <QSize>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>
#include <thread>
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

QImage decodeImageBytes(const QByteArray& bytes, const QSize& requestedSize) {
    if (bytes.isEmpty() ||
        static_cast<std::size_t>(bytes.size()) > AppArtCache::kMaxSingleArtBytes) {
        return {};
    }
    if (!dish::screen::hasValidArtworkMagicBytes(
            reinterpret_cast<const std::uint8_t*>(bytes.constData()),
            static_cast<std::size_t>(bytes.size()))) {
        return {};
    }

    QBuffer buf;
    buf.setData(bytes);
    if (!buf.open(QIODevice::ReadOnly)) { return {}; }

    QImageReader reader(&buf);
    reader.setAutoTransform(true);
    const QSize origSize = reader.size();
    if (origSize.isValid() && !origSize.isEmpty()) {
        const QSize target = computeTargetDecodeSize(origSize, requestedSize);
        if (target.isValid() && !target.isEmpty() && target != origSize) {
            reader.setScaledSize(target);
        }
    }
    QImage img = reader.read();
    if (img.isNull()) { return {}; }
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

    QString cacheDir;
    std::size_t maxDiskBytes = kDefaultMaxDiskBytes;

    mutable std::mutex mutex;
    QCache<QString, QImage> imageCache;
    QHash<QString, EntryMeta> entries;
    std::uint64_t purgeGeneration = 0ULL;
    std::size_t writesSinceEviction = 0U;
    std::size_t bytesWrittenSinceEviction = 0U;

    std::mutex workerLifecycleMutex;
    std::thread evictWorker;
    std::atomic<bool> workerStarted{false};
    std::atomic<bool> evictionPending{false};
    std::atomic<bool> evictionRunning{false};
    std::atomic<bool> shuttingDown{false};
    dish::thread::WorkerWake evictWake;
    mutable dish::thread::WorkerWake idleWake;
};

QString AppArtCache::cacheDir() const { return state_->cacheDir; }

AppArtCache::AppArtCache(QString cacheDir, std::size_t maxMemoryBytes, std::size_t maxDiskBytes)
    : state_(std::make_shared<SharedState>()) {
    state_->cacheDir = cacheDir.isEmpty() ? defaultCacheDir() : std::move(cacheDir);
    state_->maxDiskBytes = maxDiskBytes;
    const std::size_t memCap =
        std::clamp<std::size_t>(maxMemoryBytes, std::size_t{1024U} * 1024U,
                                static_cast<std::size_t>(std::numeric_limits<int>::max()));
    state_->imageCache.setMaxCost(static_cast<int>(memCap));
    QDir().mkpath(state_->cacheDir);
}

AppArtCache::~AppArtCache() {
    std::thread workerToJoin;
    {
        std::lock_guard<std::mutex> lock(state_->workerLifecycleMutex);
        state_->shuttingDown.store(true, std::memory_order_seq_cst);
        if (state_->evictWorker.joinable()) { workerToJoin = std::move(state_->evictWorker); }
    }
    if (workerToJoin.joinable()) {
        state_->evictWake.notify();
        workerToJoin.join();
    }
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
    if (!dish::screen::hasValidArtworkMagicBytes(
            reinterpret_cast<const std::uint8_t*>(bytes.constData()),
            static_cast<std::size_t>(bytes.size()))) {
        return false;
    }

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
    if (!dish::screen::hasValidArtworkMagicBytes(
            reinterpret_cast<const std::uint8_t*>(bytes.constData()),
            static_cast<std::size_t>(bytes.size()))) {
        return {};
    }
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
    if (!state_->workerStarted.load(std::memory_order_acquire)) { return; }
    state_->idleWake.sleepUnless([this] {
        return !state_->evictionPending.load(std::memory_order_seq_cst) &&
               !state_->evictionRunning.load(std::memory_order_seq_cst);
    });
}

void AppArtCache::scheduleDiskEvictionIfNeeded() {
    if (state_->maxDiskBytes == 0U || state_->shuttingDown.load(std::memory_order_acquire)) {
        return;
    }
    state_->evictionPending.store(true, std::memory_order_seq_cst);
    if (!state_->workerStarted.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(state_->workerLifecycleMutex);
        if (!state_->workerStarted.load(std::memory_order_relaxed) &&
            !state_->shuttingDown.load(std::memory_order_acquire)) {
            state_->evictWorker =
                std::thread([st = state_] { AppArtCache::runDiskEvictionWorker(st); });
            state_->workerStarted.store(true, std::memory_order_release);
        }
    }
    state_->evictWake.notify();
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

void AppArtCache::runDiskEvictionWorker(const std::shared_ptr<SharedState>& state) {
    for (;;) {
        state->evictWake.sleepUnless([&] {
            return state->evictionPending.load(std::memory_order_seq_cst) ||
                   state->shuttingDown.load(std::memory_order_seq_cst);
        });
        if (state->shuttingDown.load(std::memory_order_seq_cst)) {
            state->evictionPending.store(false, std::memory_order_seq_cst);
            state->evictionRunning.store(false, std::memory_order_seq_cst);
            state->idleWake.notify();
            return;
        }
        state->evictionRunning.store(true, std::memory_order_seq_cst);
        while (state->evictionPending.exchange(false, std::memory_order_seq_cst) &&
               !state->shuttingDown.load(std::memory_order_seq_cst)) {
            runSingleDiskEvictionPass(*state);
        }
        state->evictionRunning.store(false, std::memory_order_seq_cst);
        state->idleWake.notify();
    }
}

} // namespace dish::source::screen
