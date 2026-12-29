// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Live Satellite E2E harness (ERR-UX-13): exercises real HTTPS control-plane
// endpoints (/api/host, /api/server/capabilities, /api/screen,
// /api/screen/displays, /api/screen/streams) against a reachable Satellite host
// when configured via environment variables:
//   DISH_E2E_HOST    (e.g. 192.168.1.50 or 127.0.0.1)
//   DISH_E2E_PORT    (optional, defaults to 9443)
//   DISH_E2E_DEVICE  (optional paired X-Device-Id)
//   DISH_E2E_HMAC    (optional X-Hmac-Proof for authed routes)
//
// Cleanly calls SKIP() when DISH_E2E_HOST is unset so headless CI without a
// live Satellite host never fails falsely.

#include "Network/HTTPClient.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QEventLoop>
#include <QString>
#include <QTimer>

#include <cstdlib>

namespace {

QString envOrEmpty(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr ? QString::fromUtf8(v).trimmed() : QString();
}

int envIntOr(const char* name, int fallback) {
    const QString s = envOrEmpty(name);
    bool ok = false;
    const int val = s.toInt(&ok);
    return (ok && val > 0) ? val : fallback;
}

bool waitForDone(bool& done, int timeoutMs = 6000) {
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    while (!done && timer.isActive()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done;
}

} // namespace

TEST_CASE("Live Satellite E2E: unauthenticated host probe & capabilities",
          "[e2e][live-satellite]") {
    const QString host = envOrEmpty("DISH_E2E_HOST");
    if (host.isEmpty()) { SKIP("DISH_E2E_HOST not set; skipping live Satellite E2E suite"); }
    const int port = envIntOr("DISH_E2E_PORT", 9443);

    dish::net::HTTPClient http;
    http.setPinVerifier([](const QString&, const QByteArray&, bool& mismatch) {
        mismatch = false;
        return true;
    });

    bool hostDone = false;
    dish::models::HostProbeDto probe{};
    http.getHost(host, port, [&](const dish::models::HostProbeDto& dto) {
        probe = dto;
        hostDone = true;
    });
    REQUIRE(waitForDone(hostDone));
    CHECK(probe.reachable);
    CHECK_FALSE(probe.hostName.isEmpty());

    bool capsDone = false;
    dish::models::CapabilitiesDto caps{};
    http.getCapabilities(host, port, [&](const dish::models::CapabilitiesDto& dto) {
        caps = dto;
        capsDone = true;
    });
    REQUIRE(waitForDone(capsDone));
    CHECK(caps.reachable);
}

TEST_CASE("Live Satellite E2E: authenticated screen, displays & Protocol v8 streams roster",
          "[e2e][live-satellite][v8]") {
    const QString host = envOrEmpty("DISH_E2E_HOST");
    const QString deviceId = envOrEmpty("DISH_E2E_DEVICE");
    const QString hmac = envOrEmpty("DISH_E2E_HMAC");
    if (host.isEmpty() || deviceId.isEmpty() || hmac.isEmpty()) {
        SKIP("DISH_E2E_HOST / DISH_E2E_DEVICE / DISH_E2E_HMAC not set; skipping authed E2E");
    }
    const int port = envIntOr("DISH_E2E_PORT", 9443);

    dish::net::HTTPClient http;
    http.setPinVerifier([](const QString&, const QByteArray&, bool& mismatch) {
        mismatch = false;
        return true;
    });

    bool displaysDone = false;
    dish::models::ScreenDisplaysResponseDto displays{};
    http.getScreenDisplays(host, port, deviceId, hmac,
                           [&](const dish::models::ScreenDisplaysResponseDto& dto) {
                               displays = dto;
                               displaysDone = true;
                           });
    REQUIRE(waitForDone(displaysDone));
    CHECK(displays.reachable);

    bool streamsDone = false;
    dish::models::MultiStreamListResponseDto list{};
    http.getScreenStreams(host, port, deviceId, hmac,
                          [&](const dish::models::MultiStreamListResponseDto& dto) {
                              list = dto;
                              streamsDone = true;
                          });
    REQUIRE(waitForDone(streamsDone));
    CHECK(list.reachable);
}
