// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/AppArtCache.h"

#include "core/screen/AppLibraryLogic.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <limits>
#include <vector>

namespace dish::source::screen {

namespace {

int clampedByteCost(const QImage& img) {
    const qsizetype bytes = img.sizeInBytes();
    if (bytes <= 0) { return 1; }
    const qsizetype cap = static_cast<qsizetype>(std::numeric_limits<int>::max());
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

AppArtCache::AppArtCache(QString cacheDir, std::size_t maxMemoryBytes, std::size_t maxDiskBytes)
    : cacheDir_(cacheDir.isEmpty() ? defaultCacheDir() : std::move(cacheDir)),
      maxDiskBytes_(maxDiskBytes) {
    const std::size_t memCap = std::clamp<std::size_t>(
        maxMemoryBytes, 1024U * 1024U, static_cast<std::size_t>(std::numeric_limits<int>::max()));
    imageCache_.setMaxCost(static_cast<int>(memCap));
    QDir().mkpath(cacheDir_);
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

QString AppArtCache::binPathForHash(const QString& hashKey) const {
    return cacheDir_ + QLatin1Char('/') + hashKey + QStringLiteral(".bin");
}

QString AppArtCache::etagPathForHash(const QString& hashKey) const {
    return cacheDir_ + QLatin1Char('/') + hashKey + QStringLiteral(".etag");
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
                      const QByteArray& bytes, const QString& etag) {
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

    QDir().mkpath(cacheDir_);
    const QString binPath = binPathForHash(hash);
    const QString etagPath = etagPathForHash(hash);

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
    }

    std::lock_guard<std::mutex> lock(mutex_);
    EntryMeta& meta = entries_[logical];
    meta.hashKey = hash;
    if (!etag.isEmpty()) { meta.etag = etag; }
    meta.presentOnDisk = true;
    ++meta.revision;
    // Drop cached scaled bitmaps belonging to previous revisions via LRU eviction naturally
    // since the revision is embedded in imageCacheKey; clear whole cache only if huge.
    evictDiskIfNeededLocked();
    return true;
}

QImage AppArtCache::loadImage(const QString& connectionId, const QString& appId,
                              const QString& variant, const QSize& requestedSize) {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    const QString hash = hashForLogicalKey(logical);
    std::uint64_t rev = 0ULL;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = entries_.constFind(logical); it != entries_.constEnd()) {
            rev = it->revision;
        }
        const QString imgKey = imageCacheKey(hash, rev, requestedSize);
        if (const QImage* hit = imageCache_.object(imgKey); hit != nullptr && !hit->isNull()) {
            return *hit;
        }
    }

    // Perform disk read and QImageReader decode strictly outside the mutex.
    QFile file(binPathForHash(hash));
    if (!file.open(QIODevice::ReadOnly)) { return {}; }
    const QByteArray bytes = file.read(static_cast<qint64>(kMaxSingleArtBytes) + 1);
    file.close();
    if (bytes.isEmpty() || static_cast<std::size_t>(bytes.size()) > kMaxSingleArtBytes) {
        return {};
    }

    const QImage decoded = decodeImageBytes(bytes, requestedSize);
    if (decoded.isNull()) { return {}; }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        EntryMeta& meta = entries_[logical];
        meta.hashKey = hash;
        meta.presentOnDisk = true;
        // Re-check latest revision in case a concurrent put() raced our disk read.
        const QString imgKey = imageCacheKey(hash, meta.revision, requestedSize);
        if (meta.revision == rev) {
            imageCache_.insert(imgKey, new QImage(decoded), clampedByteCost(decoded));
        }
    }
    return decoded;
}

QByteArray AppArtCache::rawBytes(const QString& connectionId, const QString& appId,
                                 const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const QString hash = hashForLogicalKey(logicalKey(connectionId, appId, norm));
    QFile file(binPathForHash(hash));
    if (!file.open(QIODevice::ReadOnly)) { return {}; }
    const QByteArray bytes = file.read(static_cast<qint64>(kMaxSingleArtBytes) + 1);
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
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = entries_.constFind(logical); it != entries_.constEnd()) {
            if (it->presentOnDisk) { return true; }
        }
    }
    const QString hash = hashForLogicalKey(logical);
    return QFileInfo::exists(binPathForHash(hash));
}

QString AppArtCache::etagFor(const QString& connectionId, const QString& appId,
                             const QString& variant) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return {}; }
    const QString norm = normalizeVariant(variant);
    const QString logical = logicalKey(connectionId, appId, norm);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = entries_.constFind(logical);
            it != entries_.constEnd() && !it->etag.isEmpty()) {
            return it->etag;
        }
    }
    const QString hash = hashForLogicalKey(logical);
    QFile etagFile(etagPathForHash(hash));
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
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = entries_.constFind(logical); it != entries_.constEnd()) {
        return it->revision;
    }
    return 0ULL;
}

void AppArtCache::purgeConnection(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    const QString prefix = connectionId + QLatin1Char('\x1f');
    std::vector<QString> hashesToDelete;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (it.key().startsWith(prefix)) {
                hashesToDelete.push_back(it->hashKey);
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
        if (!hashesToDelete.empty()) { imageCache_.clear(); }
    }
    for (const QString& h : hashesToDelete) {
        QFile::remove(binPathForHash(h));
        QFile::remove(etagPathForHash(h));
    }
}

void AppArtCache::clearAll() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        imageCache_.clear();
    }
    QDir dir(cacheDir_);
    const QFileInfoList files = dir.entryInfoList(
        QStringList{QStringLiteral("*.bin"), QStringLiteral("*.etag")}, QDir::Files);
    for (const QFileInfo& fi : files) { QFile::remove(fi.absoluteFilePath()); }
}

void AppArtCache::evictDiskIfNeededLocked() {
    if (maxDiskBytes_ == 0U) { return; }
    QDir dir(cacheDir_);
    const QFileInfoList bins =
        dir.entryInfoList(QStringList{QStringLiteral("*.bin")}, QDir::Files, QDir::NoSort);
    std::size_t totalBytes = 0U;
    struct DiskFile {
        QString binPath;
        QString hash;
        std::size_t size = 0U;
        qint64 mtimeMs = 0;
    };
    std::vector<DiskFile> list;
    list.reserve(static_cast<std::size_t>(bins.size()));
    for (const QFileInfo& fi : bins) {
        const auto sz = static_cast<std::size_t>(std::max<qint64>(0, fi.size()));
        totalBytes += sz;
        list.push_back(DiskFile{fi.absoluteFilePath(), fi.completeBaseName(), sz,
                                fi.lastModified().toMSecsSinceEpoch()});
    }
    if (totalBytes <= maxDiskBytes_) { return; }

    std::sort(list.begin(), list.end(),
              [](const DiskFile& a, const DiskFile& b) { return a.mtimeMs < b.mtimeMs; });

    for (const DiskFile& f : list) {
        if (totalBytes <= maxDiskBytes_) { break; }
        QFile::remove(f.binPath);
        QFile::remove(etagPathForHash(f.hash));
        totalBytes = totalBytes >= f.size ? (totalBytes - f.size) : 0U;
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->hashKey == f.hash) { it->presentOnDisk = false; }
        }
    }
}

} // namespace dish::source::screen
