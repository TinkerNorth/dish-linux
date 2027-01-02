// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The model is driven with hand-built ConnectionRow vectors, the same value the
// ConnectionCoordinator's composer emits. No live network is stood up.

#include "core/reducer/ConnectionRows.h"
#include "qml/ConnectionListModel.h"

#include <catch2/catch_test_macros.hpp>

#include <QObject>

#include <vector>

using dish::qml::ConnectionListModel;
namespace cm = dish::composer;
namespace rd = dish::reducer;

namespace {

// QSignalSpy stand-in: DishTests links Catch2, not Qt6::Test.
struct RowSpy {
    int inserts = 0;
    int removes = 0;
    int moves = 0;
    int changes = 0;
    int firstRow = -1;
    int lastRow = -1;
    int moveSource = -1;
    int moveDest = -1;
    int changedTop = -1;
    int changedBottom = -1;
    QList<int> changedRoles;

    explicit RowSpy(QAbstractItemModel* model) {
        QObject::connect(model, &QAbstractItemModel::rowsInserted,
                         [this](const QModelIndex&, int first, int last) {
                             ++inserts;
                             firstRow = first;
                             lastRow = last;
                         });
        QObject::connect(model, &QAbstractItemModel::rowsRemoved,
                         [this](const QModelIndex&, int first, int last) {
                             ++removes;
                             firstRow = first;
                             lastRow = last;
                         });
        QObject::connect(model, &QAbstractItemModel::rowsMoved,
                         [this](const QModelIndex&, int start, int, const QModelIndex&, int row) {
                             ++moves;
                             moveSource = start;
                             moveDest = row;
                         });
        QObject::connect(model, &QAbstractItemModel::dataChanged,
                         [this](const QModelIndex& topLeft, const QModelIndex& bottomRight,
                                const QList<int>& roles) {
                             ++changes;
                             changedTop = topLeft.row();
                             changedBottom = bottomRight.row();
                             changedRoles = roles;
                         });
    }
};

cm::ConnectionRow connectedRow(const std::string& id = "conn-1") {
    cm::ConnectionRow r;
    r.id = id;
    r.label = "Living Room";
    r.ip = "192.168.1.50";
    r.udpPort = 9876;
    r.live = rd::UiLinkState::Connected;
    r.kind = rd::ConnectionKind::Satellite;
    r.boundSlotId = "slot-1";
    r.glyph = rd::ConnectionGlyph::SatelliteConnected;
    r.dotColor = rd::DotColor::Success;
    r.chip = rd::StatusChipKey::Online;
    r.latencyOneWayMs = 3.4;
    r.latencySamples = 64;
    return r;
}

cm::ConnectionRow savedRow(const std::string& id = "conn-2") {
    cm::ConnectionRow r;
    r.id = id;
    r.label = "Office";
    r.ip = "192.168.1.51";
    r.udpPort = 9876;
    r.live = rd::UiLinkState::Saved;
    r.glyph = rd::ConnectionGlyph::SatelliteOff;
    r.dotColor = rd::DotColor::Muted;
    r.chip = rd::StatusChipKey::Offline;
    return r;
}

QVariant roleOf(const ConnectionListModel& model, int row, int role) {
    return model.data(model.index(row, 0), role);
}

} // namespace

TEST_CASE("ConnectionListModel: roleNames covers every Roles enumerator", "[connmodel][roles]") {
    ConnectionListModel model;
    const auto names = model.roleNames();
    REQUIRE(names.size() == 29);
    REQUIRE(names.value(ConnectionListModel::IdRole) == QByteArray("connectionId"));
    REQUIRE(names.value(ConnectionListModel::TrustRole) == QByteArray("trust"));
    REQUIRE(names.value(ConnectionListModel::TierRole) == QByteArray("tier"));
    REQUIRE(names.value(ConnectionListModel::CompatRole) == QByteArray("compat"));
    REQUIRE(names.value(ConnectionListModel::ChipRole) == QByteArray("chip"));
    REQUIRE(names.value(ConnectionListModel::LiveLinkRole) == QByteArray("liveLink"));
    REQUIRE(names.value(ConnectionListModel::LatencyTextRole) == QByteArray("latencyText"));
    REQUIRE(names.value(ConnectionListModel::LatencySamplesRole) == QByteArray("latencySamples"));
    REQUIRE(names.value(ConnectionListModel::HostBackendRole) == QByteArray("hostBackend"));
    REQUIRE(names.value(ConnectionListModel::BackendAvailableRole) ==
            QByteArray("backendAvailable"));
    QSet<QByteArray> unique;
    for (const auto& n : names) { unique.insert(n); }
    REQUIRE(unique.size() == names.size());
}

