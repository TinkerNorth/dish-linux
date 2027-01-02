// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/QSettingsJsonRows.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace dish::repository {

JsonArrayLoad loadJsonArray(const QSettings& settings, const QString& key) {
    if (settings.status() != QSettings::NoError) { return {JsonLoadStatus::Corrupt, {}}; }
    if (!settings.contains(key)) { return {JsonLoadStatus::Missing, {}}; }
    const auto raw = settings.value(key).toByteArray();
    if (raw.isEmpty()) { return {JsonLoadStatus::Missing, {}}; }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError) { return {JsonLoadStatus::Corrupt, {}}; }
    if (doc.isArray()) { return {JsonLoadStatus::Ok, doc.array()}; }
    if (doc.isObject()) {
        const auto entries = doc.object().value(QLatin1String("entries"));
        if (entries.isArray()) { return {JsonLoadStatus::Ok, entries.toArray()}; }
    }
    return {JsonLoadStatus::Corrupt, {}};
}

JsonObjectLoad loadJsonObject(const QSettings& settings, const QString& key) {
    if (settings.status() != QSettings::NoError) { return {JsonLoadStatus::Corrupt, {}}; }
    if (!settings.contains(key)) { return {JsonLoadStatus::Missing, {}}; }
    const auto raw = settings.value(key).toByteArray();
    if (raw.isEmpty()) { return {JsonLoadStatus::Missing, {}}; }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return {JsonLoadStatus::Corrupt, {}};
    }
    return {JsonLoadStatus::Ok, doc.object()};
}

QJsonArray readJsonArray(const QSettings& settings, const QString& key) {
    return loadJsonArray(settings, key).array;
}

void writeJsonArray(QSettings& settings, const QString& key, const QJsonArray& rows,
                    bool wrapEntries) {
    const QJsonDocument doc = wrapEntries
                                  ? QJsonDocument(QJsonObject{{QStringLiteral("entries"), rows}})
                                  : QJsonDocument(rows);
    settings.setValue(key, doc.toJson(QJsonDocument::Compact));
}

} // namespace dish::repository
