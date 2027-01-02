// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// An HTTP proxy in force for as long as this lives, the way desktop or environment settings can
// name one, that says whether anybody came to it. Qt never uses a proxy for loopback, so a case
// talks to an RFC 5737 address instead, a host that never answers (HermeticNetwork.cpp).

#pragma once

#include <catch2/catch_test_macros.hpp>

#include <QHostAddress>
#include <QNetworkProxy>
#include <QString>
#include <QTcpServer>

namespace dish::test {

class ProxyInForce {
  public:
    ProxyInForce() {
        REQUIRE(server_.listen(QHostAddress::LocalHost, 0));
        QNetworkProxy::setApplicationProxy(QNetworkProxy(
            QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), server_.serverPort()));
    }
    ~ProxyInForce() { QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy); }
    ProxyInForce(const ProxyInForce&) = delete;
    ProxyInForce& operator=(const ProxyInForce&) = delete;
    ProxyInForce(ProxyInForce&&) = delete;
    ProxyInForce& operator=(ProxyInForce&&) = delete;

    bool wasAsked() { return server_.hasPendingConnections() || server_.waitForNewConnection(500); }

  private:
    QTcpServer server_;
};

} // namespace dish::test
