// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Determines whether the local route to a peer IP traverses Wi-Fi or Ethernet
// (isolated in dish_io so dish_composer never uses QtNetwork or POSIX sockets).

#pragma once

#include <QString>

#include <functional>

namespace dish::source::network {

using LinkTypeProbeFn = std::function<QString(const QString& peerIp)>;

// Probes the OS routing table + /sys/class/net/<iface>/wireless to return
// "ethernet" or "wifi" for `peerIp` (defaults to "wifi" on error).
QString detectLinkTypeForPeer(const QString& peerIp);

} // namespace dish::source::network
