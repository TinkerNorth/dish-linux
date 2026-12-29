// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AppLibraryCoordinator.h"

#include "Network/WifiConnectionManager.h"
#include "core/library/FallbackArt.h"
#include "core/screen/AppLibraryLogic.h"
#include "source/moonlight/MoonlightManager.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <utility>

namespace dish::composer {

namespace {

constexpr int kMaxEagerArtPrefetch = 24;

bool isDesktopAppDto(const models::ScreenAppDto& app) {
    return app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
}

dish::screen::LibraryItemKey libraryKeyForSatellite(const models::ScreenAppDto& app,
                                                    const QString& displayName,
                                                    bool hasCustomSettings) {
    dish::screen::LibraryItemKey k;
    k.id = app.id.toStdString();
    k.name = displayName.toStdString();
    k.sortTitle = app.sortTitle.toStdString();
    k.kind = app.kind.toStdString();
    k.category = app.category.toStdString();
    k.source = app.source.toStdString();
    k.installed = app.installed;
    k.running = app.running && !isDesktopAppDto(app);
    k.favorite = app.favorite;
    k.hidden = app.hidden;
    k.hasCustomSettings = hasCustomSettings;
    k.lastPlayed = app.lastPlayed;
    k.playtimeMinutes = app.playtimeMinutes;
    k.sizeOnDiskBytes = app.sizeOnDiskBytes;
    return k;
}

} // namespace

AppLibraryCoordinator::AppLibraryCoordinator(net::WifiConnectionManager* wifi,
                                             source::moon::MoonlightManager* moonlight,
                                             QObject* parent)
    : QObject(parent), wifi_(wifi), moonlight_(moonlight),
      artCache_(std::make_shared<source::screen::AppArtCache>()) {
    artNotifyTimer_.setSingleShot(true);
    artNotifyTimer_.setInterval(32);
    QObject::connect(&artNotifyTimer_, &QTimer::timeout, this,
                     &AppLibraryCoordinator::flushPendingArtReady);
}

void AppLibraryCoordinator::refreshAppLibrary(const QString& connectionId,
                                              const QString& acceptLanguage) {
    if (connectionId.isEmpty()) { return; }
    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        moonlight_->refreshApps(connectionId);
        return;
    }
    if (wifi_ == nullptr) { return; }
    PcLibraryRecord& rec = records_[connectionId];
    rec.libraryScanning = true;
    Q_EMIT libraryChanged();
    QPointer<AppLibraryCoordinator> self(this);
    wifi_->fetchScreenLibrary(connectionId, acceptLanguage, rec.libraryEtag,
                              [self, connectionId](const models::ScreenLibraryResponse& resp) {
                                  auto* const s = self.data();
                                  if (s == nullptr) { return; }
                                  PcLibraryRecord& entry = s->records_[connectionId];
                                  entry.libraryScanning = false;
                                  if (!resp.ok() || resp.notModified) {
                                      Q_EMIT s->libraryChanged();
                                      return;
                                  }
                                  entry.libraryApps = resp.apps;
                                  entry.offlineLibraryLoaded = true;
                                  entry.libraryEtag = resp.etag;
                                  s->saveOfflineLibraryCache(connectionId, resp.apps);
                                  int queued = 0;
                                  for (const auto& app : resp.apps) {
                                      if (queued >= kMaxEagerArtPrefetch) { break; }
                                      if (app.art.cover.available || app.hasArt) {
                                          s->requestAppArt(connectionId, app.id,
                                                           QStringLiteral("cover"));
                                          ++queued;
                                      }
                                  }
                                  Q_EMIT s->libraryChanged();
                              });
}

bool AppLibraryCoordinator::isAppLibraryScanning(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return false; }
    const auto it = records_.constFind(connectionId);
    return it != records_.constEnd() && it->libraryScanning;
}

QByteArray AppLibraryCoordinator::cachedAppArt(const QString& connectionId, const QString& appId,
                                               const QString& variant) const {
    return artCache_ != nullptr ? artCache_->rawBytes(connectionId, appId, variant) : QByteArray{};
}

void AppLibraryCoordinator::prefetchMoonlightArt(const QString& hostUuid) {
    if (moonlight_ == nullptr || hostUuid.isEmpty()) { return; }
    const auto list = moonlight_->apps(hostUuid);
    const int limit = std::min<int>(static_cast<int>(list.size()), kMaxEagerArtPrefetch);
    for (int i = 0; i < limit; ++i) {
        requestAppArt(hostUuid, list[i].id, QStringLiteral("cover"));
    }
}

