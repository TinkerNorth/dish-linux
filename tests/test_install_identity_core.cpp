// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure zero-Qt tests for core/reducer/InstallIdentity (X-1 / LIN-7):
// machine-id normalization, keyed HMAC anchor derivation & constant-time
// verification, and the full 4-case decision table.

#include "core/reducer/InstallIdentity.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using dish::reducer::computeInstallAnchor;
using dish::reducer::InstallIdentitySnapshot;
using dish::reducer::InstallIdentityVerdict;
using dish::reducer::normalizeMachineId;
using dish::reducer::resolveInstallIdentityVerdict;
using dish::reducer::verifyInstallAnchor;

namespace {

constexpr const char* kMachineA = "11112222333344445555666677778888";
constexpr const char* kMachineB = "aaaaaabbbbbbccccccddddddeeeeeeff";
constexpr const char* kDeviceId = "0123456789abcdef0123456789abcdef";

} // namespace

TEST_CASE("normalizeMachineId canonicalizes valid hex and rejects sentinels",
          "[core][install-identity]") {
    CHECK(normalizeMachineId("  11112222-3333-4444-5555-666677778888\n") ==
          std::optional<std::string>(kMachineA));
    CHECK(normalizeMachineId("AABBCCDD11223344556677889900EEFF\r\n") ==
          std::optional<std::string>("aabbccdd11223344556677889900eeff"));

    CHECK_FALSE(normalizeMachineId("").has_value());
    CHECK_FALSE(normalizeMachineId("   \n\t ").has_value());
    CHECK_FALSE(normalizeMachineId("uninitialized\n").has_value());
    CHECK_FALSE(normalizeMachineId("00000000000000000000000000000000").has_value());
    CHECK_FALSE(normalizeMachineId("00000000-0000-0000-0000-000000000000").has_value());
    CHECK_FALSE(normalizeMachineId("1234abcd").has_value()); // too short (<16 hex chars)
    CHECK_FALSE(normalizeMachineId("1111222233334444gggg666677778888").has_value());
}

TEST_CASE("computeInstallAnchor binds deviceId to machineId without leaking raw machineId",
          "[core][install-identity]") {
    const std::string anchorA = computeInstallAnchor(kMachineA, kDeviceId);
    const std::string anchorA2 = computeInstallAnchor(kMachineA, kDeviceId);
    const std::string anchorB = computeInstallAnchor(kMachineB, kDeviceId);
    const std::string anchorOtherDev =
        computeInstallAnchor(kMachineA, "fedcba9876543210fedcba9876543210");

    REQUIRE(anchorA.size() == 64U);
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

TEST_CASE("resolveInstallIdentityVerdict covers all 4 canonical cases",
          "[core][install-identity]") {
    const std::string validAnchorA = computeInstallAnchor(kMachineA, kDeviceId);

    SECTION("Case 1: FirstRun when anchor, deviceId, and keys are all absent") {
        InstallIdentitySnapshot snap;
        snap.machineId = kMachineA;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::FirstRun);
    }

    SECTION("Case 2: Keep when anchor matches this machineId and deviceId") {
        InstallIdentitySnapshot snap;
        snap.machineId = "  11112222-3333-4444-5555-666677778888\n";
        snap.storedDeviceId = kDeviceId;
        snap.storedAnchor = validAnchorA;
        snap.hasSatelliteKeys = true;
        snap.hasMoonlightIdentity = true;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Keep);
    }

    SECTION("Case 3a: Renew when anchor mismatches (copied onto another machine)") {
        InstallIdentitySnapshot snap;
        snap.machineId = kMachineB;
        snap.storedDeviceId = kDeviceId;
        snap.storedAnchor = validAnchorA;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }

    SECTION("Case 3b: Renew when anchor is missing while roaming deviceId or keys exist") {
        for (int variant = 0; variant < 3; ++variant) {
            InstallIdentitySnapshot snap;
            snap.machineId = kMachineA;
            if (variant == 0) { snap.storedDeviceId = kDeviceId; }
            if (variant == 1) { snap.hasSatelliteKeys = true; }
            if (variant == 2) { snap.hasMoonlightIdentity = true; }
            CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
        }
    }

    SECTION("Case 3c: Renew when anchor is present without storedDeviceId") {
        InstallIdentitySnapshot snap;
        snap.machineId = kMachineA;
        snap.storedAnchor = validAnchorA;
        CHECK(resolveInstallIdentityVerdict(snap) == InstallIdentityVerdict::Renew);
    }

    SECTION(
        "Case 4: PreserveUnavailable on transient unreadable machine-id, settings, or keyring") {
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
