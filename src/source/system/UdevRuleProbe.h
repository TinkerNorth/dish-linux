// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Isolated Linux host filesystem & hostname probes so src/qml/ carries zero
// direct QFile/QHostInfo IO.

#pragma once

#include <QString>

namespace dish::source::system {

// Returns true if 70-dish-hidraw.rules is installed in a standard udev dir.
bool isHidrawUdevRuleInstalled();

// Returns the local machine's default display name ("Linux" if unavailable).
QString localMachineHostName();

} // namespace dish::source::system
