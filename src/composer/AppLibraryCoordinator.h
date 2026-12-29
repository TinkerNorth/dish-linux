// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns D-104 rich App Library catalog refresh, offline JSON disk caching,
// thread-safe AppArtCache sharing, batched 32 ms appArtReady notifications,
// and typed sorted library projections (ZERO tr(), ZERO QVariantMap).

#pragma once

#include "Models/ScreenModels.h"
#include "repository/OfflineAppLibraryRepository.h"
#include "source/screen/AppArtCache.h"
#include "source/screen/IScreenControlTransport.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::moon {
class MoonlightManager;
} // namespace dish::source::moon

namespace dish::composer {

struct LibraryAppItem {
    QString appId;
    QString name; // Raw host name (PlayUiController localizes "Desktop" when isDesktop)
    QString sortTitle;
    QString kind;
    QString category;
    QString source;
    bool isDesktop = false;
    bool isMoonlight = false;
    bool installed = true;
    bool running = false;
    bool closing = false;
    bool stillRunning = false;
    bool closable = false;
    std::int64_t lastPlayed = 0;
    int playtimeMinutes = 0;
    std::uint64_t sizeOnDiskBytes = 0ULL;
    int releaseYear = 0;
    QStringList genres;
    bool favorite = false;
    bool hidden = false;
    bool hdrSupported = false;
    bool hasCustomSettings = false;
    QString monogram;
    int fallbackPaletteIdx = 0;
    bool hasArt = false;
    bool artAvailable = false;
    QString artAspect;
    QString artUrl;
    bool hasHeroArt = false;
    bool heroArtAvailable = false;
    QString heroArtUrl;
    bool hasLogoArt = false;
    bool logoArtAvailable = false;
    QString logoArtUrl;
};

class AppLibraryCoordinator : public QObject {
    Q_OBJECT

  public:
    AppLibraryCoordinator(net::WifiConnectionManager* wifi,
                          source::moon::MoonlightManager* moonlight, QObject* parent = nullptr,
                          repository::IOfflineAppLibraryRepository* offlineRepo = nullptr,
                          std::shared_ptr<source::screen::AppArtCache> artCache = nullptr);
    AppLibraryCoordinator(source::screen::IScreenControlTransport* transport,
                          source::moon::MoonlightManager* moonlight,
                          repository::IOfflineAppLibraryRepository* offlineRepo = nullptr,
                          std::shared_ptr<source::screen::AppArtCache> artCache = nullptr,
                          QObject* parent = nullptr);
    ~AppLibraryCoordinator() override = default;

    AppLibraryCoordinator(const AppLibraryCoordinator&) = delete;
    AppLibraryCoordinator& operator=(const AppLibraryCoordinator&) = delete;

    std::shared_ptr<source::screen::AppArtCache> artCache() const noexcept { return artCache_; }

    void refreshAppLibrary(const QString& connectionId, const QString& acceptLanguage);
    bool isAppLibraryScanning(const QString& connectionId) const;
    QByteArray cachedAppArt(const QString& connectionId, const QString& appId,
                            const QString& variant = QStringLiteral("cover")) const;
    void requestAppArt(const QString& connectionId, const QString& appId,
                       const QString& variant = QStringLiteral("cover"));
    void prefetchMoonlightArt(const QString& hostUuid);

    // Produces the deterministically sorted typed library entries for `connectionId`.
    std::vector<LibraryAppItem>
    sortedAppsFor(const QString& connectionId, const models::ScreenStateDto* liveState,
                  const QList<models::ScreenAppDto>& rememberedApps,
                  const std::optional<QString>& closingAppId,
                  const std::optional<QString>& stillRunningAppId,
                  const QString& activeMoonlightHostUuid, const QString& activeMoonlightAppId,
                  const std::function<bool(const QString&, const QString&)>& hasCustomFn) const;

    void purgeConnection(const QString& connectionId);
    void migrateConnectionId(const QString& oldId, const QString& newId);

  Q_SIGNALS:
    void libraryChanged();
    void appArtReady(const QString& connectionId, const QStringList& appIds);

  private:
    struct PcLibraryRecord {
        QList<models::ScreenAppDto> libraryApps;
        bool offlineLibraryLoaded = false;
        QString libraryEtag;
        bool libraryScanning = false;
    };

    void queueArtReadyNotification(const QString& connectionId, const QString& appId);
    void flushPendingArtReady();
    void ensureOfflineLibraryLoaded(const QString& connectionId, PcLibraryRecord& rec) const;

    std::unique_ptr<source::screen::IScreenControlTransport> ownedTransport_;
    source::screen::IScreenControlTransport* transport_ = nullptr;
    source::moon::MoonlightManager* moonlight_ = nullptr;
    std::unique_ptr<repository::IOfflineAppLibraryRepository> ownedOfflineRepo_;
    repository::IOfflineAppLibraryRepository* offlineRepo_ = nullptr;
    std::shared_ptr<source::screen::AppArtCache> artCache_;
    mutable QHash<QString, PcLibraryRecord> records_;
    QSet<QString> artInFlight_;
    QHash<QString, QSet<QString>> pendingArtReady_;
    QTimer artNotifyTimer_;
};

} // namespace dish::composer
