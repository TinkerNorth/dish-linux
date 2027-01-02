// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/MoonlightHostRepository.h"

#include "repository/AppSettings.h"
#include "repository/SettingsKeys.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <vector>

namespace dish::repository {

QJsonObject MoonlightHost::toJson() const {
    QJsonObject obj;
    obj.insert(QStringLiteral("uuid"), uuid);
    obj.insert(QStringLiteral("name"), name);
    obj.insert(QStringLiteral("address"), address);
    obj.insert(QStringLiteral("httpPort"), httpPort);
    obj.insert(QStringLiteral("httpsPort"), httpsPort);
    obj.insert(QStringLiteral("serverCertPem"), serverCertPem);
    obj.insert(QStringLiteral("lastAppId"), lastAppId);
    obj.insert(QStringLiteral("lastAppName"), lastAppName);
    obj.insert(QStringLiteral("controllerType"), controllerType);
    if (!macAddress.isEmpty()) { obj.insert(QStringLiteral("macAddress"), macAddress); }
    if (!vendor.isEmpty()) { obj.insert(QStringLiteral("vendor"), vendor); }
    if (doubleRefresh) { obj.insert(QStringLiteral("doubleRefresh"), true); }
    if (!virtualDisplay) { obj.insert(QStringLiteral("virtualDisplay"), false); }
    return obj;
}

std::optional<MoonlightHost> MoonlightHost::fromJson(const QJsonObject& obj) {
    MoonlightHost host;
    host.uuid = obj.value(QLatin1String("uuid")).toString();
    host.address = obj.value(QLatin1String("address")).toString();
    if (host.uuid.isEmpty() || host.address.isEmpty()) { return std::nullopt; }
    host.name = obj.value(QLatin1String("name")).toString();
    host.httpPort = obj.value(QLatin1String("httpPort")).toInt(47989);
    host.httpsPort = obj.value(QLatin1String("httpsPort")).toInt(47984);
    host.serverCertPem = obj.value(QLatin1String("serverCertPem")).toString();
    host.lastAppId = obj.value(QLatin1String("lastAppId")).toString();
    host.lastAppName = obj.value(QLatin1String("lastAppName")).toString();
    // Migrated, not trusted: a record from before the sentinel converged holds
    // 0 for Auto, and 0 on the wire is CONTROLLER_TYPE_UNKNOWN.
    host.controllerType = moonlight::migrateControllerType(
        obj.value(QLatin1String("controllerType")).toInt(kMoonlightControllerTypeAuto));
    host.macAddress = obj.value(QLatin1String("macAddress")).toString();
    host.vendor = obj.value(QLatin1String("vendor")).toString();
    host.doubleRefresh = obj.value(QLatin1String("doubleRefresh")).toBool(false);
    host.virtualDisplay = obj.value(QLatin1String("virtualDisplay")).toBool(true);
    return host;
}

QJsonObject MoonlightBinding::toJson() const {
    QJsonObject obj;
    obj.insert(QStringLiteral("slotId"), slotId);
    obj.insert(QStringLiteral("hostId"), hostUuid);
    obj.insert(QStringLiteral("controllerType"), controllerType);
    obj.insert(QStringLiteral("padIdentity"), padIdentity);
    return obj;
}

std::optional<MoonlightBinding> MoonlightBinding::fromJson(const QJsonObject& obj) {
    MoonlightBinding binding;
    binding.slotId = obj.value(QLatin1String("slotId")).toString();
    binding.hostUuid = obj.value(QLatin1String("hostId")).toString();
    if (!binding.isValid()) { return std::nullopt; }
    // Migrated as the host's pick is: 0 was Auto before the sentinel converged.
    binding.controllerType = moonlight::migrateControllerType(
        obj.value(QLatin1String("controllerType")).toInt(kMoonlightControllerTypeAuto));
    binding.padIdentity = obj.value(QLatin1String("padIdentity")).toString();
    return binding;
}

MoonlightHostRepository::MoonlightHostRepository(std::shared_ptr<QSettings> settings,
                                                 bool mixedStanding)
    : settings_(settings ? std::move(settings) : repository::makeSettings()),
      mixedStanding_(mixedStanding) {}

std::optional<QHash<QString, MoonlightHost>> MoonlightHostRepository::load() const {
    if (settings_->status() != QSettings::NoError) { return std::nullopt; }
    QHash<QString, MoonlightHost> hosts;
    const auto raw = settings_->value(QLatin1String(keys::kMoonlightHostListKey)).toByteArray();
    if (raw.isEmpty()) { return hosts; }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || (!doc.isObject() && !doc.isArray())) {
        return std::nullopt;
    }
    // A JSON object keyed by storage key; the array form is the legacy shape a
    // pre-release build wrote, still read so an in-place upgrade keeps rows.
    if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (auto host = MoonlightHost::fromJson(it.value().toObject())) {
                // operator[], not insert: QHash::insert takes the value by
                // const reference, so a std::move into it would copy.
                hosts[it.key()] = std::move(*host);
            }
        }
    } else if (doc.isArray()) {
        for (const auto& entry : doc.array()) {
            if (auto host = MoonlightHost::fromJson(entry.toObject())) {
                // As above; the key is copied out first so that it cannot be
                // read out of the host the same statement moves from.
                const QString uuid = host->uuid;
                hosts[uuid] = std::move(*host);
            }
        }
    }
    return hosts;
}

