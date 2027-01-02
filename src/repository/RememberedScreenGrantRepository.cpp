// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/RememberedScreenGrantRepository.h"

#include "repository/AppSettings.h"
#include "repository/QSettingsJsonRows.h"
#include "repository/SettingsKeys.h"

#include <QJsonArray>

namespace dish::repository {

RememberedScreenGrantRepository::RememberedScreenGrantRepository(
    std::shared_ptr<QSettings> settings, bool mixedStanding)
    : settings_(settings ? std::move(settings) : makeSettings()), mixedStanding_(mixedStanding) {}

std::optional<QMap<QString, models::RememberedScreenGrant>>
RememberedScreenGrantRepository::readEntries() const {
    const auto loaded = loadJsonArray(*settings_, QLatin1String(keys::kScreenGrantsKey));
    if (loaded.isCorrupt()) { return std::nullopt; }
    QMap<QString, models::RememberedScreenGrant> out;
    for (const auto& entry : loaded.array) {
        if (!entry.isObject()) { continue; }
        auto g = models::RememberedScreenGrant::fromJson(entry.toObject());
        if (!g.id.isEmpty()) { out.insert(g.id, g); }
    }
    return out;
}

void RememberedScreenGrantRepository::writeEntries(
    const QMap<QString, models::RememberedScreenGrant>& entries) {
    QJsonArray arr;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        arr.append(it.value().toJson());
    }
    writeJsonArray(*settings_, QLatin1String(keys::kScreenGrantsKey), arr);
}

std::optional<models::RememberedScreenGrant>
RememberedScreenGrantRepository::get(const QString& id) const {
    if (mixedStanding_) { return std::nullopt; }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    if (!entries.has_value()) { return std::nullopt; }
    const auto it = entries->constFind(id);
    if (it == entries->cend()) { return std::nullopt; }
    return it.value();
}

std::vector<models::RememberedScreenGrant> RememberedScreenGrantRepository::all() const {
    if (mixedStanding_) { return {}; }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entries = readEntries();
    if (!entries.has_value()) { return {}; }
    std::vector<models::RememberedScreenGrant> out;
    out.reserve(static_cast<std::size_t>(entries->size()));
    for (auto it = entries->cbegin(); it != entries->cend(); ++it) { out.push_back(it.value()); }
    return out;
}

void RememberedScreenGrantRepository::put(const QString& id,
                                          const models::RememberedScreenGrant& value) {
    if (mixedStanding_ || id.isEmpty()) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (!entries.has_value()) { return; }
    models::RememberedScreenGrant normalized = value;
    normalized.id = id;
    if (const auto it = entries->constFind(id); it != entries->cend() && it.value() == normalized) {
        return;
    }
    entries->insert(id, normalized);
    writeEntries(*entries);
}

void RememberedScreenGrantRepository::remove(const QString& id) {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto entries = readEntries();
    if (!entries.has_value()) { return; }
    if (entries->remove(id) > 0) { writeEntries(*entries); }
}

void RememberedScreenGrantRepository::clear() {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    settings_->remove(QLatin1String(keys::kScreenGrantsKey));
    settings_->sync();
}

} // namespace dish::repository
