// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Twin-Identity Preservation across Standard (SDL) <-> Direct (raw-HID) transitions
// and smart single-ready-PC pre-selection for unbound controllers (D-82).

#include "core/reducer/SlotIdentity.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <unordered_map>
#include <vector>

using namespace dish::reducer;

namespace {

SlotIdentityInput makeInput(std::string id, int vid, int pid, bool direct = false,
                            bool bluetooth = false, bool bindable = true,
                            std::string padIdentity = {}) {
    return SlotIdentityInput{
        std::move(id), vid, pid, direct, bluetooth, bindable, std::move(padIdentity),
    };
}

std::unordered_map<std::string, SlotIdentityInfo>
toKnownMap(const std::vector<SlotIdentityInfo>& list) {
    std::unordered_map<std::string, SlotIdentityInfo> map;
    for (const auto& info : list) { map[info.id] = info; }
    return map;
}

} // namespace

TEST_CASE("buildSlotIdentities preserves unit ordering and isolates BT and receiver slots",
          "[slot-identity][d82]") {
    const std::string direct0 = directSlotId(DirectPadKey{0x054C, 0x0CE6});
    const std::string recv2 = directSlotId(DirectPadKey{0x054C, 0x0CE6, /*slot=*/2});
    const auto infos = buildSlotIdentities({
        makeInput(direct0, 0x054C, 0x0CE6, /*direct=*/true),
        makeInput("sdl:4", 0x054C, 0x0CE6, /*direct=*/false),
        makeInput("sdl:5", 0x054C, 0x0CE6, /*direct=*/false, /*bluetooth=*/true),
        makeInput(recv2, 0x054C, 0x0CE6, /*direct=*/true),
    });

    REQUIRE(infos.size() == 4);
    CHECK(infos[0].unit == 0);
    CHECK(infos[0].receiverSlot == kNoReceiverSlot);
    CHECK(infos[1].unit == 1); // unit 0 already claimed by Direct sibling
    CHECK_FALSE(infos[1].bluetooth);
    CHECK(infos[2].bluetooth);
    CHECK(infos[2].unit == 0);
    CHECK(infos[3].receiverSlot == 2);
}

TEST_CASE("resolveSlotIdentity follows Standard <-> Direct swaps without dropping detail view",
          "[slot-identity][d82]") {
    const std::string direct0 = directSlotId(DirectPadKey{0x054C, 0x0CE6});
    const auto before = buildSlotIdentities({
        makeInput("sdl:3", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "pad-a"),
    });
    auto known = toKnownMap(before);

    // Swap Standard -> Direct hides sdl:3 and replaces it with synthetic Direct slot.
    const auto afterDirect = buildSlotIdentities({
        makeInput(direct0, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, true, ""),
    });
    for (const auto& i : afterDirect) { known[i.id] = i; }

    CHECK(resolveSlotIdentity("sdl:3", known, afterDirect, false, false) == direct0);
    CHECK(resolveSlotIdentity("sdl:3", known, afterDirect, true, true) == direct0);

    // Swap back Direct -> Standard removes direct0 and SDL assigns fresh id sdl:7.
    const auto afterStandard = buildSlotIdentities({
        makeInput("sdl:7", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "pad-a"),
    });

    CHECK(resolveSlotIdentity(direct0, known, afterStandard, false, false) == "sdl:7");
    CHECK(resolveSlotIdentity("sdl:3", known, afterStandard, false, false) == "sdl:7");
}

