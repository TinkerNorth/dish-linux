// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/BluetoothRadioState.h"

#include <catch2/catch_test_macros.hpp>

using dish::reducer::BluetoothRadioState;
using dish::reducer::BluezAdapterProps;
using dish::reducer::classifyBluetoothRadio;

TEST_CASE("bluetooth probe: BlueZ powered adapter wins even when sysfs is hidden (Flatpak)",
          "[bluetooth][probe]") {
    const auto state = classifyBluetoothRadio(/*dbusOk=*/true, {BluezAdapterProps{true}},
                                              /*sysfsPresent=*/false);
    CHECK((state == BluetoothRadioState{true, true}));
}

TEST_CASE("bluetooth probe: BlueZ unpowered adapter reports present but disabled in Flatpak",
          "[bluetooth][probe]") {
    const auto state = classifyBluetoothRadio(/*dbusOk=*/true, {BluezAdapterProps{false}},
                                              /*sysfsPresent=*/false);
    CHECK((state == BluetoothRadioState{true, false}));
}

TEST_CASE("bluetooth probe: multiple BlueZ adapters count as enabled if any is powered",
          "[bluetooth][probe]") {
    const auto state =
        classifyBluetoothRadio(/*dbusOk=*/true,
                               {BluezAdapterProps{false}, BluezAdapterProps{true}},
                               /*sysfsPresent=*/false);
    CHECK((state == BluetoothRadioState{true, true}));
}

TEST_CASE("bluetooth probe: empty BlueZ adapter list falls back to sysfs hint",
          "[bluetooth][probe]") {
    CHECK((classifyBluetoothRadio(/*dbusOk=*/true, {}, /*sysfsPresent=*/false) ==
           BluetoothRadioState{false, false}));
    CHECK((classifyBluetoothRadio(/*dbusOk=*/true, {}, /*sysfsPresent=*/true) ==
           BluetoothRadioState{true, false}));
}

TEST_CASE("bluetooth probe: D-Bus failure falls back to sysfs presence with enabled=false",
          "[bluetooth][probe]") {
    CHECK((classifyBluetoothRadio(/*dbusOk=*/false, {}, /*sysfsPresent=*/true) ==
           BluetoothRadioState{true, false}));
    CHECK((classifyBluetoothRadio(/*dbusOk=*/false, {}, /*sysfsPresent=*/false) ==
           BluetoothRadioState{false, false}));
}
