// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What exchangeHttp promises about when its outcome arrives and what the code receiving it may do,
// against a real TLS listener on loopback. Every client leans on all three: an outcome delivered
// from inside the call re-enters a caller that has not finished starting it, one delivered after
// its owner has gone runs against an object that no longer exists, and an exchange that touches
// itself after delivering cannot let the receiver tear its owner down.
//
// The last case survives a plain build by luck if the exchange does touch itself afterwards; under
// AddressSanitizer, which CI runs, it is a reported use-after-free.

#include "source/http/HttpExchange.h"

#include "FakePairingListener.h"
#include "ProxyInForce.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QObject>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

using dish::http::exchangeHttp;
using dish::http::HttpDone;
using dish::http::HttpRequest;
using dish::http::HttpResult;
using dish::test::FakePairingListener;
using dish::test::settle;
using dish::test::spinFor;

namespace {

// Far longer than any case here waits, so no outcome below is the deadline's.
constexpr int kDeadlineMs = 10000;

// A GET from loopback `port`, over TLS or plain TCP.
HttpRequest getFrom(int port, bool tls) {
    HttpRequest request;
    request.url = QUrl(QStringLiteral("%1://127.0.0.1:%2/v1/capabilities")
                           .arg(tls ? QStringLiteral("https") : QStringLiteral("http"))
                           .arg(port));
    request.method = QByteArrayLiteral("GET");
    if (tls) {
        QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
        ssl.setPeerVerifyMode(QSslSocket::VerifyNone);
        request.tls = ssl;
    }
    request.timeoutMs = kDeadlineMs;
    return request;
}

// Every outcome delivered, and the status of the last.
struct Delivered {
    int count = 0;
    int status = -1;
};

HttpDone countingInto(Delivered& delivered) {
    return [&delivered](const HttpResult& result) {
        ++delivered.count;
        delivered.status = result.response.status;
    };
}

} // namespace

TEST_CASE("exchange: the outcome never arrives inside the call that asked for it",
          "[http][exchange]") {
    // Port 0 is refused on the spot, so this failure is known before exchangeHttp returns: the
    // one outcome that could be handed over from inside it.
    QObject owner;
    Delivered delivered;

    exchangeHttp(&owner, getFrom(0, /*tls=*/false), {}, countingInto(delivered));
    CHECK(delivered.count == 0);

    REQUIRE(spinFor([&delivered] { return delivered.count > 0; }));
    settle();
    CHECK(delivered.count == 1);
    CHECK(delivered.status == 0);
}

TEST_CASE("exchange: an owner destroyed first takes the outcome with it", "[http][exchange]") {
    FakePairingListener listener;
    REQUIRE(listener.listening());
    listener.hold();
    auto owner = std::make_unique<QObject>();
    Delivered delivered;

    exchangeHttp(owner.get(), getFrom(listener.port(), /*tls=*/true), {}, countingInto(delivered));
    REQUIRE(spinFor([&listener] { return !listener.requests().empty(); }));
    owner.reset();
    listener.release();
    settle(500);

    CHECK(delivered.count == 0);
}

TEST_CASE("exchange: the outcome may destroy the owner it is delivered to", "[http][exchange]") {
    // A client whose last wait this answer ends tears itself down right here, with the exchange
    // still on the stack.
    FakePairingListener listener;
    REQUIRE(listener.listening());
    auto owner = std::make_unique<QObject>();
    Delivered delivered;

    exchangeHttp(owner.get(), getFrom(listener.port(), /*tls=*/true), {},
                 [&delivered, &owner](const HttpResult& result) {
                     ++delivered.count;
                     delivered.status = result.response.status;
                     owner.reset();
                 });
    REQUIRE(spinFor([&delivered] { return delivered.count > 0; }));
    settle();

    CHECK(delivered.count == 1);
    CHECK(delivered.status == 200);
    CHECK(owner == nullptr);
}

TEST_CASE("exchange: a host in the house is dialled without a proxy", "[http][exchange][proxy]") {
    const bool tls = GENERATE(false, true);
    dish::test::ProxyInForce proxy;
    QObject owner;
    Delivered delivered;
    HttpRequest request = getFrom(50000, tls);
    request.url.setHost(QStringLiteral("192.0.2.1"));
    exchangeHttp(&owner, std::move(request), {}, countingInto(delivered));

    const auto* const socket = owner.findChild<QSslSocket*>();
    REQUIRE(socket != nullptr);
    CHECK(socket->proxy().type() == QNetworkProxy::NoProxy);
    CHECK_FALSE(proxy.wasAsked());
}

TEST_CASE("exchange: one deadline covers the dial, the handshake and every read",
          "[http][exchange][budget]") {
    QTcpServer silent;
    REQUIRE(silent.listen(QHostAddress::LocalHost, 0));
    QTcpServer dribbling;
    REQUIRE(dribbling.listen(QHostAddress::LocalHost, 0));
    QTimer everyMs;
    QObject::connect(&dribbling, &QTcpServer::newConnection, &dribbling, [&dribbling, &everyMs] {
        QTcpSocket* const client = dribbling.nextPendingConnection();
        client->write("HTTP/1.1 200 OK\r\nX-Padding: ");
        QObject::connect(&everyMs, &QTimer::timeout, client, [client] { client->write("x"); });
        everyMs.start(1);
    });

    HttpRequest unansweredDial = getFrom(50000, /*tls=*/false);
    unansweredDial.url.setHost(QStringLiteral("192.0.2.1"));
    const std::vector<std::pair<const char*, HttpRequest>> requests{
        {"the dial", unansweredDial},
        {"the TLS handshake", getFrom(silent.serverPort(), /*tls=*/true)},
        {"the answer", getFrom(silent.serverPort(), /*tls=*/false)},
        {"an answer a byte at a time", getFrom(dribbling.serverPort(), /*tls=*/false)},
    };
    for (const auto& [stuckIn, request] : requests) {
        CAPTURE(stuckIn);
        HttpRequest limited = request;
        limited.timeoutMs = 100;
        QObject owner;
        std::optional<HttpResult> outcome;
        exchangeHttp(&owner, std::move(limited), {},
                     [&outcome](const HttpResult& result) { outcome = result; });
        REQUIRE(spinFor([&outcome] { return outcome.has_value(); }, 5000));
        // RFC 5737 dial returns EHOSTUNREACH immediately under HermeticNetwork, whereas the
        // loopback stalls must all terminate via TimedOut within the single 100 ms deadline.
        if (std::string_view(stuckIn) == "the dial") {
            CHECK((outcome->failure == dish::reducer::TransportFailure::TimedOut ||
                   outcome->failure == dish::reducer::TransportFailure::Unreachable));
        } else {
            CHECK(outcome->failure == dish::reducer::TransportFailure::TimedOut);
        }
    }
}