TEST_CASE("ConnectionListModel: rowCount tracks the pushed rows", "[connmodel][rows]") {
    ConnectionListModel model;
    REQUIRE(model.rowCount() == 0);
    model.setRows({connectedRow(), savedRow()});
    REQUIRE(model.rowCount() == 2);
    model.setRows({savedRow()});
    REQUIRE(model.rowCount() == 1);
}

TEST_CASE("ConnectionListModel: data maps a connected row's roles + tokens", "[connmodel][data]") {
    ConnectionListModel model;
    model.setRows({connectedRow()});

    REQUIRE(roleOf(model, 0, ConnectionListModel::IdRole).toString() == "conn-1");
    REQUIRE(roleOf(model, 0, ConnectionListModel::LabelRole).toString() == "Living Room");
    REQUIRE(roleOf(model, 0, ConnectionListModel::IpRole).toString() == "192.168.1.50");
    REQUIRE(roleOf(model, 0, ConnectionListModel::UdpPortRole).toInt() == 9876);
    REQUIRE(roleOf(model, 0, ConnectionListModel::LinkStateRole).toString() == "connected");
    REQUIRE(roleOf(model, 0, ConnectionListModel::ChipRole).toString() == "online");
    REQUIRE(roleOf(model, 0, ConnectionListModel::DotColorRole).toString() == "success");
    REQUIRE(roleOf(model, 0, ConnectionListModel::GlyphRole).toString() == "satelliteConnected");
    REQUIRE(roleOf(model, 0, ConnectionListModel::BoundSlotIdRole).toString() == "slot-1");
    REQUIRE(roleOf(model, 0, ConnectionListModel::LiveLinkRole).toBool());
    // Pre-formatted by the pure core helper so both UIs render the same figure.
    REQUIRE(roleOf(model, 0, ConnectionListModel::LatencyTextRole).toString() == "~3.4 ms");
    REQUIRE(roleOf(model, 0, ConnectionListModel::LatencySamplesRole).toInt() == 64);
}

TEST_CASE("ConnectionListModel: a saved row maps offline tokens + a non-live link",
          "[connmodel][data]") {
    ConnectionListModel model;
    model.setRows({savedRow()});
    REQUIRE(roleOf(model, 0, ConnectionListModel::LinkStateRole).toString() == "saved");
    REQUIRE(roleOf(model, 0, ConnectionListModel::ChipRole).toString() == "offline");
    REQUIRE(roleOf(model, 0, ConnectionListModel::DotColorRole).toString() == "muted");
    REQUIRE(roleOf(model, 0, ConnectionListModel::GlyphRole).toString() == "satelliteOff");
    REQUIRE(roleOf(model, 0, ConnectionListModel::BoundSlotIdRole).toString().isEmpty());
    REQUIRE_FALSE(roleOf(model, 0, ConnectionListModel::LiveLinkRole).toBool());
    // No samples, so no text; the QML caption also gates on linkState.
    REQUIRE(roleOf(model, 0, ConnectionListModel::LatencyTextRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, ConnectionListModel::LatencySamplesRole).toInt() == 0);
}

TEST_CASE("ConnectionListModel: appending emits rowsInserted only for the delta",
          "[connmodel][signals]") {
    ConnectionListModel model;
    model.setRows({connectedRow()});

    RowSpy spy(&model);
    model.setRows({connectedRow(), savedRow()});

    REQUIRE(spy.inserts == 1);
    REQUIRE(spy.removes == 0);
    REQUIRE(spy.firstRow == 1);
    REQUIRE(spy.lastRow == 1);
}

