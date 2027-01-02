// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/SatelliteSharedKeyRepository.h"

#include "repository/AppSettings.h"
#include "repository/SettingsKeys.h"

#include <QStringList>

#include <algorithm>

namespace dish::repository {

SatelliteSharedKeyRepository::SatelliteSharedKeyRepository(std::shared_ptr<QSettings> settings,
                                                           std::shared_ptr<SecretStorePort> secrets,
                                                           bool mixedStanding)
    : settings_(settings ? std::move(settings) : repository::makeSettings()),
      secrets_(std::move(secrets)), mixedStanding_(mixedStanding) {}

bool SatelliteSharedKeyRepository::keyringUsable() const {
    return secrets_ != nullptr && secrets_->available();
}

std::optional<QString> SatelliteSharedKeyRepository::readKeyLocked(const QString& id) const {
    const QString settingsKey = QLatin1String(keys::kSharedKeyPrefix) + id;

    if (keyringUsable()) {
        if (auto fromKeyring = secrets_->read(id)) {
            // The keyring is authoritative once it holds the key, so any copy
            // still in the config file is stale plaintext or an obsolete refusal.
            if (settings_->contains(settingsKey)) {
                settings_->remove(settingsKey);
                settings_->sync();
            }
            return fromKeyring;
        }

        // Not in the keyring yet. A non-empty key still in the config file is a
        // pre-keyring install, so move it across on the way past. An empty value
        // is a refusal marker and stays in settings_ untouched.
        auto legacy = settings_->value(settingsKey).toString();
        if (legacy.isEmpty()) { return std::nullopt; }
        if (secrets_->write(id, legacy)) {
            settings_->remove(settingsKey);
            settings_->sync();
        }
        return legacy;
    }

    auto v = settings_->value(settingsKey).toString();
    if (v.isEmpty()) { return std::nullopt; }
    return v;
}

bool SatelliteSharedKeyRepository::isRefusedLocked(const QString& id) const {
    if (keyringUsable() && secrets_->read(id).has_value()) { return false; }
    const QString settingsKey = QLatin1String(keys::kSharedKeyPrefix) + id;
    return settings_->contains(settingsKey) && settings_->value(settingsKey).toString().isEmpty();
}

void SatelliteSharedKeyRepository::writeKeyLocked(const QString& id, const QString& keyHex) {
    const QString settingsKey = QLatin1String(keys::kSharedKeyPrefix) + id;
    if (keyringUsable() && secrets_->write(id, keyHex)) {
        // Clears any pre-keyring plaintext copy or prior refusal marker.
        settings_->remove(settingsKey);
        settings_->sync();
        return;
    }
    // Plaintext hex in a 0600 file — the documented fallback. See the header.
    settings_->setValue(settingsKey, keyHex);
    restrictSettingsPermissions();
}

void SatelliteSharedKeyRepository::removeLocked(const QString& id) {
    // Both stores, unconditionally: a forget must not leave a copy or refusal
    // marker anywhere that a later read could resurrect.
    if (keyringUsable()) { secrets_->erase(id); }
    settings_->remove(QLatin1String(keys::kSharedKeyPrefix) + id);
}

std::optional<QString> SatelliteSharedKeyRepository::get(const QString& id) const {
    if (mixedStanding_) { return std::nullopt; }
    std::lock_guard<std::mutex> lock(mutex_);
    return readKeyLocked(id);
}

std::vector<QString> SatelliteSharedKeyRepository::all() const {
    if (mixedStanding_) { return {}; }
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<QString> out;

    if (keyringUsable()) {
        for (const auto& id : secrets_->ids()) {
            if (auto value = secrets_->read(id)) { out.push_back(*value); }
        }
    }

    // The file is still read even with a keyring present: until every id has been
    // through get() once, some keys are in one store and some in the other, and a
    // caller counting keys must not see the set shrink mid-migration. Empty values
    // are refusal markers and are skipped.
    const QString prefix = QLatin1String(keys::kSharedKeyPrefix);
    for (const auto& key : settings_->allKeys()) {
        if (!key.startsWith(prefix)) { continue; }
        const auto v = settings_->value(key).toString();
        if (v.isEmpty()) { continue; }
        if (std::find(out.begin(), out.end(), v) == out.end()) { out.push_back(v); }
    }
    return out;
}

void SatelliteSharedKeyRepository::put(const QString& id, const QString& keyHex) {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    writeKeyLocked(id, keyHex);
}

void SatelliteSharedKeyRepository::remove(const QString& id) {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    removeLocked(id);
}

void SatelliteSharedKeyRepository::refuse(const QString& id) {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    if (keyringUsable()) { secrets_->erase(id); }
    settings_->setValue(QLatin1String(keys::kSharedKeyPrefix) + id, QString());
}

bool SatelliteSharedKeyRepository::isRefused(const QString& id) const {
    if (mixedStanding_) { return false; }
    std::lock_guard<std::mutex> lock(mutex_);
    return isRefusedLocked(id);
}

void SatelliteSharedKeyRepository::move(const QString& from, const QString& to) {
    if (mixedStanding_ || from == to) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!readKeyLocked(to).has_value()) {
        if (const auto key = readKeyLocked(from)) {
            writeKeyLocked(to, *key);
        } else if (isRefusedLocked(from)) {
            settings_->setValue(QLatin1String(keys::kSharedKeyPrefix) + to, QString());
        }
    }
    removeLocked(from);
}

void SatelliteSharedKeyRepository::clear() {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    if (keyringUsable()) {
        for (const auto& id : secrets_->ids()) { secrets_->erase(id); }
    }
    const QString prefix = QLatin1String(keys::kSharedKeyPrefix);
    QStringList toRemove;
    for (const auto& key : settings_->allKeys()) {
        if (key.startsWith(prefix)) { toRemove.append(key); }
    }
    for (const auto& key : toRemove) { settings_->remove(key); }
}

} // namespace dish::repository
