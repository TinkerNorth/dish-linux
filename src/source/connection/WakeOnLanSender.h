// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Transmits 102-byte Wake-on-LAN magic packets over UDP ports 9 & 7 to both
// global broadcast (255.255.255.255) and every active IPv4 subnet directed
// broadcast address (D-101).

#pragma once

#include "core/net/WakeOnLan.h"

#include <QList>
#include <QString>

class QHostAddress;
class QNetworkAddressEntry;

namespace dish::source::connection {

// Sends a Wake-on-LAN magic packet for `macAddress`. Returns true if the MAC
// was valid and at least one datagram was dispatched cleanly.
bool sendWakeOnLanPacket(const QString& macAddress, const QString& hintTargetIp = QString());

// Its two steps: everybody a sleeping PC may hear, given this PC's own addresses, and the packet
// to each of them on ports 9 and 7.
QList<QHostAddress> wakeOnLanTargetsFor(const QList<QNetworkAddressEntry>& ownAddresses,
                                        const QString& hintTargetIp = QString());
bool sendWakeOnLanToEach(const QList<QHostAddress>& targets, const dish::net::WolPacket& packet);

} // namespace dish::source::connection