TEST_CASE("ConnectionListModel: removing emits rowsRemoved only for the delta",
          "[connmodel][signals]") {
    ConnectionListModel model;
    model.setRows({connectedRow(), savedRow()});

    RowSpy spy(&model);
    model.setRows({connectedRow()});

    REQUIRE(spy.removes == 1);
    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.firstRow == 1);
    REQUIRE(spy.lastRow == 1);
}

TEST_CASE("ConnectionListModel: a same-count chip change emits dataChanged, not a reset",
          "[connmodel][signals]") {
    ConnectionListModel model;
    model.setRows({savedRow()});

    RowSpy spy(&model);

    auto r = savedRow();
    r.live = rd::UiLinkState::Connected; // same id/count, new state
    r.chip = rd::StatusChipKey::Online;
    model.setRows({r});

    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.removes == 0);
    REQUIRE(spy.changes == 1);
    REQUIRE(roleOf(model, 0, ConnectionListModel::ChipRole).toString() == "online");
}

TEST_CASE("ConnectionListModel: countChanged fires on a row-count delta, not a same-count patch",
          "[connmodel][signals]") {
    // The bind-button enable rule binds to `count`, so an in-place patch must
    // not re-emit it or QML re-evaluates the gate needlessly.
    ConnectionListModel model;
    model.setRows({savedRow()});

    int countEmissions = 0;
    QObject::connect(&model, &ConnectionListModel::countChanged,
                     [&countEmissions] { ++countEmissions; });

    auto patched = savedRow();
    patched.live = rd::UiLinkState::Connected;
    model.setRows({patched});
    REQUIRE(countEmissions == 0);

    model.setRows({patched, connectedRow()});
    REQUIRE(countEmissions == 1);
    REQUIRE(model.count() == 2);

    model.setRows({patched});
    REQUIRE(countEmissions == 2);
    REQUIRE(model.count() == 1);
}

TEST_CASE("ConnectionListModel: tier and compat vend their tokens", "[connmodel][data]") {
    ConnectionListModel model;
    auto row = connectedRow();
    row.tier = rd::LinkTier::Fastest;
    row.compat = rd::ProtocolCompat::SatelliteUpdateAvailable;
    auto saved = savedRow();
    saved.compat = rd::ProtocolCompat::Unknown;
    model.setRows({row, saved});

    CHECK(roleOf(model, 0, ConnectionListModel::TierRole).toString() == "fastest");
    CHECK(roleOf(model, 0, ConnectionListModel::CompatRole).toString() ==
          "satelliteUpdateAvailable");
    CHECK(roleOf(model, 1, ConnectionListModel::CompatRole).toString() == "unknown");

    const auto names = model.roleNames();
    CHECK(names.value(ConnectionListModel::TierRole) == "tier");
    CHECK(names.value(ConnectionListModel::CompatRole) == "compat");
}

TEST_CASE("ConnectionListModel: a compat move on the same rows is a dataChanged, not a reset",
          "[connmodel][signals]") {
    ConnectionListModel model;
    auto row = connectedRow();
    model.setRows({row});
    RowSpy spy(&model);
    row.compat = rd::ProtocolCompat::DishUpdateRequired;
    model.setRows({row});
    CHECK(spy.inserts == 0);
    CHECK(spy.removes == 0);
    CHECK(spy.changes == 1);
    CHECK(roleOf(model, 0, ConnectionListModel::CompatRole).toString() == "dishUpdateRequired");
}

TEST_CASE("ConnectionListModel: quiet re-push is silent and latency ticks target changed rows",
          "[connmodel][signals][d82]") {
    ConnectionListModel model;
    auto row0 = connectedRow("conn-1");
    auto row1 = connectedRow("conn-2");
    model.setRows({row0, row1});

    RowSpy spy(&model);
    CHECK_FALSE(model.setRows({row0, row1}));
    CHECK(spy.changes == 0);

    row1.latencyOneWayMs = 8.5;
    row1.latencySamples = 16;
    CHECK(model.setRows({row0, row1}));
    CHECK(spy.changes == 1);
    CHECK(spy.changedTop == 1);
    CHECK(spy.changedBottom == 1);
    CHECK(spy.changedRoles == QList<int>{ConnectionListModel::LatencyTextRole,
                                         ConnectionListModel::LatencySamplesRole});

    // Removing front connection emits rowsRemoved(0, 0) cleanly with zero dataChanged.
    RowSpy removeSpy(&model);
    CHECK(model.setRows({row1}));
    CHECK(removeSpy.removes == 1);
    CHECK(removeSpy.inserts == 0);
    CHECK(removeSpy.changes == 0);
    CHECK(removeSpy.firstRow == 0);
    CHECK(removeSpy.lastRow == 0);
    CHECK(roleOf(model, 0, ConnectionListModel::IdRole).toString() == QStringLiteral("conn-2"));
}