void AppLibraryCoordinator::requestAppArt(const QString& connectionId, const QString& appId,
                                          const QString& variant) {
    if (connectionId.isEmpty() || appId.isEmpty() || artCache_ == nullptr) { return; }
    const QString normVariant = source::screen::AppArtCache::normalizeVariant(variant);
    const QString flightKey =
        connectionId + QLatin1Char('\x1f') + appId + QLatin1Char('\x1f') + normVariant;
    if (artInFlight_.contains(flightKey)) { return; }

    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        if (normVariant != QLatin1String("cover")) { return; }
        if (artCache_->hasCachedArt(connectionId, appId, normVariant)) { return; }
        artInFlight_.insert(flightKey);
        QPointer<AppLibraryCoordinator> self(this);
        moonlight_->fetchAppAsset(
            connectionId, appId,
            [self, flightKey, connectionId, appId, normVariant](int status, const QByteArray& b) {
                auto* const s = self.data();
                if (s == nullptr) { return; }
                s->artInFlight_.remove(flightKey);
                if (status == 200 && !b.isEmpty() &&
                    s->artCache_->put(connectionId, appId, normVariant, b)) {
                    s->queueArtReadyNotification(connectionId, appId);
                }
            });
        return;
    }

    if (wifi_ != nullptr) {
        const QString cachedEtag = artCache_->etagFor(connectionId, appId, normVariant);
        if (artCache_->hasCachedArt(connectionId, appId, normVariant) && !cachedEtag.isEmpty()) {
            if (const auto recIt = records_.constFind(connectionId); recIt != records_.constEnd()) {
                for (const auto& app : recIt->libraryApps) {
                    if (app.id != appId) { continue; }
                    const QString advertisedEtag =
                        normVariant == QLatin1String("hero")   ? app.art.hero.etag
                        : normVariant == QLatin1String("logo") ? app.art.logo.etag
                        : normVariant == QLatin1String("icon")
                            ? app.art.icon.etag
                            : (!app.art.cover.etag.isEmpty() ? app.art.cover.etag : app.artEtag);
                    if (!advertisedEtag.isEmpty() && advertisedEtag == cachedEtag) { return; }
                    break;
                }
            }
        }
        artInFlight_.insert(flightKey);
        QPointer<AppLibraryCoordinator> self(this);
        wifi_->fetchScreenAppArtWithMeta(
            connectionId, appId, normVariant, cachedEtag,
            [self, flightKey, connectionId, appId,
             normVariant](int status, const QByteArray& b, const QString& respEtag, const QString&,
                          const QString& respAspect) {
                auto* const s = self.data();
                if (s == nullptr) { return; }
                s->artInFlight_.remove(flightKey);
                if (status == 200 && !b.isEmpty() &&
                    s->artCache_->put(connectionId, appId, normVariant, b, respEtag, respAspect)) {
                    s->queueArtReadyNotification(connectionId, appId);
                }
            });
    }
}