TEST_CASE("resolveSlotIdentity keeps identical twin models on distinct units and isolates BT",
          "[slot-identity][d82]") {
    const std::string direct0 = directSlotId(DirectPadKey{0x054C, 0x0CE6});
    const auto initial = buildSlotIdentities({
        makeInput("sdl:3", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-0"),
        makeInput("sdl:4", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-1"),
        makeInput("sdl:5", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/true, true, "bt-0"),
    });
    auto known = toKnownMap(initial);

    // Unit 0 claimed Direct while unit 1 stays Standard and BT stays BT.
    const auto mixed = buildSlotIdentities({
        makeInput(direct0, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, true, ""),
        makeInput("sdl:4", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-1"),
        makeInput("sdl:5", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/true, true, "bt-0"),
    });
    for (const auto& i : mixed) { known[i.id] = i; }

    CHECK(resolveSlotIdentity("sdl:3", known, mixed, false, false) == direct0);
    CHECK(resolveSlotIdentity("sdl:4", known, mixed, false, false) == "sdl:4");
    CHECK(resolveSlotIdentity("sdl:4", known, mixed, true, true) == "sdl:4");
    CHECK(resolveSlotIdentity("sdl:5", known, mixed, true, true) == "sdl:5");

    // Unit 1 swaps sdl:4 -> direct1 (#1) without touching unit 0 (direct0).
    const std::string direct1 =
        directSlotId(DirectPadKey{0x054C, 0x0CE6, kNoReceiverSlot, /*unit=*/1});
    const auto bothDirect = buildSlotIdentities({
        makeInput(direct0, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, true, ""),
        makeInput(direct1, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, true, ""),
        makeInput("sdl:5", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/true, true, "bt-0"),
    });
    CHECK(resolveSlotIdentity("sdl:4", known, bothDirect, false, false) == direct1);
    CHECK(resolveSlotIdentity("sdl:4", known, bothDirect, true, true) == direct1);
    CHECK(resolveSlotIdentity(direct0, known, bothDirect, false, false) == direct0);

    // If USB unit 0 unplugs leaving only BT sdl:5 of the same VID:PID, never cross BT <-> USB.
    const auto onlyBt = buildSlotIdentities({
        makeInput("sdl:5", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/true, true, "bt-0"),
    });
    CHECK(resolveSlotIdentity(direct0, known, onlyBt, false, false).empty());
    CHECK(resolveSlotIdentity("sdl:5", known, onlyBt, false, false) == "sdl:5");
}

TEST_CASE("resolveSlotIdentity never hijacks a surviving sibling pad when one twin unplugs",
          "[slot-identity][d82]") {
    const auto initial = buildSlotIdentities({
        makeInput("sdl:3", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-0"),
        makeInput("sdl:4", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-1"),
    });
    auto known = toKnownMap(initial);

    // Scenario A: Pad 1 (sdl:4) unplugs while Pad 0 (sdl:3) stays attached.
    // Pad 1's screen must disconnect ("") rather than hijacking onto Pad 0.
    const auto onlyPad0 = buildSlotIdentities(
        {makeInput("sdl:3", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-0")},
        known);
    CHECK(resolveSlotIdentity("sdl:4", known, onlyPad0, false, false).empty());
    CHECK(resolveSlotIdentity("sdl:4", known, onlyPad0, true, true).empty());
    CHECK(resolveSlotIdentity("sdl:3", known, onlyPad0, false, false) == "sdl:3");

    // Scenario B: Pad 0 (sdl:3) unplugs while Pad 1 (sdl:4) stays attached.
    // Surviving Pad 1 retains unit=1 (no renumbering to unit 0), and unplugged
    // Pad 0 never hijacks onto Pad 1 even if Pad 1 later switches to Direct.
    const auto onlyPad1 = buildSlotIdentities(
        {makeInput("sdl:4", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-1")},
        known);
    REQUIRE(onlyPad1.size() == 1);
    CHECK(onlyPad1[0].unit == 1);
    CHECK(resolveSlotIdentity("sdl:3", known, onlyPad1, false, false).empty());

    const std::string direct1 =
        directSlotId(DirectPadKey{0x054C, 0x0CE6, kNoReceiverSlot, /*unit=*/1});
    const auto pad1Direct = buildSlotIdentities(
        {makeInput(direct1, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, true, "")}, known);
    CHECK(resolveSlotIdentity("sdl:4", known, pad1Direct, false, false) == direct1);
    CHECK(resolveSlotIdentity("sdl:3", known, pad1Direct, false, false).empty());

    // Scenario C: Distinct single pad plugged in after original unplugs does not match.
    const auto replacedPad = buildSlotIdentities(
        {makeInput("sdl:9", 0x054C, 0x0CE6, /*direct=*/false, /*bt=*/false, true, "usb-9")});
    CHECK(resolveSlotIdentity("sdl:3", known, replacedPad, false, false).empty());
}

TEST_CASE("resolveSlotIdentity refuses cross-receiver slots and unbindable placeholder steals",
          "[slot-identity][d82]") {
    const std::string direct0 = directSlotId(DirectPadKey{0x054C, 0x0CE6});
    const std::string recv1 = directSlotId(DirectPadKey{0x054C, 0x0CE6, /*slot=*/1});
    const std::string recv2 = directSlotId(DirectPadKey{0x054C, 0x0CE6, /*slot=*/2});
    const std::string recv3 = directSlotId(DirectPadKey{0x054C, 0x0CE6, /*slot=*/3});
    const auto slots = buildSlotIdentities({
        makeInput(direct0, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, /*bindable=*/false),
        makeInput(recv1, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, /*bindable=*/true),
        makeInput(recv2, 0x054C, 0x0CE6, /*direct=*/true, /*bt=*/false, /*bindable=*/true),
    });
    const auto known = toKnownMap(slots);

    CHECK(resolveSlotIdentity(direct0, known, slots, false, false) == direct0);
    CHECK(resolveSlotIdentity(direct0, known, slots, true, true).empty());
    CHECK(resolveSlotIdentity(recv1, known, slots, false, false) == recv1);
    CHECK(resolveSlotIdentity(recv3, known, slots, false, false).empty());
}

TEST_CASE("pickSmartPreselectedDestination selects when 1 unambiguous ready or paired PC exists",
          "[slot-identity][d82]") {
    CHECK_FALSE(pickSmartPreselectedDestination({}).has_value());

    const auto oneOnline = pickSmartPreselectedDestination({
        DestinationCandidate{"conn-1", false, true, true, 16},
    });
    REQUIRE(oneOnline.has_value());
    CHECK(oneOnline->id == "conn-1");

    const auto oneReadyOneOffline = pickSmartPreselectedDestination({
        DestinationCandidate{"conn-offline", false, true, false, 16},
        DestinationCandidate{"moon-ready", true, true, true, 4},
    });
    REQUIRE(oneReadyOneOffline.has_value());
    CHECK(oneReadyOneOffline->id == "moon-ready");
    CHECK(oneReadyOneOffline->isMoonlight);

    const auto twoReady = pickSmartPreselectedDestination({
        DestinationCandidate{"conn-1", false, true, true, 16},
        DestinationCandidate{"moon-2", true, true, true, 4},
    });
    CHECK_FALSE(twoReady.has_value());

    const auto oneSoleOffline = pickSmartPreselectedDestination({
        DestinationCandidate{"conn-offline", false, true, false, 16},
    });
    REQUIRE(oneSoleOffline.has_value());
    CHECK(oneSoleOffline->id == "conn-offline");

    const auto twoOffline = pickSmartPreselectedDestination({
        DestinationCandidate{"conn-1", false, true, false, 16},
        DestinationCandidate{"conn-2", false, true, false, 16},
    });
    CHECK_FALSE(twoOffline.has_value());

    const auto fullOrUnpaired = pickSmartPreselectedDestination({
        DestinationCandidate{"conn-full", false, true, true, 0},
        DestinationCandidate{"moon-unpaired", true, false, true, 4},
    });
    CHECK_FALSE(fullOrUnpaired.has_value());
}
