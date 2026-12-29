// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppLibraryViewModel.h"

#include "qml/PlayViewMaps.h"

#include <QCoreApplication>
#include <QLocale>
#include <QVariantMap>

namespace dish::qml {

AppLibraryViewModel::AppLibraryViewModel(composer::MultiStreamController* multiStream,
                                         repository::IAppFavoritesRepository* favorites,
                                         QObject* parent)
    : QObject(parent), multiStream_(multiStream), favorites_(favorites),
      appLibraryModel_(QStringLiteral("games"), this),
      appLaunchersModel_(QStringLiteral("launchers"), this) {
    if (multiStream_ != nullptr) {
        QObject::connect(multiStream_, &composer::MultiStreamController::stateChanged, this,
                         &AppLibraryViewModel::syncModels);
        QObject::connect(multiStream_, &composer::MultiStreamController::appArtReady, this,
                         &AppLibraryViewModel::onAppArtReady);
    }
}

void AppLibraryViewModel::bindAppLibraryPc(const QString& connectionId) {
    if (boundPcId_ == connectionId && appLibraryModel_.connectionId() == connectionId) { return; }
    boundPcId_ = connectionId;
    const QSet<QString> favs = loadFavoritesForPc(connectionId);
    appLibraryModel_.setLocalFavorites(favs);
    appLaunchersModel_.setLocalFavorites(favs);
    syncModels();
}

void AppLibraryViewModel::toggleAppFavorite(const QString& connectionId, const QString& appId) {
    if (connectionId.isEmpty() || appId.isEmpty()) { return; }
    QSet<QString> favs = loadFavoritesForPc(connectionId);
    if (favs.contains(appId)) {
        favs.remove(appId);
    } else {
        favs.insert(appId);
    }
    saveFavoritesForPc(connectionId, favs);
    if (connectionId == boundPcId_) {
        appLibraryModel_.setLocalFavorites(favs);
        appLaunchersModel_.setLocalFavorites(favs);
    }
    Q_EMIT libraryChanged();
}

bool AppLibraryViewModel::isAppFavorite(const QString& connectionId, const QString& appId) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return false; }
    return loadFavoritesForPc(connectionId).contains(appId);
}

void AppLibraryViewModel::refreshAppLibrary(const QString& connectionId) {
    if (multiStream_ != nullptr) { multiStream_->refreshAppLibrary(connectionId); }
}

bool AppLibraryViewModel::isAppLibraryScanning(const QString& connectionId) const {
    return multiStream_ != nullptr && multiStream_->library().isAppLibraryScanning(connectionId);
}

QVariantList AppLibraryViewModel::allAppsFor(const QString& connectionId) const {
    if (const auto it = testAppsByPc_.constFind(connectionId); it != testAppsByPc_.constEnd()) {
        return it.value();
    }
    if (multiStream_ == nullptr || connectionId.isEmpty()) { return {}; }
    return projectLibraryApps(multiStream_->sortedAppsFor(connectionId));
}

void AppLibraryViewModel::requestAppArt(const QString& connectionId, const QString& appId,
                                        const QString& variant) {
    if (multiStream_ != nullptr) {
        multiStream_->library().requestAppArt(connectionId, appId, variant);
    }
}

QString AppLibraryViewModel::formatPlaytime(int minutes) const {
    if (minutes <= 0) { return {}; }
    const QLocale locale;
    if (minutes < 60) {
        return QCoreApplication::translate("AppLibraryPage", "%1 min")
            .arg(locale.toString(minutes));
    }
    const double hours = static_cast<double>(minutes) / 60.0;
    return QCoreApplication::translate("AppLibraryPage", "%1 hrs")
        .arg(locale.toString(hours, 'f', minutes >= 600 ? 0 : 1));
}

QString AppLibraryViewModel::formatInstallSize(qint64 bytes) const {
    if (bytes <= 0) { return {}; }
    return QLocale().formattedDataSize(bytes, 1);
}

void AppLibraryViewModel::syncModels() {
    if (boundPcId_.isEmpty()) {
        appLibraryModel_.setSourceApps(QString(), QVariantList{});
        appLaunchersModel_.setSourceApps(QString(), QVariantList{});
        return;
    }
    const QVariantList apps = allAppsFor(boundPcId_);
    appLibraryModel_.setSourceApps(boundPcId_, apps);
    appLaunchersModel_.setSourceApps(boundPcId_, apps);
}

void AppLibraryViewModel::setTestAppsFor(const QString& connectionId, const QVariantList& apps) {
    testAppsByPc_.insert(connectionId, apps);
    if (connectionId == boundPcId_) { syncModels(); }
    Q_EMIT libraryChanged();
}

void AppLibraryViewModel::clearTestOverrides() {
    testAppsByPc_.clear();
    fallbackFavorites_.clear();
    boundPcId_.clear();
    syncModels();
    Q_EMIT libraryChanged();
}

void AppLibraryViewModel::onAppArtReady(const QString& connId, const QStringList& appIds) {
    if (connId != boundPcId_ || appIds.isEmpty()) { return; }
    const QVariantList fresh = allAppsFor(connId);
    QHash<QString, QVariantMap> byId;
    byId.reserve(appIds.size());
    for (const QVariant& item : fresh) {
        const QVariantMap m = item.toMap();
        const QString id = m.value(QStringLiteral("appId")).toString();
        if (appIds.contains(id)) { byId.insert(id, m); }
    }
    if (byId.isEmpty()) { return; }
    const auto updater = [&byId](AppLibraryRow& row) {
        const auto it = byId.constFind(row.appId);
        if (it == byId.constEnd()) { return; }
        const QVariantMap& m = it.value();
        row.hasArt = m.value(QStringLiteral("hasArt")).toBool();
        row.artAvailable = m.value(QStringLiteral("artAvailable")).toBool();
        row.artAspect = m.value(QStringLiteral("artAspect")).toString();
        row.artUrl = m.value(QStringLiteral("artUrl")).toString();
        row.hasHeroArt = m.value(QStringLiteral("hasHeroArt")).toBool();
        row.heroArtUrl = m.value(QStringLiteral("heroArtUrl")).toString();
        row.hasLogoArt = m.value(QStringLiteral("hasLogoArt")).toBool();
        row.logoArtUrl = m.value(QStringLiteral("logoArtUrl")).toString();
    };
    appLibraryModel_.notifyArtReady(connId, appIds, updater);
    appLaunchersModel_.notifyArtReady(connId, appIds, updater);
}

QSet<QString> AppLibraryViewModel::loadFavoritesForPc(const QString& connectionId) const {
    if (favorites_ != nullptr) { return favorites_->loadForPc(connectionId); }
    return fallbackFavorites_.value(connectionId);
}

void AppLibraryViewModel::saveFavoritesForPc(const QString& connectionId,
                                             const QSet<QString>& favs) const {
    if (favorites_ != nullptr) {
        favorites_->saveForPc(connectionId, favs);
        return;
    }
    fallbackFavorites_.insert(connectionId, favs);
}

} // namespace dish::qml
