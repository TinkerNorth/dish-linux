// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Transmits 102-byte Wake-on-LAN magic packets over UDP ports 9 & 7 to both
// global broadcast (255.255.255.255) and every active IPv4 subnet directed
// broadcast address (D-101).

#pragma once

#include <QString>

namespace dish::source::connection {

// Sends a Wake-on-LAN magic packet for `macAddress`. Returns true if the MAC
// was valid and at least one datagram was dispatched cleanly.
bool sendWakeOnLanPacket(const QString& macAddress, const QString& hintTargetIp = QString());

} // namespace dish::source::connection
