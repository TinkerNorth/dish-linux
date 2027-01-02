// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/AppFavoritesRepository.h"

#include "repository/AppSettings.h"

#include <QSettings>
#include <QStringList>

#include <utility>

namespace dish::repository {

namespace {

QString favoritesKeyFor(const QString& connectionId) {
    return QStringLiteral("libraryFavorites/%1").arg(connectionId);
}

} // namespace

AppFavoritesRepository::AppFavoritesRepository(std::shared_ptr<QSettings> settings)
    : settings_(std::move(settings)) {}

QSet<QString> AppFavoritesRepository::loadForPc(const QString& connectionId) const {
    QSet<QString> out;
    if (connectionId.isEmpty()) { return out; }
    const QString key = favoritesKeyFor(connectionId);
    const std::unique_ptr<QSettings> owned = settings_ == nullptr ? makeSettings() : nullptr;
    const QSettings* s = settings_ != nullptr ? settings_.get() : owned.get();
    if (s == nullptr || s->status() != QSettings::NoError) { return out; }
    const QStringList list = s->value(key).toStringList();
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
    const QString key = favoritesKeyFor(connectionId);
    const std::unique_ptr<QSettings> owned = settings_ == nullptr ? makeSettings() : nullptr;
    QSettings* s = settings_ != nullptr ? settings_.get() : owned.get();
    if (s == nullptr || s->status() != QSettings::NoError) { return; }
    s->setValue(key, list);
    s->sync();
}

void AppFavoritesRepository::removeForPc(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return; }
    const std::unique_ptr<QSettings> owned = settings_ == nullptr ? makeSettings() : nullptr;
    QSettings* s = settings_ != nullptr ? settings_.get() : owned.get();
    if (s == nullptr || s->status() != QSettings::NoError) { return; }
    s->remove(favoritesKeyFor(connectionId));
    s->sync();
}

void AppFavoritesRepository::migratePcId(const QString& oldId, const QString& newId) const {
    if (oldId.isEmpty() || newId.isEmpty() || oldId == newId) { return; }
    const QSet<QString> oldFavs = loadForPc(oldId);
    if (!oldFavs.isEmpty() && loadForPc(newId).isEmpty()) { saveForPc(newId, oldFavs); }
    removeForPc(oldId);
}

} // namespace dish::repository
