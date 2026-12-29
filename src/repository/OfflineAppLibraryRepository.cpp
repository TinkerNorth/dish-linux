// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/OfflineAppLibraryRepository.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <utility>

namespace dish::repository {

OfflineAppLibraryRepository::OfflineAppLibraryRepository(QString rootDir)
    : rootDir_(std::move(rootDir)) {}

QString OfflineAppLibraryRepository::defaultRootDir() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    return !base.isEmpty() ? (base + QStringLiteral("/com.tinkernorth.Dish/library"))
                           : (QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                              QStringLiteral("/library"));
}

QString OfflineAppLibraryRepository::pathFor(const QString& connectionId) const {
    const QString root = rootDir_.isEmpty() ? defaultRootDir() : rootDir_;
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(connectionId.toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(32));
    return root + QLatin1Char('/') + hash + QStringLiteral(".json");
}

QList<models::ScreenAppDto> OfflineAppLibraryRepository::load(const QString& connectionId) const {
    QList<models::ScreenAppDto> out;
    if (connectionId.isEmpty()) { return out; }
    QFile f(pathFor(connectionId));
    if (!f.open(QIODevice::ReadOnly)) { return out; }
    const QByteArray raw = f.read(qint64{8} * 1024 * 1024);
    f.close();
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) { return out; }
    for (const auto& entry : doc.array()) {
        if (entry.isObject()) { out.append(models::ScreenAppDto::fromJson(entry.toObject())); }
    }
    return out;
}

void OfflineAppLibraryRepository::save(const QString& connectionId,
                                       const QList<models::ScreenAppDto>& apps) const {
    if (connectionId.isEmpty()) { return; }
    const QString path = pathFor(connectionId);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QJsonArray arr;
    for (const auto& app : apps) { arr.append(app.toJson()); }
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) { return; }
    out.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    out.commit();
}

void OfflineAppLibraryRepository::purge(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return; }
    QFile::remove(pathFor(connectionId));
}

} // namespace dish::repository
