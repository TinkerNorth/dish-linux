// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// "Is there a Bluetooth radio, and is it switched on?" — two genuinely
// different facts that need different copy on the wizard's waiting step:
//
//   present && !enabled  -> "Bluetooth is off." + Open settings
//   !present             -> "This machine has no Bluetooth adapter."
//
// Queries BlueZ `org.freedesktop.DBus.ObjectManager.GetManagedObjects`
// asynchronously (never blocking the Qt UI thread and never short-circuiting
// when `/sys/class/bluetooth` is hidden inside restricted Flatpak sandboxes),
// with a `/sys/class/bluetooth` presence fallback if BlueZ is absent or denied.

#pragma once

#include "core/reducer/BluetoothRadioState.h"

#include <functional>

class QObject;

namespace dish::source {

using BluetoothRadioState = reducer::BluetoothRadioState;
using BluetoothRadioCallback = std::function<void(BluetoothRadioState)>;

bool bluetoothSysfsPresent();
void probeBluetoothRadioAsync(QObject* context, BluetoothRadioCallback done);

} // namespace dish::source
