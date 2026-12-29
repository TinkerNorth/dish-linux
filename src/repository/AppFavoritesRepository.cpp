// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/AppFavoritesRepository.h"

#include "repository/AppSettings.h"

#include <QSettings>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace dish::repository {

AppFavoritesRepository::AppFavoritesRepository(std::shared_ptr<QSettings> settings)
    : settings_(std::move(settings)) {}

QString AppFavoritesRepository::keyFor(const QString& connectionId, const QString& appId) {
    return connectionId + QLatin1Char('\x1f') + appId;
}

QSet<QString> AppFavoritesRepository::load() const {
    auto s = settings_ ? settings_ : makeSettings();
    QSet<QString> out;
    const QStringList stored = s->value(QStringLiteral("library/favorites")).toStringList();
    for (const QString& entry : stored) {
        if (!entry.isEmpty()) { out.insert(entry); }
    }
    return out;
}

void AppFavoritesRepository::save(const QSet<QString>& keys) const {
    auto s = settings_ ? settings_ : makeSettings();
    QStringList list;
    list.reserve(keys.size());
    for (const QString& entry : keys) { list.append(entry); }
    std::sort(list.begin(), list.end());
    s->setValue(QStringLiteral("library/favorites"), list);
    s->sync();
}

} // namespace dish::repository
