// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/SlotIdentityTracker.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::composer;

TEST_CASE("SlotIdentityTracker tracks Standard <-> Direct twin migrations and USB identities",
          "[composer][slots]") {
    SlotIdentityTracker tracker;

    dish::models::ControllerSlot sdlSlot;
    sdlSlot.id = QStringLiteral("sdl:0");
    sdlSlot.vendorId = 0x054C;
    sdlSlot.productId = 0x0CE6;
    sdlSlot.usbDirect = false;
    sdlSlot.bluetooth = false;
    sdlSlot.bindable = true;

    const auto first = tracker.updateFromSlots({sdlSlot});
    CHECK(first.empty());
    CHECK(tracker.effectiveSlotId(QStringLiteral("sdl:0"), {sdlSlot}) == QStringLiteral("sdl:0"));
    REQUIRE(tracker.knownUsbIdentity(QStringLiteral("sdl:0")).has_value());
    CHECK(*tracker.knownUsbIdentity(QStringLiteral("sdl:0")) == std::make_pair(0x054C, 0x0CE6));

    // Swap to Direct twin for the same physical USB pad.
    dish::models::ControllerSlot directSlot;
    directSlot.id = QStringLiteral("usb:054c:0ce6:0");
    directSlot.vendorId = 0x054C;
    directSlot.productId = 0x0CE6;
    directSlot.usbDirect = true;
    directSlot.bluetooth = false;
    directSlot.bindable = true;

    const auto migs = tracker.updateFromSlots({directSlot});
    REQUIRE(migs.size() == 1U);
    CHECK(migs[0].fromId == QStringLiteral("sdl:0"));
    CHECK(migs[0].toId == QStringLiteral("usb:054c:0ce6:0"));
    CHECK(migs[0].bothUnbound);

    // Resolving the retired SDL id now yields the live Direct twin id.
    CHECK(tracker.effectiveSlotId(QStringLiteral("sdl:0"), {directSlot}) ==
          QStringLiteral("usb:054c:0ce6:0"));
    CHECK(tracker.resolveSlotIdForBind(QStringLiteral("sdl:0"), {directSlot}) ==
          QStringLiteral("usb:054c:0ce6:0"));
}
