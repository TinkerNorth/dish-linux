// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The SatelliteClient receive threads read the bindings to find the slot a
// feedback message belongs to, while the UI thread binds and unbinds. Unguarded,
// the reader can copy a table the writer is freeing.

#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnectionManager.h"

#include "ManagerRig.h"
#include "QSettingsFixture.h"

#include <catch2/catch_test_macros.hpp>

#include <QHash>
#include <QJsonObject>
#include <QSettings>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

using dish::net::ConnectionHub;
using dish::test::makeSharedSettings;

namespace {

constexpr int kRebinds = 500;
const QString kSlot = QStringLiteral("sdl:3");
const QString kSatellite = QStringLiteral("mid:m1");
const QString kControllerPath = QStringLiteral("/api/connections/c-1/controllers/0");

dish::test::PairingAnswer rejectFirstBinding(const dish::test::ManagerRig& rig,
                                             const dish::test::SeenRequest& request) {
    if (request.path != kControllerPath) { return dish::test::grantingEverything(request); }
    const bool first = rig.listener.seen(kControllerPath) == 1;
    const auto result = first ? QStringLiteral("backendUnavailable") : QStringLiteral("ok");
    const QJsonObject controller{{QStringLiteral("ctrlIdx"), 0},
                                 {QStringLiteral("result"), result}};
    return {200, QJsonObject{{QStringLiteral("controller"), controller}}};
}

// The hub as AppModel builds it, over an in-memory store, so no socket opens.
struct HubUnderTest {
    HubUnderTest() {
        const auto shared = makeSharedSettings();
        store = std::make_unique<dish::net::ConnectionStore>(
            std::unique_ptr<QSettings>(new QSettings(shared->fileName(), QSettings::IniFormat)));
        wifi = std::make_unique<dish::net::WifiConnectionManager>(store.get());
        hub = std::make_unique<ConnectionHub>(wifi.get(), store.get());
    }

    std::unique_ptr<dish::net::ConnectionStore> store;
    std::unique_ptr<dish::net::WifiConnectionManager> wifi;
    std::unique_ptr<ConnectionHub> hub;
};

bool isAPublishedTable(const QHash<QString, QString>& bindings) {
    const bool unbound = bindings.isEmpty();
    const bool bound = bindings.size() == 1 && bindings.value(kSlot) == kSatellite;
    return unbound || bound;
}

// A receive thread's side: read until the UI thread is done, counting any table
// that is neither of the two the UI thread ever published.
void readUntilDone(const ConnectionHub& hub, const std::atomic<bool>& done,
                   std::atomic<int>& unpublished) {
    while (!done.load()) {
        if (!isAPublishedTable(hub.bindings())) { ++unpublished; }
    }
}

} // namespace

TEST_CASE("a receive thread reading the bindings while the UI thread rebinds sees whole tables",
          "[hub][threads]") {
    HubUnderTest h;
    std::atomic<bool> done{false};
    std::atomic<int> unpublished{0};
    std::thread receiver(readUntilDone, std::cref(*h.hub), std::cref(done), std::ref(unpublished));

    for (int i = 0; i < kRebinds; ++i) {
        h.hub->bind(kSlot, kSatellite);
        h.hub->unbind(kSlot);
    }
    done.store(true);
    receiver.join();

    CHECK(unpublished.load() == 0);
}

TEST_CASE("retrying a rejected binding asks the live satellite to apply the same pad again",
          "[hub][binding-confirmation]") {
    dish::test::ManagerRig rig;
    REQUIRE(rig.listener.listening());
    ConnectionHub hub(rig.wifi.get(), rig.store.get());
    const auto id = rig.server.id();
    rig.store->setSharedKey(dish::test::kFixtureSharedKey, id);
    rig.listener.respond = [&rig](const auto& request) { return rejectFirstBinding(rig, request); };
    rig.wifi->connectTo(rig.server, dish::net::ConnectIntent::UserInitiated);
    auto* const conn = rig.wifi->get(id);
    REQUIRE(conn != nullptr);
    REQUIRE(dish::test::spinFor([&] { return conn->state() == dish::net::SessionState::Live; }));

    rig.listener.hold();
    hub.bind(kSlot, id);
    REQUIRE(dish::test::spinFor([&] { return rig.listener.seen(kControllerPath) == 1; }));
    CHECK_FALSE(conn->slotApplyResult(kSlot).has_value());
    CHECK_FALSE(conn->sendTarget().has_value());
    rig.listener.release();
    REQUIRE(dish::test::spinFor([&] { return rig.errors() == 1; }));
    CHECK_FALSE(conn->sendTarget().has_value());
    CHECK(conn->slotApplyResult(kSlot) == dish::proto::kApplyBackendUnavailable);
    rig.listener.hold();
    hub.bind(kSlot, id);
    CHECK_FALSE(conn->slotApplyResult(kSlot).has_value());
    rig.listener.release();
    REQUIRE(dish::test::spinFor([&] { return conn->sendTarget().has_value(); }));
    CHECK(conn->slotApplyResult(kSlot) == dish::proto::kApplyOk);
    hub.bind(kSlot, id);
    CHECK(rig.listener.seen(kControllerPath) == 2);
    CHECK(conn->slotApplyResult(kSlot) == dish::proto::kApplyOk);
    rig.listener.hold();
    conn->attachSlot(kSlot, dish::proto::kControllerTypePlayStation, false, false, false);
    CHECK_FALSE(conn->slotApplyResult(kSlot).has_value());
    rig.listener.release();
    REQUIRE(dish::test::spinFor([&] { return conn->slotApplyResult(kSlot).has_value(); }));
    rig.wifi->disconnectByUser(id);
    CHECK_FALSE(conn->slotApplyResult(kSlot).has_value());
    hub.unbind(kSlot);
    CHECK_FALSE(conn->slotApplyResult(kSlot).has_value());
}

TEST_CASE("binding a second controller to the same satellite keeps the first bound",
          "[hub][multi-controller]") {
    HubUnderTest h;
    const QString pad1 = QStringLiteral("sdl:10");
    const QString pad2 = QStringLiteral("sdl:11");
    h.hub->bind(pad1, kSatellite);
    h.hub->bind(pad2, kSatellite);

    const auto table = h.hub->bindings();
    CHECK(table.size() == 2);
    CHECK(table.value(pad1) == kSatellite);
    CHECK(table.value(pad2) == kSatellite);

    // Unbinding pad1 leaves pad2 intact.
    h.hub->unbind(pad1);
    const auto after = h.hub->bindings();
    CHECK(after.size() == 1);
    CHECK(after.value(pad2) == kSatellite);
}