void MoonlightHostRepository::store(const QHash<QString, MoonlightHost>& hosts) {
    QJsonObject obj;
    for (auto it = hosts.constBegin(); it != hosts.constEnd(); ++it) {
        obj.insert(it.key(), it.value().toJson());
    }
    settings_->setValue(QLatin1String(keys::kMoonlightHostListKey),
                        QJsonDocument(obj).toJson(QJsonDocument::Compact));
    settings_->sync();
}

void MoonlightHostRepository::upsert(const MoonlightHost& host) {
    if (mixedStanding_ || host.uuid.isEmpty()) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto hosts = load();
    if (!hosts.has_value()) {
        qWarning() << "MoonlightHostRepository: refusing to overwrite unreadable"
                   << keys::kMoonlightHostListKey;
        return;
    }
    const auto it = hosts->constFind(host.uuid);
    if (it == hosts->constEnd()) {
        hosts->insert(host.uuid, host);
    } else {
        MoonlightHost merged = host;
        // A re-discovery carries no pairing anchor or picks; keep the stored
        // ones rather than wiping them.
        if (merged.serverCertPem.isEmpty()) { merged.serverCertPem = it->serverCertPem; }
        if (merged.lastAppId.isEmpty()) {
            merged.lastAppId = it->lastAppId;
            merged.lastAppName = it->lastAppName;
        }
        if (merged.name.isEmpty()) { merged.name = it->name; }
        if (merged.macAddress.isEmpty()) { merged.macAddress = it->macAddress; }
        if (merged.vendor.isEmpty()) { merged.vendor = it->vendor; }
        hosts->insert(host.uuid, merged);
    }
    store(*hosts);
}

std::optional<MoonlightHost> MoonlightHostRepository::get(const QString& uuid) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto hosts = load();
    if (!hosts.has_value()) { return std::nullopt; }
    const auto it = hosts->constFind(uuid);
    if (it == hosts->constEnd()) { return std::nullopt; }
    MoonlightHost out = *it;
    if (mixedStanding_) { out.serverCertPem.clear(); }
    return out;
}

std::vector<MoonlightHost> MoonlightHostRepository::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto hosts = load();
    if (!hosts.has_value()) { return {}; }
    std::vector<MoonlightHost> out;
    out.reserve(static_cast<std::size_t>(hosts->size()));
    for (const auto& host : *hosts) {
        MoonlightHost copy = host;
        if (mixedStanding_) { copy.serverCertPem.clear(); }
        out.push_back(std::move(copy));
    }
    return out;
}

void MoonlightHostRepository::put(const QString& uuid, const MoonlightHost& host) {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto hosts = load();
    if (!hosts.has_value()) {
        qWarning() << "MoonlightHostRepository: refusing to overwrite unreadable"
                   << keys::kMoonlightHostListKey;
        return;
    }
    hosts->insert(uuid, host); // storage key authoritative, value stored verbatim
    store(*hosts);
}

void MoonlightHostRepository::remove(const QString& uuid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto hosts = load();
    if (!hosts.has_value()) {
        qWarning() << "MoonlightHostRepository: refusing to overwrite unreadable"
                   << keys::kMoonlightHostListKey;
        return;
    }
    hosts->remove(uuid);
    store(*hosts);
}

void MoonlightHostRepository::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_->remove(QLatin1String(keys::kMoonlightHostListKey));
    settings_->sync();
}

