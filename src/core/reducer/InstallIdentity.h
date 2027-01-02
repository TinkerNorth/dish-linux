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
// detected cleanly:
//   1. FirstRun            — fresh install: mint deviceId + store anchor.
//   2. Keep                — same machine: preserve deviceId + all pairings.
//   3. Adopt               — pre-anchor Linux install upgrading in place (or
//                            pairings created during an earlier unavailable
//                            anchor boot): keep deviceId + all pairings and
//                            record the machine-bound anchor once.
//   4. Renew               — copied/cloned install (valid 64-hex anchor
//                            present that does not verify against this
//                            machine-id, or anchor present without deviceId):
//                            mint fresh deviceId, clear device-bound secrets,
//                            update anchor.
//   5. PreserveUnavailable — transient unreadable machine-id, QSettings error,
//                            SecretService error, or corrupt non-64-hex anchor:
//                            never wipe pairings or regenerate identity (X-15).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::reducer {

enum class InstallIdentityVerdict : std::uint8_t {
    FirstRun = 0,
    Keep = 1,
    Adopt = 2,
    Renew = 3,
    PreserveUnavailable = 4,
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
// and rejects empty, non-hex (e.g. "uninitialized"), short (<16 hex chars),
// oversized (>128 hex chars), or all-zero sentinel machine ids.
[[nodiscard]] std::optional<std::string> normalizeMachineId(std::string_view raw);

// True iff `anchor` is syntactically a 64-character ASCII hexadecimal HMAC-SHA256 tag.
[[nodiscard]] bool isValidAnchorHex(std::string_view anchor) noexcept;

// Computes a 64-char lowercase hex HMAC-SHA256 tag binding `deviceId` to
// `canonicalMachineId` under a Dish-Linux-specific domain separator.
// Returns an empty string if either input is empty or libsodium fails to init.
[[nodiscard]] std::string computeInstallAnchor(std::string_view canonicalMachineId,
                                               std::string_view deviceId);

// Constant-time verification of a persisted anchor tag.
[[nodiscard]] bool verifyInstallAnchor(std::string_view canonicalMachineId,
                                       std::string_view deviceId, std::string_view storedAnchor);

// Pure decision function for install-identity settlement.
[[nodiscard]] InstallIdentityVerdict
resolveInstallIdentityVerdict(const InstallIdentitySnapshot& snapshot);

} // namespace dish::reducer
