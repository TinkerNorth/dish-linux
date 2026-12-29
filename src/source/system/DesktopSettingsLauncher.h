// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Isolated desktop settings launcher (QProcess) so src/qml/ carries zero
// QProcess calls.

#pragma once

namespace dish::source::system {

// Attempts to launch the active Linux desktop's Bluetooth settings panel.
// Returns true if a settings application was launched.
bool openSystemBluetoothSettings();

} // namespace dish::source::system