bool MoonlightHostRepository::hasPairedHosts() const {
    if (mixedStanding_) { return false; }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto hosts = load();
    if (!hosts.has_value()) { return false; }
    for (const auto& host : *hosts) {
        if (host.paired()) { return true; }
    }
    return false;
}

bool MoonlightHostRepository::clearPairingTrust() {
    std::lock_guard<std::mutex> lock(mutex_);
    auto hosts = load();
    if (!hosts.has_value()) {
        qWarning() << "MoonlightHostRepository: refusing to overwrite unreadable"
                   << keys::kMoonlightHostListKey;
        return false;
    }
    bool changed = false;
    for (auto& host : *hosts) {
        if (!host.serverCertPem.isEmpty()) {
            host.serverCertPem.clear();
            changed = true;
        }
    }
    if (changed) { store(*hosts); }
    return settings_->status() == QSettings::NoError;
}

std::optional<std::vector<MoonlightBinding>> MoonlightHostRepository::loadBindings() const {
    if (settings_->status() != QSettings::NoError) { return std::nullopt; }
    std::vector<MoonlightBinding> out;
    const auto raw = settings_->value(QLatin1String(keys::kMoonlightBindingListKey)).toByteArray();
    if (raw.isEmpty()) { return out; }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) { return std::nullopt; }
    for (const auto& entry : doc.array()) {
        if (auto binding = MoonlightBinding::fromJson(entry.toObject())) {
            out.push_back(std::move(*binding));
        }
    }
    return out;
}

void MoonlightHostRepository::storeBindings(const std::vector<MoonlightBinding>& bindings) {
    QJsonArray arr;
    for (const auto& binding : bindings) { arr.append(binding.toJson()); }
    settings_->setValue(QLatin1String(keys::kMoonlightBindingListKey),
                        QJsonDocument(arr).toJson(QJsonDocument::Compact));
    settings_->sync();
}

std::vector<MoonlightBinding> MoonlightHostRepository::bindings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto list = loadBindings();
    return list.value_or(std::vector<MoonlightBinding>{});
}

std::optional<MoonlightBinding> MoonlightHostRepository::binding(const QString& slotId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto list = loadBindings();
    if (!list.has_value()) { return std::nullopt; }
    for (const auto& binding : *list) {
        if (binding.slotId == slotId) { return binding; }
    }
    return std::nullopt;
}

void MoonlightHostRepository::dropPadNumbers() {
    if (mixedStanding_) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto list = loadBindings();
    if (!list.has_value()) { return; }
    bool changed = false;
    for (std::size_t i = 0; i < list->size(); ++i) {
        if (!(*list)[i].padIdentity.isEmpty()) {
            const QString key = QStringLiteral("saved:%1").arg(i);
            if ((*list)[i].slotId != key) {
                (*list)[i].slotId = key;
                changed = true;
            }
        }
    }
    if (changed) { storeBindings(*list); }
}

void MoonlightHostRepository::rememberBinding(const MoonlightBinding& binding) {
    if (mixedStanding_ || !binding.isValid()) { return; }
    std::lock_guard<std::mutex> lock(mutex_);
    auto list = loadBindings();
    if (!list.has_value()) {
        qWarning() << "MoonlightHostRepository: refusing to overwrite unreadable"
                   << keys::kMoonlightBindingListKey;
        return;
    }
    const auto held =
        std::find_if(list->begin(), list->end(),
                     [&binding](const MoonlightBinding& b) { return b.slotId == binding.slotId; });
    if (held == list->end()) {
        list->push_back(binding);
    } else {
        *held = binding;
    }
    storeBindings(*list);
}

void MoonlightHostRepository::forgetBinding(const QString& slotId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto list = loadBindings();
    if (!list.has_value()) { return; }
    list->erase(std::remove_if(list->begin(), list->end(),
                               [&slotId](const MoonlightBinding& b) { return b.slotId == slotId; }),
                list->end());
    storeBindings(*list);
}

void MoonlightHostRepository::forgetBindingsForHost(const QString& uuid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto list = loadBindings();
    if (!list.has_value()) { return; }
    list->erase(std::remove_if(list->begin(), list->end(),
                               [&uuid](const MoonlightBinding& b) { return b.hostUuid == uuid; }),
                list->end());
    storeBindings(*list);
}

} // namespace dish::repository