TEST_CASE("a live Satellite warns of a driver failure without losing the disconnect action",
          "[connmodel][backend][occupancy]") {
    ConnectionListModel model;
    cm::SessionSnapshot pc;
    pc.id = "mid:pc";
    pc.ip = "192.168.1.50";
    pc.backendAvailable = 0;
    for (const auto state : {rd::SessionPresence::Live, rd::SessionPresence::Faltering}) {
        pc.presence = state;
        REQUIRE(model.setRows(cm::buildConnectionSummaries({pc}, {}, {}, {}, {})));
        CHECK(roleOf(model, 0, ConnectionListModel::LiveLinkRole).toBool());
        CHECK(roleOf(model, 0, ConnectionListModel::DotColorRole).toString() ==
              QStringLiteral("warning"));
        CHECK(roleOf(model, 0, ConnectionListModel::ChipRole).toString() ==
              QStringLiteral("driverUnavailable"));
    }

    pc.presence = rd::SessionPresence::Live;
    SECTION("an idle bus clears the warning") {
        pc.hostBackend = rd::HostBackend::Idle;
        pc.backendAvailable = 1;
    }
    SECTION("a new session has no verdict yet") { pc.backendAvailable = -1; }
    SECTION("an inactive PC keeps its link state") { pc.presence = rd::SessionPresence::Idle; }
    REQUIRE(model.setRows(cm::buildConnectionSummaries({pc}, {}, {}, {}, {})));
    CHECK(roleOf(model, 0, ConnectionListModel::ChipRole).toString() !=
          QStringLiteral("driverUnavailable"));
    CHECK(roleOf(model, 0, ConnectionListModel::DotColorRole).toString() !=
          QStringLiteral("warning"));
}

TEST_CASE("ConnectionListModel: hostBackend and backendAvailable vend tokens and emit targeted "
          "dataChanged",
          "[connmodel][backend]") {
    ConnectionListModel model;
    auto row = connectedRow("conn-1");
    row.hostBackend = rd::HostBackend::Idle;
    row.backendAvailable = 1;
    model.setRows({row});

    CHECK(roleOf(model, 0, ConnectionListModel::HostBackendRole).toString() ==
          QStringLiteral("idle"));
    CHECK(roleOf(model, 0, ConnectionListModel::BackendAvailableRole).toInt() == 1);

    RowSpy spy(&model);
    row.hostBackend = rd::HostBackend::Unavailable;
    row.backendAvailable = 0;
    CHECK(model.setRows({row}));
    CHECK(spy.changes == 1);
    CHECK(spy.changedRoles == QList<int>{ConnectionListModel::HostBackendRole,
                                         ConnectionListModel::BackendAvailableRole});
    CHECK(roleOf(model, 0, ConnectionListModel::HostBackendRole).toString() ==
          QStringLiteral("unavailable"));
    CHECK(roleOf(model, 0, ConnectionListModel::BackendAvailableRole).toInt() == 0);
}

TEST_CASE("ConnectionListModel: TrustRole vends tokens and emits targeted dataChanged",
          "[connmodel][trust]") {
    ConnectionListModel model;
    auto row = connectedRow("conn-1");
    row.trust = rd::SatelliteTrust::Paired;
    model.setRows({row});
    CHECK(roleOf(model, 0, ConnectionListModel::TrustRole).toString() == QStringLiteral("paired"));

    RowSpy spy(&model);
    row.trust = rd::SatelliteTrust::Refused;
    CHECK(model.setRows({row}));
    CHECK(spy.changes == 1);
    CHECK(spy.changedRoles == QList<int>{ConnectionListModel::TrustRole});
    CHECK(roleOf(model, 0, ConnectionListModel::TrustRole).toString() == QStringLiteral("refused"));
}
