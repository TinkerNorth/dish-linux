// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/AppSettings.h"
#include "repository/QSettingsJsonRows.h"
#include "repository/RememberedSatelliteRepository.h"

#include "repository/SettingsKeys.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonObject>

namespace dish::repository {

namespace {

// Keying by the storage key rather than the row's own `id` is what makes this a
// faithful Map<K,V>: put(key, value)/get(key) round-trip verbatim even when the
// value's id differs from the key. RepositoryContract pins that.
constexpr const char* kSchemaKey = "k"; // entry storage key
constexpr const char* kSchemaVal = "v"; // entry row object

} // namespace

RememberedSatelliteRepository::RememberedSatelliteRepository(std::shared_ptr<QSettings> settings)
    : settings_(settings ? std::move(settings) : repository::makeSettings()) {}

std::optional<QMap<QString, models::RememberedWifi>>
RememberedSatelliteRepository::readEntries() const {
    const auto loaded = loadJsonArray(*settings_, QLatin1String(keys::kSatelliteListKey));
    if (loaded.isCorrupt()) { return std::nullopt; }
    QMap<QString, models::RememberedWifi> entries;
    for (const auto& e : loaded.array) {
        if (!e.isObject()) { continue; }
        const auto eo = e.toObject();
        if (eo.contains(QLatin1String(kSchemaKey)) &&
            eo.value(QLatin1String(kSchemaVal)).isObject()) {
            // Current shape: {k, v} pairs under a wrapper, preserving the storage key
            // independently of the row's id.
            const QString key = eo.value(QLatin1String(kSchemaKey)).toString();
            const auto row =
                models::RememberedWifi::fromJson(eo.value(QLatin1String(kSchemaVal)).toObject());
            if (!key.isEmpty()) { entries.insert(key, row); }
        } else {
            // Migrated shape: a plain JSON array of rows keyed by row id.
            const auto row = models::RememberedWifi::fromJson(eo);
            if (!row.id.isEmpty()) { entries.insert(row.id, row); }
        }
    }
    return entries;
}

void RememberedSatelliteRepository::writeEntries(
    const QMap<QString, models::RememberedWifi>& entries) {
    QJsonArray arr;
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        arr.append(QJsonObject{{kSchemaKey, it.key()}, {kSchemaVal, it.value().toJson()}});
    }
    writeJsonArray(*settings_, QLatin1String(keys::kSatelliteListKey), arr, /*wrapEntries=*/true);
}

std::optional<models::RememberedWifi> RememberedSatelliteRepository::get(const QString& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    if (!entries.has_value()) { return std::nullopt; }
    const auto it = entries->constFind(id);
    if (it == entries->constEnd()) { return std::nullopt; }
    return *it;
}

std::vector<models::RememberedWifi> RememberedSatelliteRepository::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    if (!entries.has_value()) { return {}; }
    std::vector<models::RememberedWifi> out;
    out.reserve(static_cast<std::size_t>(entries->size()));
    for (const auto& v : *entries) { out.push_back(v); }
    return out;
}

void RememberedSatelliteRepository::put(const QString& id, const models::RememberedWifi& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (!entries.has_value()) {
        qWarning() << "RememberedSatelliteRepository: refusing to overwrite unreadable"
                   << keys::kSatelliteListKey;
        return;
    }
    entries->insert(id, value); // storage key authoritative; value stored verbatim
    writeEntries(*entries);
}

void RememberedSatelliteRepository::remove(const QString& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (!entries.has_value()) {
        qWarning() << "RememberedSatelliteRepository: refusing to overwrite unreadable"
                   << keys::kSatelliteListKey;
        return;
    }
    entries->remove(id);
    writeEntries(*entries);
}

void RememberedSatelliteRepository::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_->remove(QLatin1String(keys::kSatelliteListKey));
}

} // namespace dish::repository
