// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thread-safe offline artwork cache for D-104:
//   - Mutex-protected bounded QCache<QString, QImage> (default 32 MiB)
//   - Atomic on-disk ETag cache in $XDG_CACHE_HOME/com.tinkernorth.Dish/art/
//     (default 128 MiB LRU eviction budget)
//   - Magic-byte verification (PNG / JPEG / WebP) and 4 MiB file cap
//   - Per-(connId, appId, variant) monotonic revision counter so QML Image
//     URLs (`image://dishart/<connId>/<appId>/<variant>?v=<rev>`) reload
//     automatically when new artwork arrives
//
// Strictly off every hot path (GUI thread + QThreadPool image loader only;
// never touched by the 9 real-time thread roles).

#pragma once

#include "core/thread/WorkerWake.h"

#include <QByteArray>
#include <QCache>
#include <QHash>
#include <QImage>
#include <QSize>
#include <QString>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace dish::source::screen {

struct ParsedArtRequest {
    QString connectionId;
    QString appId;
    QString variant; // "cover" | "hero" | "logo" | "icon"
    bool valid = false;
};

class AppArtCache {
  public:
    static constexpr std::size_t kDefaultMaxMemoryBytes = std::size_t{32U} * 1024U * 1024U;
    static constexpr std::size_t kDefaultMaxDiskBytes = std::size_t{128U} * 1024U * 1024U;
    static constexpr std::size_t kMaxSingleArtBytes = std::size_t{4U} * 1024U * 1024U;

    explicit AppArtCache(QString cacheDir = QString(),
                         std::size_t maxMemoryBytes = kDefaultMaxMemoryBytes,
                         std::size_t maxDiskBytes = kDefaultMaxDiskBytes);
    ~AppArtCache();

    AppArtCache(const AppArtCache&) = delete;
    AppArtCache& operator=(const AppArtCache&) = delete;

    static QString defaultCacheDir();
    static QString normalizeVariant(const QString& variant);

    // Parses `<connId>/<appId>[/<variant>][?v=<rev>]` from QQuickAsyncImageProvider.
    static ParsedArtRequest parseRequestId(const QString& requestId);

    // Builds the revisioned QML image provider URL. Returns empty when no art
    // is expected/present unless `forceUrl` is true.
    QString imageUrl(const QString& connectionId, const QString& appId,
                     const QString& variant = QStringLiteral("cover")) const;

    // Stores validated image bytes atomically on disk, updates ETag metadata,
    // invalidates stale decoded QImage entries, and bumps the key's revision.
    // Returns false if bytes fail magic-byte or size checks.
    bool put(const QString& connectionId, const QString& appId, const QString& variant,
             const QByteArray& bytes, const QString& etag = QString(),
             const QString& aspect = QString());

    QString aspectFor(const QString& connectionId, const QString& appId,
                      const QString& variant = QStringLiteral("cover")) const;

    // Thread-safe decoded QImage fetch (RAM QCache hit -> off-lock disk read &
    // scaled QImageReader decode -> RAM QCache populate).
    QImage loadImage(const QString& connectionId, const QString& appId, const QString& variant,
                     const QSize& requestedSize);

    // Raw validated bytes (reads disk cache if present).
    QByteArray rawBytes(const QString& connectionId, const QString& appId,
                        const QString& variant = QStringLiteral("cover")) const;

    bool hasCachedArt(const QString& connectionId, const QString& appId,
                      const QString& variant = QStringLiteral("cover")) const;

    QString etagFor(const QString& connectionId, const QString& appId,
                    const QString& variant = QStringLiteral("cover")) const;

    std::uint64_t revisionFor(const QString& connectionId, const QString& appId,
                              const QString& variant = QStringLiteral("cover")) const;

    void purgeConnection(const QString& connectionId);
    void clearAll();
    // Blocks until any asynchronous QThreadPool disk-eviction pass completes.
    void waitForPendingEviction() const;

    QString cacheDir() const { return state_->cacheDir; }

  private:
    struct EntryMeta {
        QString hashKey;
        QString etag;
        QString aspect;
        std::uint64_t revision = 0ULL;
        bool presentOnDisk = false;
    };

    struct SharedState {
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

    static QString logicalKey(const QString& connectionId, const QString& appId,
                              const QString& normVariant);
    static QString connDirName(const QString& connectionId);
    static QString hashForLogicalKey(const QString& logical);
    static QString imageCacheKey(const QString& hashKey, std::uint64_t revision,
                                 const QSize& requestedSize);
    QString connDirPath(const QString& connectionId) const;
    QString binPathFor(const QString& connectionId, const QString& hashKey) const;
    QString etagPathFor(const QString& connectionId, const QString& hashKey) const;
    void scheduleDiskEvictionIfNeeded();
    static void runSingleDiskEvictionPass(SharedState& state);
    static void runDiskEvictionWorker(const std::shared_ptr<SharedState>& state);

    std::shared_ptr<SharedState> state_;
};

} // namespace dish::source::screen
