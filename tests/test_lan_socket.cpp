// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A socket to a host in the house goes straight there, whatever proxy is in
// force. Each case first shows what a socket of Qt's does by itself.

#include "source/net/LanSocket.h"
#include "source/net/PeerLinkProbe.h"

#include "ProxyInForce.h"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QHostAddress>
#include <QObject>
#include <QSslSocket>
#include <QString>
#include <QTcpSocket>
#include <QUdpSocket>

#include <memory>

using dish::source::net::lanSocket;
using dish::test::ProxyInForce;

namespace {

const QHostAddress kHost(QStringLiteral("192.0.2.1"));
constexpr quint16 kPort = 50000;

} // namespace

TEMPLATE_TEST_CASE("lan socket: each kind is made without a proxy, as its owner's child",
                   "[net][proxy]", QTcpSocket, QSslSocket, QUdpSocket) {
    QObject owner;
    const auto* const socket = lanSocket<TestType>(&owner);
    CHECK(socket->proxy().type() == QNetworkProxy::NoProxy);
    CHECK(socket->parent() == &owner);
}

TEST_CASE("lan socket: a connection does not go to the proxy in force", "[net][proxy]") {
    ProxyInForce proxy;

    QTcpSocket plain;
    plain.connectToHost(kHost, kPort);
    CHECK(proxy.wasAsked());

    ProxyInForce another;
    const std::unique_ptr<QTcpSocket> socket(lanSocket<QTcpSocket>());
    socket->connectToHost(kHost, kPort);
    CHECK_FALSE(another.wasAsked());
}

TEST_CASE("lan socket: a datagram leaves with a proxy in force", "[net][proxy]") {
    const ProxyInForce proxy;
    CHECK(QUdpSocket().writeDatagram("x", kHost, kPort) == -1);

    const std::unique_ptr<QUdpSocket> socket(lanSocket<QUdpSocket>());
    CHECK(socket->writeDatagram("x", kHost, kPort) == 1);
}

TEST_CASE("peer link probe: route check does not ask the proxy in force", "[net][proxy]") {
    ProxyInForce proxy;
    const QString link = dish::source::network::detectLinkTypeForPeer(QStringLiteral("192.0.2.1"));
    CHECK((link == QLatin1String("wifi") || link == QLatin1String("ethernet")));
    CHECK_FALSE(proxy.wasAsked());
}
