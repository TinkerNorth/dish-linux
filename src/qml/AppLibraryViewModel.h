// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for the App Library (games + launchers models,
// favorites, scanning, and art fetching), exposed at `App.library`.

#pragma once

#include "composer/MultiStreamController.h"
#include "qml/AppLibraryModel.h"
#include "repository/AppFavoritesRepository.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>

namespace dish::qml {

class AppLibraryViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::AppLibraryModel* appLibraryModel READ appLibraryModel CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryModel* appLaunchersModel READ appLaunchersModel CONSTANT)

  public:
    AppLibraryViewModel(composer::MultiStreamController* multiStream,
                        repository::IAppFavoritesRepository* favorites, QObject* parent = nullptr);
    ~AppLibraryViewModel() override = default;

    AppLibraryViewModel(const AppLibraryViewModel&) = delete;
    AppLibraryViewModel& operator=(const AppLibraryViewModel&) = delete;

    AppLibraryModel* appLibraryModel() noexcept { return &appLibraryModel_; }
    AppLibraryModel* appLaunchersModel() noexcept { return &appLaunchersModel_; }

    Q_INVOKABLE void bindAppLibraryPc(const QString& connectionId);
    Q_INVOKABLE void toggleAppFavorite(const QString& connectionId, const QString& appId);
    Q_INVOKABLE bool isAppFavorite(const QString& connectionId, const QString& appId) const;
    Q_INVOKABLE void refreshAppLibrary(const QString& connectionId);
    Q_INVOKABLE bool isAppLibraryScanning(const QString& connectionId) const;
    Q_INVOKABLE QVariantList allAppsFor(const QString& connectionId) const;
    Q_INVOKABLE void requestAppArt(const QString& connectionId, const QString& appId,
                                   const QString& variant = QStringLiteral("cover"));
    Q_INVOKABLE QString formatPlaytime(int minutes) const;
    Q_INVOKABLE QString formatInstallSize(qint64 bytes) const;

    void syncModels();
    void setTestAppsFor(const QString& connectionId, const QVariantList& apps);
    void clearTestOverrides();

  Q_SIGNALS:
    void libraryChanged();

  private:
    void onAppArtReady(const QString& connId, const QStringList& appIds);
    QSet<QString> loadFavoritesForPc(const QString& connectionId) const;
    void saveFavoritesForPc(const QString& connectionId, const QSet<QString>& favs) const;

    composer::MultiStreamController* multiStream_ = nullptr;
    repository::IAppFavoritesRepository* favorites_ = nullptr;
    AppLibraryModel appLibraryModel_;
    AppLibraryModel appLaunchersModel_;
    QString boundPcId_;
    QHash<QString, QVariantList> testAppsByPc_;
    mutable QHash<QString, QSet<QString>> fallbackFavorites_;
};

} // namespace dish::qml
