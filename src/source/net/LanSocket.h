// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Where every Qt socket to a host in the house is made: a satellite, a Moonlight host, a PC to
// wake, or a local route probe. None of them uses a proxy. Left alone, Qt applies the system or
// environment proxy at a socket's first connection or datagram: traffic for a PC on the LAN would
// be sent to a proxy, and an HTTP proxy cannot carry a UDP datagram at all.
//
// Requests to the internet keep the system's proxy and are not made here: the update check
// (update/HttpGateways.cpp) and the controller database
// (source/controllerdb/ControllerDbGateway.cpp). ARCH-10 in scripts/check-architecture.py holds the
// rest of src/ to this.

#pragma once

#include <QNetworkProxy>
#include <QObject>

namespace dish::source::net {

template <typename Socket> Socket* lanSocket(QObject* parent = nullptr) {
    auto* const socket = new Socket(parent);
    socket->setProxy(QNetworkProxy::NoProxy);
    return socket;
}

} // namespace dish::source::net
