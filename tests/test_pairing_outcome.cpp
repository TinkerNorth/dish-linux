// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol-1 PIN paths always answer HTTP 200, so classify() keys off ok/pending
// rather than the status. The one exception is 409, which marks protocol skew.

#include "Models/Models.h"
#include "Network/PairingOutcome.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QJsonObject>
#include <QString>

using dish::models::PairResponse;
using dish::net::PairingOutcome;

namespace {

template <typename Arm> bool holds(const PairingOutcome::Arm& o) {
    return std::holds_alternative<Arm>(o);
}

PairResponse reply200(bool ok, bool pending, const QString& key) {
    PairResponse r;
    r.httpStatus = 200;
    r.reachable = true;
    r.ok = ok;
    r.pending = pending;
    if (!key.isEmpty()) { r.sharedKey = key; }
    return r;
}

} // namespace

TEST_CASE("classify: Path-A ok + sharedKey -> Success", "[pairing]") {
    const auto o = PairingOutcome::classify(reply200(true, false, "abcd"));
    REQUIRE(holds<PairingOutcome::Success>(o));
    REQUIRE(std::get<PairingOutcome::Success>(o).sharedKeyHex == "abcd");
}

TEST_CASE("classify: Path-B pending -> Pending", "[pairing]") {
    REQUIRE(holds<PairingOutcome::Pending>(PairingOutcome::classify(reply200(false, true, ""))));
}

TEST_CASE("classify: reachable, no key, not pending -> AuthRequired", "[pairing]") {
    PairResponse r = reply200(false, false, "");
    r.error = QStringLiteral("invalid or expired PIN");
    REQUIRE(holds<PairingOutcome::AuthRequired>(PairingOutcome::classify(r)));
}

TEST_CASE("classify: ok=true but empty sharedKey is AuthRequired, not Success", "[pairing]") {
    // Defensive: caching an empty key would silently break every reconnect.
    REQUIRE(
        holds<PairingOutcome::AuthRequired>(PairingOutcome::classify(reply200(true, false, ""))));
}

TEST_CASE("classify: 409 -> VersionMismatch, carrying the satellite's range", "[pairing]") {
    PairResponse r;
    r.httpStatus = 409;
    r.reachable = true;
    r.supportedProtocol = 3;
    r.supportedProtocolMin = 1;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::VersionMismatch>(o));
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supported == 3);
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supportedMin == 1);
}

TEST_CASE("classify: a 409 whose body names no range carries zeros", "[pairing]") {
    PairResponse r;
    r.httpStatus = 409;
    r.reachable = true;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::VersionMismatch>(o));
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supported == 0);
    REQUIRE(std::get<PairingOutcome::VersionMismatch>(o).supportedMin == 0);
}

TEST_CASE("classify: unreachable surfaces a network message", "[pairing]") {
    PairResponse r;
    r.httpStatus = 0;
    r.reachable = false;
    r.error = QStringLiteral("connect timeout");
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::Unreachable>(o));
    REQUIRE(std::get<PairingOutcome::Unreachable>(o).message == "connect timeout");
}

TEST_CASE("classify: unreachable without error falls back to default", "[pairing]") {
    PairResponse r;
    r.httpStatus = 0;
    r.reachable = false;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::Unreachable>(o));
    // Pin against the same translate() call the production code makes, so this
    // stays green under every bundled translator.
    REQUIRE(std::get<PairingOutcome::Unreachable>(o).message ==
            QCoreApplication::translate("dish::net::PairingOutcome", "Server unreachable"));
}

TEST_CASE("PairResponse::fromJson sets reachable=true on a parsed body", "[pairing]") {
    const auto r = PairResponse::fromJson(QJsonObject{{"ok", true}, {"sharedKey", "deadbeef"}});
    REQUIRE(r.ok);
    REQUIRE(r.reachable);
    REQUIRE(*r.sharedKey == "deadbeef");
}

TEST_CASE("classify: 403 pairingWindowClosed -> PairingWindowClosed", "[pairing]") {
    auto r = PairResponse::fromJson(
        QJsonObject{{"ok", false}, {"error", QStringLiteral("pairingWindowClosed")}});
    r.httpStatus = 403;
    REQUIRE(holds<PairingOutcome::PairingWindowClosed>(PairingOutcome::classify(r)));
}

TEST_CASE("classify: 429 rateLimited -> RateLimited carrying retryAfterSec", "[pairing]") {
    auto r = PairResponse::fromJson(QJsonObject{
        {"ok", false}, {"error", QStringLiteral("rateLimited")}, {"retryAfterSec", 25}});
    r.httpStatus = 429;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::RateLimited>(o));
    REQUIRE(std::get<PairingOutcome::RateLimited>(o).retryAfterSec == 25);
}

TEST_CASE("classify: 429 pinBurned -> RateLimited", "[pairing]") {
    auto r = PairResponse::fromJson(
        QJsonObject{{"ok", false}, {"error", QStringLiteral("pinBurned")}, {"retryAfterSec", 10}});
    r.httpStatus = 429;
    const auto o = PairingOutcome::classify(r);
    REQUIRE(holds<PairingOutcome::RateLimited>(o));
    REQUIRE(std::get<PairingOutcome::RateLimited>(o).retryAfterSec == 10);
}
