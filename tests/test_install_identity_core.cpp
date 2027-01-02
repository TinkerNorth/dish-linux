// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure zero-Qt tests for core/reducer/InstallIdentity (X-1 / LIN-7):
// machine-id normalization, anchor hex validation, keyed HMAC anchor derivation
// & constant-time verification, and the complete 5-verdict decision table
// (FirstRun, Keep, Adopt, Renew, PreserveUnavailable).

#include "core/reducer/InstallIdentity.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using dish::reducer::computeInstallAnchor;
using dish::reducer::InstallIdentitySnapshot;
using dish::reducer::InstallIdentityVerdict;
using dish::reducer::isValidAnchorHex;
using dish::reducer::normalizeMachineId;
using dish::reducer::resolveInstallIdentityVerdict;
using dish::reducer::verifyInstallAnchor;

namespace {

constexpr const char* kMachineA = "11112222333344445555666677778888";
constexpr const char* kMachineB = "aaaaaabbbbbbccccccddddddeeeeeeff";
constexpr const char* kDeviceId = "0123456789abcdef0123456789abcdef";

} // namespace

TEST_CASE("normalizeMachineId canonicalizes valid hex and rejects sentinels and oversized input",
          "[core][install-identity]") {
    CHECK(normalizeMachineId("  11112222-3333-4444-5555-666677778888\n") ==
          std::optional<std::string>(kMachineA));
    CHECK(normalizeMachineId("AABBCCDD11223344556677889900EEFF\r\n") ==
          std::optional<std::string>("aabbccdd11223344556677889900eeff"));
    CHECK(normalizeMachineId(std::string(128U, 'a')).has_value());

    CHECK_FALSE(normalizeMachineId("").has_value());
    CHECK_FALSE(normalizeMachineId("   \n\t ").has_value());
    CHECK_FALSE(normalizeMachineId("uninitialized\n").has_value());
    CHECK_FALSE(normalizeMachineId("00000000000000000000000000000000").has_value());
    CHECK_FALSE(normalizeMachineId("00000000-0000-0000-0000-000000000000").has_value());
    CHECK_FALSE(normalizeMachineId("1234abcd").has_value()); // too short (<16 hex chars)
    CHECK_FALSE(normalizeMachineId(std::string(129U, 'a')).has_value()); // too long (>128 hex)
    CHECK_FALSE(normalizeMachineId("1111222233334444gggg666677778888").has_value());
}

TEST_CASE("isValidAnchorHex validates exact 64-character ASCII hex tags",
          "[core][install-identity]") {
    CHECK(isValidAnchorHex(std::string(64U, 'a')));
    CHECK(isValidAnchorHex(std::string(64U, 'F')));
    CHECK_FALSE(isValidAnchorHex(""));
    CHECK_FALSE(isValidAnchorHex(std::string(63U, 'a')));
    CHECK_FALSE(isValidAnchorHex(std::string(65U, 'a')));
    CHECK_FALSE(isValidAnchorHex(std::string(63U, 'a') + "g"));
}

TEST_CASE("computeInstallAnchor binds deviceId to machineId without leaking raw machineId",
          "[core][install-identity]") {
    const std::string anchorA = computeInstallAnchor(kMachineA, kDeviceId);
    const std::string anchorA2 = computeInstallAnchor(kMachineA, kDeviceId);
    const std::string anchorB = computeInstallAnchor(kMachineB, kDeviceId);
    const std::string anchorOtherDev =
        computeInstallAnchor(kMachineA, "fedcba9876543210fedcba9876543210");

    REQUIRE(anchorA.size() == 64U);
    CHECK(isValidAnchorHex(anchorA));
    CHECK(anchorA == anchorA2);
    CHECK(anchorA != anchorB);
    CHECK(anchorA != anchorOtherDev);
    CHECK(anchorA.find(kMachineA) == std::string::npos);

    CHECK(verifyInstallAnchor(kMachineA, kDeviceId, anchorA));
    CHECK_FALSE(verifyInstallAnchor(kMachineB, kDeviceId, anchorA));
    CHECK_FALSE(verifyInstallAnchor(kMachineA, "fedcba9876543210fedcba9876543210", anchorA));
    CHECK_FALSE(verifyInstallAnchor(kMachineA, kDeviceId, ""));
    CHECK_FALSE(verifyInstallAnchor(kMachineA, kDeviceId, "deadbeef"));
}

