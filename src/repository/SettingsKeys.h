// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SettingsKeys — the QSettings key namespaces the trust/identity repositories
// co-tenant in one connection-store file. See repository/AppSettings.h for where
// that file lives and how the two pre-XDG locations were folded into it.
//
// Namespace isolation is a hard invariant: a cert pin must never read back as a
// shared key, and clear() on one repo must not touch another's keys. These
// prefixes are the only thing keeping them disjoint, which is why they live in
// one place rather than inline in each repo.

#pragma once

namespace dish::repository::keys {

// Per-id cert-pin entries: "satellite_cert_pin:<id>" -> fingerprint hex.
inline constexpr const char* kCertPinPrefix = "satellite_cert_pin:";

// Per-id pairing-key entries: "satellite_shared_key:<id>" -> key hex. Distinct
// from the legacy prefix below, which ConnectionStore migrates on first read.
inline constexpr const char* kSharedKeyPrefix = "satellite_shared_key:";

// The remembered-satellite list, one JSON array under a single key.
inline constexpr const char* kSatelliteListKey = "satellite_list";

// Per-device deadzone profiles: "deadzone:<deviceId>" -> {s,t} JSON.
inline constexpr const char* kDeadzonePrefix = "deadzone:";

// Stable per-install device id (machineId source for X-Device-Id) and its
// machine-bound HMAC anchor. Accessed solely by repository::InstallIdentity
// (enforced by ARCH-12).
inline constexpr const char* kDeviceIdKey = "deviceId";
inline constexpr const char* kInstallAnchorKey = "install_machine_anchor";

// The Moonlight client identity: one self-signed cert + key pair per install,
// plus the uniqueid every GameStream HTTP call carries. Generated once;
// deleting them unpairs this install from every Moonlight host.
inline constexpr const char* kMoonlightCertKey = "moonlight_identity_cert";
inline constexpr const char* kMoonlightKeyKey = "moonlight_identity_key";
inline constexpr const char* kMoonlightUniqueIdKey = "moonlight_identity_uniqueid";

// The remembered-Moonlight-host list, one JSON array under a single key.
// Disjoint from kSatelliteListKey: the two connection families never mix rows.
inline constexpr const char* kMoonlightHostListKey = "moonlight_host_list";

// The standing Moonlight bindings, one JSON array under the key dish-windows
// writes; they live beside the host list and go when the host is forgotten.
inline constexpr const char* kMoonlightBindingListKey = "moonlight_binding_list";

// Remembered per-PC Protocol 6 screen grants, one JSON array keyed by PC id.
inline constexpr const char* kScreenGrantsKey = "screen_grants";

// Retired key names, kept only so old installs can be upgraded in place.
inline constexpr const char* kLegacyWifiListKey = "wifi_list";
inline constexpr const char* kLegacySharedKeyPrefix = "wifi_shared_key/";

} // namespace dish::repository::keys
