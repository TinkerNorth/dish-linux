// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/AppFavoritesRepository.h"

#include <QSettings>
#include <QStringList>

#include <utility>

namespace dish::repository {

AppFavoritesRepository::AppFavoritesRepository(std::shared_ptr<QSettings> settings)
    : settings_(std::move(settings)) {}

QSet<QString> AppFavoritesRepository::loadForPc(const QString& connectionId) const {
    QSet<QString> out;
    if (connectionId.isEmpty()) { return out; }
    const QString key = QStringLiteral("libraryFavorites/%1").arg(connectionId);
    const QStringList list = settings_ != nullptr
                                 ? settings_->value(key).toStringList()
                                 : QSettings(QStringLiteral("TinkerNorth"), QStringLiteral("Dish"))
                                       .value(key)
                                       .toStringList();
    for (const QString& id : list) {
        if (!id.isEmpty()) { out.insert(id); }
    }
    return out;
}

void AppFavoritesRepository::saveForPc(const QString& connectionId,
                                       const QSet<QString>& favs) const {
    if (connectionId.isEmpty()) { return; }
    QStringList list(favs.cbegin(), favs.cend());
    list.sort();
    const QString key = QStringLiteral("libraryFavorites/%1").arg(connectionId);
    if (settings_ != nullptr) {
        settings_->setValue(key, list);
        settings_->sync();
        return;
    }
    QSettings s(QStringLiteral("TinkerNorth"), QStringLiteral("Dish"));
    s.setValue(key, list);
}

} // namespace dish::repository