std::vector<LibraryAppItem> AppLibraryCoordinator::sortedAppsFor(
    const QString& connectionId, const models::ScreenStateDto* liveState,
    const QList<models::ScreenAppDto>& rememberedApps, const std::optional<QString>& closingAppId,
    const std::optional<QString>& stillRunningAppId, const QString& activeMoonlightHostUuid,
    const QString& activeMoonlightAppId,
    const std::function<bool(const QString&, const QString&)>& hasCustomFn) const {
    std::vector<LibraryAppItem> out;
    if (connectionId.isEmpty()) { return out; }

    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        struct MlSortEntry {
            source::moon::MoonlightApp app;
            dish::screen::LibraryItemKey key;
        };
        const auto rawApps = moonlight_->apps(connectionId);
        std::vector<MlSortEntry> items;
        items.reserve(static_cast<std::size_t>(rawApps.size()));
        for (const auto& app : rawApps) {
            const bool isDesk =
                app.title.compare(QLatin1String("Desktop"), Qt::CaseInsensitive) == 0;
            dish::screen::LibraryItemKey k;
            k.id = app.id.toStdString();
            k.name = app.title.toStdString();
            k.kind = isDesk ? "desktop" : "game";
            k.category = isDesk ? "desktop" : "game";
            k.source = "moonlight";
            k.running = (activeMoonlightHostUuid == connectionId && activeMoonlightAppId == app.id);
            k.hasCustomSettings = hasCustomFn && hasCustomFn(connectionId, app.id);
            items.push_back(MlSortEntry{app, std::move(k)});
        }
        std::sort(items.begin(), items.end(), [](const MlSortEntry& a, const MlSortEntry& b) {
            const bool aLaunch = dish::screen::isWidescreenLauncherItem(a.key);
            const bool bLaunch = dish::screen::isWidescreenLauncherItem(b.key);
            if (aLaunch != bLaunch) { return aLaunch && !bLaunch; }
            return aLaunch ? dish::screen::compareLauncherItems(a.key, b.key)
                           : dish::screen::compareLibraryItems(a.key, b.key);
        });
        out.reserve(items.size());
        for (const auto& entry : items) {
            const auto& app = entry.app;
            const bool isDesk = entry.key.category == "desktop";
            const bool hasCover =
                artCache_ != nullptr &&
                artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("cover"));
            LibraryAppItem item;
            item.appId = app.id;
            item.name = app.title;
            item.sortTitle = app.title;
            item.kind = QString::fromStdString(entry.key.kind);
            item.category = QString::fromStdString(entry.key.category);
            item.source = QStringLiteral("moonlight");
            item.isDesktop = isDesk;
            item.isMoonlight = true;
            item.installed = true;
            item.running = entry.key.running;
            item.closable = false;
            item.hdrSupported = app.hdrSupported;
            item.hasCustomSettings = entry.key.hasCustomSettings;
            item.monogram = QString::fromStdString(dish::library::fallbackMonogram(entry.key.name));
            item.fallbackPaletteIdx =
                static_cast<int>(dish::library::fallbackPaletteIndex(entry.key.id));
            item.hasArt = hasCover;
            item.artAvailable = true;
            item.artAspect = artCache_ != nullptr ? artCache_->aspectFor(connectionId, app.id,
                                                                         QStringLiteral("cover"))
                                                  : QString();
            item.artUrl = artCache_ != nullptr
                              ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("cover"))
                              : QString();
            out.push_back(std::move(item));
        }
        return out;
    }

    PcLibraryRecord& recRef = records_[connectionId];
    ensureOfflineLibraryLoaded(connectionId, recRef);

    QHash<QString, const models::ScreenAppDto*> liveById;
    if (liveState != nullptr) {
        for (const auto& liveApp : liveState->apps) { liveById.insert(liveApp.id, &liveApp); }
    }
    const QList<models::ScreenAppDto>& sourceList =
        !recRef.libraryApps.isEmpty() ? recRef.libraryApps
                                      : (liveState != nullptr ? liveState->apps : rememberedApps);

    struct SatSortEntry {
        models::ScreenAppDto app;
        QString displayName;
        dish::screen::LibraryItemKey key;
    };
    std::vector<SatSortEntry> items;
    items.reserve(static_cast<std::size_t>(sourceList.size()));
    for (models::ScreenAppDto app : sourceList) {
        if (app.hidden) { continue; }
        if (const auto liveIt = liveById.constFind(app.id); liveIt != liveById.constEnd()) {
            app.running = liveIt.value()->running;
            app.closing = liveIt.value()->closing;
            app.stillRunning = liveIt.value()->stillRunning;
            app.closeState = liveIt.value()->closeState;
        }
        if (closingAppId.has_value() && *closingAppId == app.id) { app.closing = true; }
        if (stillRunningAppId.has_value() && *stillRunningAppId == app.id) {
            app.stillRunning = true;
        }
        QString dispName = isDesktopAppDto(app) ? QStringLiteral("Desktop")
                                                : (!app.name.isEmpty() ? app.name : app.id);
        const bool hasCustom = hasCustomFn && hasCustomFn(connectionId, app.id);
        dish::screen::LibraryItemKey key = libraryKeyForSatellite(app, dispName, hasCustom);
        items.push_back(SatSortEntry{std::move(app), std::move(dispName), std::move(key)});
    }
    std::sort(items.begin(), items.end(), [](const SatSortEntry& a, const SatSortEntry& b) {
        const bool aLaunch = dish::screen::isWidescreenLauncherItem(a.key);
        const bool bLaunch = dish::screen::isWidescreenLauncherItem(b.key);
        if (aLaunch != bLaunch) { return aLaunch && !bLaunch; }
        return aLaunch ? dish::screen::compareLauncherItems(a.key, b.key)
                       : dish::screen::compareLibraryItems(a.key, b.key);
    });

    out.reserve(items.size());
    for (const auto& entry : items) {
        const auto& app = entry.app;
        const bool desk = isDesktopAppDto(app);
        const bool coverAvail = app.art.cover.available || app.hasArt;
        const bool heroAvail = app.art.hero.available;
        const bool logoAvail = app.art.logo.available;
        const bool coverCached =
            artCache_ != nullptr &&
            artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("cover"));
        const bool heroCached =
            artCache_ != nullptr &&
            artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("hero"));
        const bool logoCached =
            artCache_ != nullptr &&
            artCache_->hasCachedArt(connectionId, app.id, QStringLiteral("logo"));
        const QString cachedAspect =
            artCache_ != nullptr
                ? artCache_->aspectFor(connectionId, app.id, QStringLiteral("cover"))
                : QString();

        LibraryAppItem item;
        item.appId = app.id;
        item.name = entry.displayName;
        item.sortTitle = app.sortTitle.isEmpty() ? entry.displayName : app.sortTitle;
        item.kind = app.kind;
        item.category = app.category.isEmpty()
                            ? (desk ? QStringLiteral("desktop") : QStringLiteral("game"))
                            : app.category;
        item.source = app.source;
        item.isDesktop = desk;
        item.installed = app.installed;
        item.running = !desk && app.running;
        item.closing = app.closing;
        item.stillRunning = app.stillRunning;
        item.closable = app.closable && !desk;
        item.lastPlayed = app.lastPlayed;
        item.playtimeMinutes = app.playtimeMinutes;
        item.sizeOnDiskBytes = app.sizeOnDiskBytes;
        item.releaseYear = app.releaseYear;
        item.genres = app.genres;
        item.favorite = app.favorite;
        item.hidden = app.hidden;
        item.hdrSupported = app.hdrSupported;
        item.hasCustomSettings = entry.key.hasCustomSettings;
        item.monogram = QString::fromStdString(dish::library::fallbackMonogram(entry.key.name));
        item.fallbackPaletteIdx =
            static_cast<int>(dish::library::fallbackPaletteIndex(entry.key.id));
        item.hasArt = coverCached;
        item.artAvailable = coverAvail;
        item.artAspect = !cachedAspect.isEmpty() ? cachedAspect : app.art.cover.aspect;
        item.artUrl = (coverAvail || coverCached) && artCache_ != nullptr
                          ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("cover"))
                          : QString();
        item.hasHeroArt = heroCached;
        item.heroArtAvailable = heroAvail;
        item.heroArtUrl = (heroAvail || heroCached) && artCache_ != nullptr
                              ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("hero"))
                              : QString();
        item.hasLogoArt = logoCached;
        item.logoArtAvailable = logoAvail;
        item.logoArtUrl = (logoAvail || logoCached) && artCache_ != nullptr
                              ? artCache_->imageUrl(connectionId, app.id, QStringLiteral("logo"))
                              : QString();
        out.push_back(std::move(item));
    }
    return out;
}