TEST_CASE("resolveInstallIdentityVerdict covers FirstRun, Keep, Adopt, Renew, and "
          "PreserveUnavailable",
          "[core][install-identity]") {
    const std::string validAnchorA = computeInstallAnchor(kMachineA, kDeviceId);

    SECTION("FirstRun when anchor, deviceId, and keys are all absent") {
        InstallIdentitySnapshot snap;
        snap.machineId = kMachineA;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::FirstRun);
    }

    SECTION("Keep when valid anchor matches this machineId and deviceId") {
        InstallIdentitySnapshot snap;
        snap.machineId = "  11112222-3333-4444-5555-666677778888\n";
        snap.storedDeviceId = kDeviceId;
        snap.storedAnchor = validAnchorA;
        snap.hasSatelliteKeys = true;
        snap.hasMoonlightIdentity = true;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Keep);
    }

    SECTION("Adopt when anchor is absent while pre-anchor deviceId or pairings exist") {
        for (int variant = 0; variant < 3; ++variant) {
            InstallIdentitySnapshot snap;
            snap.machineId = kMachineA;
            if (variant == 0) { snap.storedDeviceId = kDeviceId; }
            if (variant == 1) { snap.hasSatelliteKeys = true; }
            if (variant == 2) { snap.hasMoonlightIdentity = true; }
            CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Adopt);
        }
    }

    SECTION("Renew when valid 64-hex anchor mismatches (copied onto another machine)") {
        InstallIdentitySnapshot snap;
        snap.machineId = kMachineB;
        snap.storedDeviceId = kDeviceId;
        snap.storedAnchor = validAnchorA;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }

    SECTION("Renew when valid 64-hex anchor is present without storedDeviceId") {
        InstallIdentitySnapshot snap;
        snap.machineId = kMachineA;
        snap.storedAnchor = validAnchorA;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }

    SECTION("PreserveUnavailable on transient unreadable machine-id, settings, keyring, or "
            "corrupt non-64-hex anchor (X-15)") {
        InstallIdentitySnapshot noMachine;
        noMachine.machineId = std::nullopt;
        noMachine.storedDeviceId = kDeviceId;
        noMachine.storedAnchor = validAnchorA;
        CHECK(resolveInstallIdentityVerdict(noMachine) ==
              InstallIdentityVerdict::PreserveUnavailable);

        InstallIdentitySnapshot uninitMachine = noMachine;
        uninitMachine.machineId = "uninitialized\n";
        CHECK(resolveInstallIdentityVerdict(uninitMachine) ==
              InstallIdentityVerdict::PreserveUnavailable);

        InstallIdentitySnapshot oversizedMachine = noMachine;
        oversizedMachine.machineId = std::string(130U, 'b');
        CHECK(resolveInstallIdentityVerdict(oversizedMachine) ==
              InstallIdentityVerdict::PreserveUnavailable);

        InstallIdentitySnapshot corruptAnchor;
        corruptAnchor.machineId = kMachineB;
        corruptAnchor.storedDeviceId = kDeviceId;
        corruptAnchor.storedAnchor = "truncated-corrupt-anchor";
        CHECK(resolveInstallIdentityVerdict(corruptAnchor) ==
              InstallIdentityVerdict::PreserveUnavailable);

        InstallIdentitySnapshot badSettings;
        badSettings.settingsReadable = false;
        badSettings.machineId = kMachineB;
        badSettings.storedDeviceId = kDeviceId;
        badSettings.storedAnchor = validAnchorA;
        CHECK(resolveInstallIdentityVerdict(badSettings) ==
              InstallIdentityVerdict::PreserveUnavailable);

        InstallIdentitySnapshot badKeyring;
        badKeyring.secretStoreHealthy = false;
        badKeyring.machineId = kMachineB;
        badKeyring.storedDeviceId = kDeviceId;
        badKeyring.storedAnchor = validAnchorA;
        CHECK(resolveInstallIdentityVerdict(badKeyring) ==
              InstallIdentityVerdict::PreserveUnavailable);
    }
}
