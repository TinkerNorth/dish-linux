// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/InstallIdentity.h"

#include "core/util/Hex.h"

#include <sodium/core.h>
#include <sodium/crypto_auth_hmacsha256.h>
#include <sodium/crypto_hash_sha256.h>
#include <sodium/utils.h>

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>

namespace dish::reducer {

namespace {

constexpr std::string_view kAnchorDomain = "com.tinkernorth.dish.linux.install-anchor.v1:";
constexpr std::size_t kMinMachineIdHexChars = 16U;
constexpr std::size_t kMaxMachineIdHexChars = 128U;
constexpr std::size_t kAnchorHexChars = crypto_auth_hmacsha256_BYTES * 2U;

bool isAsciiSpace(unsigned char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

} // namespace

std::optional<std::string> normalizeMachineId(std::string_view raw) {
    std::size_t start = 0U;
    std::size_t end = raw.size();
    while (start < end && isAsciiSpace(static_cast<unsigned char>(raw[start]))) { ++start; }
    while (end > start && isAsciiSpace(static_cast<unsigned char>(raw[end - 1U]))) { --end; }
    if (start >= end) { return std::nullopt; }

    std::string canonical;
    canonical.reserve(end - start);
    bool anyNonZero = false;
    for (std::size_t i = start; i < end; ++i) {
        const auto ch = static_cast<unsigned char>(raw[i]);
        if (ch == '-') { continue; }
        if (ch >= '0' && ch <= '9') {
            if (ch != '0') { anyNonZero = true; }
            canonical.push_back(static_cast<char>(ch));
        } else if (ch >= 'a' && ch <= 'f') {
            anyNonZero = true;
            canonical.push_back(static_cast<char>(ch));
        } else if (ch >= 'A' && ch <= 'F') {
            anyNonZero = true;
            canonical.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            return std::nullopt;
        }
        if (canonical.size() > kMaxMachineIdHexChars) { return std::nullopt; }
    }

    if (canonical.size() < kMinMachineIdHexChars || !anyNonZero) { return std::nullopt; }
    return canonical;
}

bool isValidAnchorHex(std::string_view anchor) noexcept {
    if (anchor.size() != kAnchorHexChars) { return false; }
    for (const char ch : anchor) {
        const bool isDigit = ch >= '0' && ch <= '9';
        const bool isLower = ch >= 'a' && ch <= 'f';
        const bool isUpper = ch >= 'A' && ch <= 'F';
        if (!isDigit && !isLower && !isUpper) { return false; }
    }
    return true;
}

std::string computeInstallAnchor(std::string_view canonicalMachineId, std::string_view deviceId) {
    if (canonicalMachineId.empty() || deviceId.empty()) { return {}; }
    if (sodium_init() < 0) { return {}; }

    static_assert(crypto_hash_sha256_BYTES == crypto_auth_hmacsha256_KEYBYTES);
    std::array<unsigned char, crypto_auth_hmacsha256_KEYBYTES> key{};
    crypto_hash_sha256_state hashState{};
    crypto_hash_sha256_init(&hashState);
    crypto_hash_sha256_update(&hashState,
                              reinterpret_cast<const unsigned char*>(kAnchorDomain.data()),
                              kAnchorDomain.size());
    crypto_hash_sha256_update(&hashState,
                              reinterpret_cast<const unsigned char*>(canonicalMachineId.data()),
                              canonicalMachineId.size());
    crypto_hash_sha256_final(&hashState, key.data());

    std::array<unsigned char, crypto_auth_hmacsha256_BYTES> mac{};
    crypto_auth_hmacsha256(mac.data(), reinterpret_cast<const unsigned char*>(deviceId.data()),
                           deviceId.size(), key.data());
    sodium_memzero(key.data(), key.size());
    sodium_memzero(&hashState, sizeof(hashState));

    return util::toHex(mac.data(), mac.size());
}

bool verifyInstallAnchor(std::string_view canonicalMachineId, std::string_view deviceId,
                         std::string_view storedAnchor) {
    if (storedAnchor.empty()) { return false; }
    const std::string expected = computeInstallAnchor(canonicalMachineId, deviceId);
    if (expected.empty() || storedAnchor.size() != expected.size()) { return false; }
    return sodium_memcmp(expected.data(), storedAnchor.data(), expected.size()) == 0;
}

InstallIdentityVerdict resolveInstallIdentityVerdict(const InstallIdentitySnapshot& snapshot) {
    // Case 4 (X-15 safe): transient unreadable settings, SecretService error,
    // or unreadable/uninitialized machine-id must NEVER wipe pairings or
    // regenerate the install identity.
    if (!snapshot.settingsReadable || !snapshot.secretStoreHealthy ||
        !snapshot.machineId.has_value()) {
        return InstallIdentityVerdict::PreserveUnavailable;
    }
    const auto canonical = normalizeMachineId(*snapshot.machineId);
    if (!canonical.has_value()) { return InstallIdentityVerdict::PreserveUnavailable; }

    // Anchor absent: clean first run (FirstRun) when no existing install state is
    // present; otherwise adopt in place (Adopt) so existing Linux installs
    // upgrading from pre-anchor versions — or users who paired during a transient
    // PreserveUnavailable boot — never lose their pairings.
    if (snapshot.storedAnchor.empty()) {
        const bool hasExistingState = !snapshot.storedDeviceId.empty() ||
                                      snapshot.hasSatelliteKeys || snapshot.hasMoonlightIdentity;
        return hasExistingState ? InstallIdentityVerdict::Adopt : InstallIdentityVerdict::FirstRun;
    }

    // Corrupt / truncated anchor tag (X-15 safe): never wipe pairings on malformed
    // INI data; defer cleanly instead.
    if (!isValidAnchorHex(snapshot.storedAnchor)) {
        return InstallIdentityVerdict::PreserveUnavailable;
    }

    // Valid 64-hex anchor present: same machine when deviceId is non-empty and
    // anchor matches in constant time (Keep); otherwise copied/cloned to another
    // machine (Renew).
    if (!snapshot.storedDeviceId.empty() &&
        verifyInstallAnchor(*canonical, snapshot.storedDeviceId, snapshot.storedAnchor)) {
        return InstallIdentityVerdict::Keep;
    }
    return InstallIdentityVerdict::Renew;
}

} // namespace dish::reducer