void AppLibraryCoordinator::purgeConnection(const QString& connectionId) {
    if (artCache_ != nullptr) { artCache_->purgeConnection(connectionId); }
    purgeOfflineLibraryCache(connectionId);
    records_.remove(connectionId);
}

void AppLibraryCoordinator::migrateConnectionId(const QString& oldId, const QString& newId) {
    if (oldId == newId) { return; }
    if (records_.contains(oldId)) { records_.insert(newId, records_.take(oldId)); }
}

void AppLibraryCoordinator::queueArtReadyNotification(const QString& connectionId,
                                                      const QString& appId) {
    pendingArtReady_[connectionId].insert(appId);
    if (!artNotifyTimer_.isActive()) { artNotifyTimer_.start(); }
}

void AppLibraryCoordinator::flushPendingArtReady() {
    const auto batch = std::move(pendingArtReady_);
    pendingArtReady_.clear();
    for (auto it = batch.constBegin(); it != batch.constEnd(); ++it) {
        QStringList ids;
        ids.reserve(it.value().size());
        for (const QString& id : it.value()) { ids.append(id); }
        Q_EMIT appArtReady(it.key(), ids);
    }
}

QString AppLibraryCoordinator::offlineLibraryPathFor(const QString& connectionId) {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    const QString root = !base.isEmpty()
                             ? (base + QStringLiteral("/com.tinkernorth.Dish/library"))
                             : (QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                                QStringLiteral("/library"));
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(connectionId.toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(32));
    return root + QLatin1Char('/') + hash + QStringLiteral(".json");
}

void AppLibraryCoordinator::ensureOfflineLibraryLoaded(const QString& connectionId,
                                                       PcLibraryRecord& rec) const {
    if (rec.offlineLibraryLoaded || !rec.libraryApps.isEmpty()) { return; }
    rec.offlineLibraryLoaded = true;
    QFile f(offlineLibraryPathFor(connectionId));
    if (!f.open(QIODevice::ReadOnly)) { return; }
    const QByteArray raw = f.read(qint64{8} * 1024 * 1024);
    f.close();
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) { return; }
    for (const auto& entry : doc.array()) {
        if (entry.isObject()) {
            rec.libraryApps.append(models::ScreenAppDto::fromJson(entry.toObject()));
        }
    }
}

void AppLibraryCoordinator::saveOfflineLibraryCache(const QString& connectionId,
                                                    const QList<models::ScreenAppDto>& apps) const {
    const QString path = offlineLibraryPathFor(connectionId);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonArray arr;
    for (const auto& app : apps) { arr.append(app.toJson()); }
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) { return; }
    const QByteArray bytes = QJsonDocument(arr).toJson(QJsonDocument::Compact);
    if (out.write(bytes) == bytes.size()) { out.commit(); }
}

void AppLibraryCoordinator::purgeOfflineLibraryCache(const QString& connectionId) const {
    QFile::remove(offlineLibraryPathFor(connectionId));
}

} // namespace dish::composer
