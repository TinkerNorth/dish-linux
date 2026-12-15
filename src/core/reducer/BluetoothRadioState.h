// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure adapter-state classifier for BlueZ ObjectManager responses paired with an
// optional /sys/class/bluetooth fallback. Shared between the QtDBus probe and
// pure C++ unit tests.

#pragma once

#include <vector>

namespace dish::reducer {

struct BluetoothRadioState {
    bool present = false;
    bool enabled = false;

    bool operator==(const BluetoothRadioState&) const = default;
};

struct BluezAdapterProps {
    bool powered = false;

    bool operator==(const BluezAdapterProps&) const = default;
};

// Reduces a BlueZ ObjectManager reply plus a sysfs-presence hint into UI state:
//  - When BlueZ answered (`dbusOk == true`) with one or more `org.bluez.Adapter1`
//    objects: `present = true` (even when `/sys/class/bluetooth` is hidden inside
//    restricted Flatpak `--device=input` sandboxes) and `enabled = true` iff any
//    adapter reports `Powered == true`.
//  - When BlueZ answered (`dbusOk == true`) with zero adapters: `present` falls
//    back to `sysfsPresent` and `enabled = false`.
//  - When BlueZ did not answer (`dbusOk == false`, e.g. `bluetoothd` stopped or
//    bus denied): `present = sysfsPresent` and `enabled = false`.
inline BluetoothRadioState classifyBluetoothRadio(bool dbusOk,
                                                  const std::vector<BluezAdapterProps>& adapters,
                                                  bool sysfsPresent) {
    if (dbusOk && !adapters.empty()) {
        bool anyPowered = false;
        for (const auto& a : adapters) {
            if (a.powered) {
                anyPowered = true;
                break;
            }
        }
        return BluetoothRadioState{true, anyPowered};
    }
    return BluetoothRadioState{sysfsPresent, false};
}

} // namespace dish::reducer
