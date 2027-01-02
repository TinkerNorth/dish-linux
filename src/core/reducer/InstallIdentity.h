// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free decision logic and keyed HMAC anchor computation for
// device-bound Linux install identity (X-1 / LIN-7).
//
// Raw /etc/machine-id values are never persisted, logged, or transmitted.
// Instead, this install stores a domain-separated HMAC-SHA256 tag over its
// deviceId keyed by SHA-256(domain || canonicalMachineId), so copying
// ~/.config/com.tinkernorth.Dish/dish.conf onto another Linux machine is
// detected cleanly across all four canonical cases:
//   1. FirstRun            — fresh install: mint deviceId + store anchor.
//   2. Keep                — same machine: preserve deviceId + all pairings.
//   3. Renew               — copied/cloned install (missing or mismatched anchor
//                            while roaming identity/keys exist): mint fresh
//                            deviceId, clear device-bound secrets, update anchor.
//   4. PreserveUnavailable — transient unreadable machine-id, QSettings error,
//                            or SecretService error: never wipe pairings or
//                            regenerate identity (X-15 safe).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::reducer {

enum class InstallIdentityVerdict : std::uint8_t {
    FirstRun = 0,
    Keep = 1,
    Renew = 2,
    PreserveUnavailable = 3,
};

struct InstallIdentitySnapshot {
    bool settingsReadable = true;
    bool secretStoreHealthy = true;
    std::optional<std::string> machineId;
    std::string storedDeviceId;
    std::string storedAnchor;
    bool hasSatelliteKeys = false;
    bool hasMoonlightIdentity = false;
};

// Trims ASCII whitespace, strips optional UUID hyphens, lowercases ASCII hex,
// and rejects empty, non-hex (e.g. "uninitialized"), short (<16 hex chars), or
// all-zero sentinel machine ids.
[[nodiscard]] std::optional<std::string> normalizeMachineId(std::string_view raw);

// Computes a 64-char lowercase hex HMAC-SHA256 tag binding `deviceId` to
// `canonicalMachineId` under a Dish-Linux-specific domain separator.
// Returns an empty string if either input is empty or libsodium fails to init.
[[nodiscard]] std::string computeInstallAnchor(std::string_view canonicalMachineId,
                                               std::string_view deviceId);

// Constant-time verification of a persisted anchor tag.
[[nodiscard]] bool verifyInstallAnchor(std::string_view canonicalMachineId,
                                       std::string_view deviceId, std::string_view storedAnchor);

// Pure 4-case decision function for install-identity settlement.
[[nodiscard]] InstallIdentityVerdict
resolveInstallIdentityVerdict(const InstallIdentitySnapshot& snapshot);

} // namespace dish::reducer
