// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Models/Models.h"
#include "composer/ConnectionsComposer.h"
#include "core/reducer/DirectClaimFailure.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/UsbPathMachine.h"
#include "qml/SlotListModel.h"

#include <catch2/catch_test_macros.hpp>

#include <QObject>
#include <QVariant>

#include <cstdint>

using dish::qml::SlotListModel;
namespace m = dish::models;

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

// The "everything on" arm: bound, motion + lightbar, USB-direct, rates measured.
m::ControllerSlot richSlot() {
    m::ControllerSlot s;
    s.id = QStringLiteral("slot-1");
    s.name = QStringLiteral("DualSense");
    s.boundConnectionId = QStringLiteral("conn-1");
    m::ConnectionSummary cs;
    cs.id = QStringLiteral("conn-1");
    cs.label = QStringLiteral("Living Room");
    cs.live = m::LinkState::Connected;
    s.boundStatus = cs;
    s.bindingResult = dish::proto::kApplyOk;
    s.capabilities.hasMotion = true;
    s.capabilities.hasLightbar = true;
    s.capabilities.batteryLevel = 80;
    s.capabilities.batteryStatus = 1; // discharging
    s.usbDirect = true;
    s.liveRates.gamepadHz = 250;
    s.liveRates.gamepadPeakHz = 250;
    s.liveRates.motionHz = 200;
    s.liveRates.directPollHz = 1000;
    return s;
}

// The "all off" arm: unbound, no caps, no measured rates.
m::ControllerSlot plainSlot(const QString& id = QStringLiteral("slot-0")) {
    m::ControllerSlot s;
    s.id = id;
    s.name = QStringLiteral("Xbox Pad");
    return s; // batteryLevel defaults to 0xFF, no caps, no rates
}

QVariant roleOf(const SlotListModel& model, int row, int role) {
    return model.data(model.index(row, 0), role);
}

} // namespace

TEST_CASE("SlotListModel: roleNames covers every Roles enumerator", "[slotmodel][roles]") {
    SlotListModel model;
    const auto names = model.roleNames();
    // One entry per declared role: a role added without a name drifts this count.
    REQUIRE(names.size() == 59);
    REQUIRE(names.value(SlotListModel::BindingFailureRole) == QByteArray("bindingFailure"));
    REQUIRE(names.value(SlotListModel::HasRumbleRole) == QByteArray("hasRumble"));
    REQUIRE(names.value(SlotListModel::HasTriggerEffectsRole) == QByteArray("hasTriggerEffects"));
    REQUIRE(names.value(SlotListModel::HasTriggerRumbleRole) == QByteArray("hasTriggerRumble"));
    REQUIRE(names.value(SlotListModel::HasMicRouteRole) == QByteArray("hasMicRoute"));
    REQUIRE(names.value(SlotListModel::HasSpeakerRouteRole) == QByteArray("hasSpeakerRoute"));
    REQUIRE(names.value(SlotListModel::HasHapticRouteRole) == QByteArray("hasHapticRoute"));
    REQUIRE(names.value(SlotListModel::IsMoonlightBindingRole) == QByteArray("isMoonlightBinding"));
    REQUIRE(names.value(SlotListModel::BindingSlotOrdinalRole) == QByteArray("bindingSlotOrdinal"));
    REQUIRE(names.value(SlotListModel::BindingHostCapacityRole) ==
            QByteArray("bindingHostCapacity"));
    REQUIRE(names.value(SlotListModel::SatMaxControllersRole) == QByteArray("satMaxControllers"));
    REQUIRE(names.value(SlotListModel::SatYourSlotsRole) == QByteArray("satYourSlots"));
    REQUIRE(names.value(SlotListModel::SatOtherSlotsRole) == QByteArray("satOtherSlots"));
    REQUIRE(names.value(SlotListModel::SatSessionFailureRole) == QByteArray("satSessionFailure"));
    REQUIRE(names.value(SlotListModel::SatCloseReasonRole) == QByteArray("satCloseReason"));
    REQUIRE(names.value(SlotListModel::UsbIdRole) == QByteArray("usbId"));
    REQUIRE(names.value(SlotListModel::MicArmedRole) == QByteArray("micArmed"));
    REQUIRE(names.value(SlotListModel::MicMutedRole) == QByteArray("micMuted"));
    REQUIRE(names.value(SlotListModel::BatteryLowRole) == QByteArray("batteryLow"));
    REQUIRE(names.value(SlotListModel::IdRole) == QByteArray("slotId"));
    REQUIRE(names.value(SlotListModel::NameRole) == QByteArray("name"));
    REQUIRE(names.value(SlotListModel::BluetoothRole) == QByteArray("bluetooth"));
    REQUIRE(names.value(SlotListModel::RemappableRole) == QByteArray("remappable"));
    REQUIRE(names.value(SlotListModel::EmulateNameRole) == QByteArray("emulateName"));
    REQUIRE(names.value(SlotListModel::RegisteringRole) == QByteArray("registering"));
    REQUIRE(names.value(SlotListModel::BindableRole) == QByteArray("bindable"));
    REQUIRE(names.value(SlotListModel::GamepadHzShownRole) == QByteArray("gamepadHzShown"));
    REQUIRE(names.value(SlotListModel::PollHzShownRole) == QByteArray("pollHzShown"));
    REQUIRE(names.value(SlotListModel::PathPhaseRole) == QByteArray("pathPhase"));
    REQUIRE(names.value(SlotListModel::DesiredPathRole) == QByteArray("desiredPath"));
    REQUIRE(names.value(SlotListModel::PathSupportedRole) == QByteArray("pathSupported"));
    REQUIRE(names.value(SlotListModel::ClaimInProgressRole) == QByteArray("claimInProgress"));
    REQUIRE(names.value(SlotListModel::DirectFailureRole) == QByteArray("directFailure"));
    REQUIRE(names.value(SlotListModel::WaitingForControllerRole) ==
            QByteArray("waitingForController"));
    REQUIRE(names.value(SlotListModel::SatIpRole) == QByteArray("satIp"));
    REQUIRE(names.value(SlotListModel::SatLinkStateRole) == QByteArray("satLinkState"));
    REQUIRE(names.value(SlotListModel::SatChipRole) == QByteArray("satChip"));
    REQUIRE(names.value(SlotListModel::SatDotColorRole) == QByteArray("satDotColor"));
    REQUIRE(names.value(SlotListModel::SatGlyphRole) == QByteArray("satGlyph"));
    REQUIRE(names.value(SlotListModel::SatLatencyTextRole) == QByteArray("satLatencyText"));
    REQUIRE(names.value(SlotListModel::SatLatencySamplesRole) == QByteArray("satLatencySamples"));
    REQUIRE(names.value(SlotListModel::HasTouchpadRole) == QByteArray("hasTouchpad"));
    REQUIRE(names.value(SlotListModel::VerifiedModelRole) == QByteArray("verifiedModel"));
    QSet<QByteArray> unique;
    for (const auto& n : names) { unique.insert(n); }
    REQUIRE(unique.size() == names.size());
}

TEST_CASE("SlotListModel: rowCount tracks the pushed slot list", "[slotmodel][rows]") {
    SlotListModel model;
    REQUIRE(model.rowCount() == 0);
    model.setState({plainSlot(), richSlot()});
    REQUIRE(model.rowCount() == 2);
    model.setState({plainSlot()});
    REQUIRE(model.rowCount() == 1);
    model.setState({});
    REQUIRE(model.rowCount() == 0);
}

TEST_CASE("SlotListModel: data maps a bound rich pad's roles", "[slotmodel][data]") {
    SlotListModel model;
    model.setState({richSlot()});

    REQUIRE(roleOf(model, 0, SlotListModel::IdRole).toString() == "slot-1");
    REQUIRE(roleOf(model, 0, SlotListModel::NameRole).toString() == "DualSense");
    REQUIRE(roleOf(model, 0, SlotListModel::BoundRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::BoundConnectionIdRole).toString() == "conn-1");
    REQUIRE(roleOf(model, 0, SlotListModel::BoundLabelRole).toString() == "Living Room");
    REQUIRE(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::DotColorRole).toString() == "success");
    REQUIRE(roleOf(model, 0, SlotListModel::UsbDirectRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::BindableRole).toBool());

    REQUIRE(roleOf(model, 0, SlotListModel::HasMotionRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::HasLightbarRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::BatteryLevelRole).toInt() == 80);
    REQUIRE(roleOf(model, 0, SlotListModel::BatteryStatusRole).toInt() == 1);
    REQUIRE(roleOf(model, 0, SlotListModel::BatteryKnownRole).toBool());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::BatteryLowRole).toBool());

    // USB-direct plus a live gamepadHz is the only combination that reads Live.
    REQUIRE(roleOf(model, 0, SlotListModel::GamepadHzRole).toInt() == 250);
    REQUIRE(roleOf(model, 0, SlotListModel::GamepadHzLiveRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::GamepadHzShownRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::MotionHzRole).toInt() == 200);
    REQUIRE(roleOf(model, 0, SlotListModel::MotionHzShownRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::PollHzRole).toInt() == 1000);
    REQUIRE(roleOf(model, 0, SlotListModel::PollHzShownRole).toBool());
}

TEST_CASE("a connected PC is not a streaming binding while its controller PUT is pending",
          "[slotmodel][binding-confirmation]") {
    SlotListModel model;
    auto slot = richSlot();
    slot.bindingResult.reset();
    model.setState({slot});
    CHECK(roleOf(model, 0, SlotListModel::RegisteringRole).toBool());
    CHECK_FALSE(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    CHECK(roleOf(model, 0, SlotListModel::DotColorRole).toString() == "warning");
    CHECK(roleOf(model, 0, SlotListModel::BindingFailureRole).toString().isEmpty());
    slot.bindingResult = dish::proto::kApplyBackendUnavailable;
    model.setState({slot});
    CHECK_FALSE(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    CHECK_FALSE(roleOf(model, 0, SlotListModel::RegisteringRole).toBool());
    CHECK(roleOf(model, 0, SlotListModel::BindingFailureRole).toString() == "backendUnavailable");
    slot.bindingResult = dish::proto::kApplyReplugFailed;
    model.setState({slot});
    CHECK(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    CHECK(roleOf(model, 0, SlotListModel::BindingFailureRole).toString() == "replugFailed");
    slot.bindingResult = dish::proto::kApplyOk;
    model.setState({slot});
    CHECK(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    CHECK(roleOf(model, 0, SlotListModel::BindingFailureRole).toString().isEmpty());
}

TEST_CASE("a Moonlight binding needs no Satellite controller reply",
          "[slotmodel][binding-confirmation]") {
    SlotListModel model;
    auto slot = richSlot();
    slot.isMoonlightBinding = true;
    slot.bindingResult.reset();
    model.setState({slot});
    CHECK(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    CHECK_FALSE(roleOf(model, 0, SlotListModel::RegisteringRole).toBool());
    CHECK(roleOf(model, 0, SlotListModel::BindingFailureRole).toString().isEmpty());
}

TEST_CASE("SlotListModel: data maps an unbound plain pad's off-state roles", "[slotmodel][data]") {
    SlotListModel model;
    model.setState({plainSlot()});

    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::BoundRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::BoundConnectionIdRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::BoundLabelRole).toString().isEmpty());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::DotColorRole).toString() == "muted");
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::HasMotionRole).toBool());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::HasLightbarRole).toBool());
    // 0xFF is the "battery unknown" level, so the chip stays hidden.
    REQUIRE(roleOf(model, 0, SlotListModel::BatteryLevelRole).toInt() == 255);
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::BatteryKnownRole).toBool());
    // An unknown level cannot be judged, so it is not low.
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::BatteryLowRole).toBool());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::GamepadHzShownRole).toBool());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::MotionHzShownRole).toBool());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::PollHzShownRole).toBool());
}

TEST_CASE("SlotListModel: hasTouchpad reflects the pad's touch surface", "[slotmodel][data]") {
    // The capability solver gates both the Touchpad and the Mouse row on this,
    // so a pad without a touch surface can never be offered mouse routing.
    SlotListModel model;
    model.setState({plainSlot()});
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::HasTouchpadRole).toBool());

    auto s = richSlot();
    s.capabilities.hasTouchpad = true;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::HasTouchpadRole).toBool());
}

TEST_CASE("SlotListModel: verifiedModel reflects the known-layout flag", "[slotmodel][data]") {
    // Drives the Direct option card's "Layout guessed" chip: false means the
    // raw-HID fast lane would be guessing this pad's report layout.
    SlotListModel model;
    model.setState({plainSlot()});
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::VerifiedModelRole).toBool());

    auto s = richSlot();
    s.verifiedModel = true;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::VerifiedModelRole).toBool());
}

TEST_CASE("SlotListModel: remappable defaults off and reflects the slot flag",
          "[slotmodel][data]") {
    // Only a raw-joystick-backed SDL slot is remappable, so the page entry stays
    // hidden for a synthetic / game-controller / virtual slot.
    SlotListModel model;
    model.setState({plainSlot()});
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::RemappableRole).toBool());

    auto s = plainSlot();
    s.remappable = true;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::RemappableRole).toBool());
}

TEST_CASE("SlotListModel: bluetooth defaults off and reflects the slot flag", "[slotmodel][data]") {
    // Only a pad the bridge classified as Bluetooth-attached reads true; every
    // other slot keeps the wired glyph family and transport chip.
    SlotListModel model;
    model.setState({plainSlot()});
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::BluetoothRole).toBool());

    auto s = plainSlot();
    s.bluetooth = true;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::BluetoothRole).toBool());
}

TEST_CASE("SlotListModel: a bound-but-not-connected slot shows the warning dot",
          "[slotmodel][data]") {
    SlotListModel model;
    auto s = richSlot();
    s.boundStatus->live = m::LinkState::Connecting;
    model.setState({s});
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::LiveRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::DotColorRole).toString() == "warning");
}

TEST_CASE("SlotListModel: a non-direct pad reports its gamepad rate as a hidden-unless-peak chip",
          "[slotmodel][rates]") {
    SlotListModel model;
    auto s = plainSlot();
    s.usbDirect = false;
    s.liveRates.gamepadHz = 120;
    s.liveRates.gamepadPeakHz = 0;
    model.setState({s});
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::GamepadHzShownRole).toBool());

    s.liveRates.gamepadPeakHz = 144;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::GamepadHzShownRole).toBool());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::GamepadHzLiveRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::GamepadHzRole).toInt() == 144);
}

TEST_CASE("SlotListModel: appending a slot emits rowsInserted only for the delta",
          "[slotmodel][signals]") {
    SlotListModel model;
    model.setState({plainSlot(QStringLiteral("a"))});

    RowSpy spy(&model);
    model.setState({plainSlot(QStringLiteral("a")), plainSlot(QStringLiteral("b"))});

    REQUIRE(spy.inserts == 1);
    REQUIRE(spy.removes == 0);
    REQUIRE(spy.firstRow == 1);
    REQUIRE(spy.lastRow == 1);
    REQUIRE(model.rowCount() == 2);
}

TEST_CASE("SlotListModel: removing a slot emits rowsRemoved only for the delta",
          "[slotmodel][signals]") {
    SlotListModel model;
    model.setState({plainSlot(QStringLiteral("a")), plainSlot(QStringLiteral("b"))});

    RowSpy spy(&model);
    model.setState({plainSlot(QStringLiteral("a"))});

    REQUIRE(spy.removes == 1);
    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.firstRow == 1);
    REQUIRE(spy.lastRow == 1);
    REQUIRE(model.rowCount() == 1);
}

TEST_CASE("SlotListModel: a same-count telemetry tick emits dataChanged, not a reset",
          "[slotmodel][signals]") {
    SlotListModel model;
    model.setState({richSlot()});

    RowSpy spy(&model);

    auto s = richSlot();
    s.liveRates.gamepadHz = 500; // a Hz moved, same slot count
    model.setState({s});

    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.removes == 0);
    REQUIRE(spy.changes == 1);
    REQUIRE(roleOf(model, 0, SlotListModel::GamepadHzRole).toInt() == 500);
}

TEST_CASE("SlotListModel: countChanged fires on a row-count delta, not a same-count patch",
          "[slotmodel][signals]") {
    // The page's empty-state and bind gates read `count`, so a quiet telemetry
    // tick must not re-emit it or QML re-evaluates those gates for nothing.
    SlotListModel model;
    model.setState({richSlot()});

    int countEmissions = 0;
    QObject::connect(&model, &SlotListModel::countChanged, [&countEmissions] { ++countEmissions; });

    auto s = richSlot();
    s.liveRates.gamepadHz = 500;
    model.setState({s});
    REQUIRE(countEmissions == 0);

    model.setState({s, plainSlot(QStringLiteral("b"))});
    REQUIRE(countEmissions == 1);
    REQUIRE(model.count() == 2);

    model.setState({s});
    REQUIRE(countEmissions == 2);
    REQUIRE(model.count() == 1);
}

TEST_CASE("SlotListModel: out-of-range index returns an invalid variant", "[slotmodel][data]") {
    SlotListModel model;
    model.setState({plainSlot()});
    REQUIRE_FALSE(model.data(model.index(5, 0), SlotListModel::NameRole).isValid());
}

namespace r = dish::reducer;

TEST_CASE("SlotListModel: path roles default to the inert unsupported state", "[slotmodel][path]") {
    // A plain slot carries no USB path entry, so the control is hidden and the
    // tokens read their defaults.
    SlotListModel model;
    model.setState({plainSlot()});
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::PathSupportedRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::PathPhaseRole).toString() == "routed");
    REQUIRE(roleOf(model, 0, SlotListModel::DesiredPathRole).toString() == "standard");
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::ClaimInProgressRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::DirectFailureRole).toString().isEmpty());
}

TEST_CASE("SlotListModel: a supported Direct slot exposes the path roles as tokens",
          "[slotmodel][path]") {
    SlotListModel model;
    auto s = richSlot();
    s.pathSupported = true;
    s.pathPhase = r::UsbPhase::Direct;
    s.desiredPath = r::PathChoice::Direct;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::PathSupportedRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::PathPhaseRole).toString() == "direct");
    REQUIRE(roleOf(model, 0, SlotListModel::DesiredPathRole).toString() == "direct");
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::ClaimInProgressRole).toBool());
}

TEST_CASE("SlotListModel: a receiver waiting for a controller is Direct and not claiming",
          "[slotmodel][path][receiver]") {
    SlotListModel model;
    auto s = plainSlot();
    s.pathSupported = true;
    s.pathPhase = r::UsbPhase::Direct;
    s.desiredPath = r::PathChoice::Direct;
    s.waitingForController = true;
    s.bindable = false;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::WaitingForControllerRole).toBool());
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::BindableRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::PathPhaseRole).toString() == "direct");
    REQUIRE_FALSE(roleOf(model, 0, SlotListModel::ClaimInProgressRole).toBool());
}

TEST_CASE("SlotListModel: claimInProgress is true exactly in the Claiming phase",
          "[slotmodel][path]") {
    SlotListModel model;
    auto s = plainSlot();
    s.pathSupported = true;
    s.pathPhase = r::UsbPhase::Claiming;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::ClaimInProgressRole).toBool());
    REQUIRE(roleOf(model, 0, SlotListModel::PathPhaseRole).toString() == "claiming");
}

TEST_CASE(
    "SlotListModel: a Direct failure surfaces as a token; needsReplug/restoreStuck phases map",
    "[slotmodel][path]") {
    SlotListModel model;
    auto s = plainSlot();
    s.pathSupported = true;
    s.pathPhase = r::UsbPhase::Routed;
    s.directFailure = r::DirectClaimFailure::Busy;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::DirectFailureRole).toString() == "busy");

    s.directFailure.reset();
    s.pathPhase = r::UsbPhase::NeedsReplug;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::PathPhaseRole).toString() == "needsReplug");
    REQUIRE(roleOf(model, 0, SlotListModel::DirectFailureRole).toString().isEmpty());

    s.pathPhase = r::UsbPhase::RestoreStuck;
    model.setState({s});
    REQUIRE(roleOf(model, 0, SlotListModel::PathPhaseRole).toString() == "restoreStuck");
}

namespace {

// Carries the render keys and latency exactly as ConnectionsComposer derives them.
dish::composer::ConnectionRow connectedRow(const std::string& id = "conn-1") {
    dish::composer::ConnectionRow row;
    row.id = id;
    row.label = "Living Room";
    row.live = r::UiLinkState::Connected;
    row.ip = "192.168.1.24";
    row.udpPort = 47811;
    row.glyph = r::ConnectionGlyph::SatelliteConnected;
    row.dotColor = r::DotColor::Success;
    row.chip = r::StatusChipKey::Online;
    row.latencyOneWayMs = 3.4;
    row.latencySamples = 64;
    return row;
}

} // namespace

TEST_CASE("SlotListModel: a bound slot joins its connection row's render tokens",
          "[slotmodel][satjoin]") {
    SlotListModel model;
    model.setState({richSlot()}); // bound to "conn-1"
    model.setConnectionRows({connectedRow()});

    REQUIRE(roleOf(model, 0, SlotListModel::SatIpRole).toString() == "192.168.1.24");
    REQUIRE(roleOf(model, 0, SlotListModel::SatLinkStateRole).toString() == "connected");
    REQUIRE(roleOf(model, 0, SlotListModel::SatChipRole).toString() == "online");
    REQUIRE(roleOf(model, 0, SlotListModel::SatDotColorRole).toString() == "success");
    REQUIRE(roleOf(model, 0, SlotListModel::SatGlyphRole).toString() == "satelliteConnected");
    // Same formatter and samples gate as ConnectionListModel, so the Home wire
    // label and the Connections row can never disagree.
    REQUIRE(roleOf(model, 0, SlotListModel::SatLatencyTextRole).toString() ==
            QString::fromStdString(dish::reducer::formatLatencyMs(3.4)));
    REQUIRE(roleOf(model, 0, SlotListModel::SatLatencySamplesRole).toInt() == 64);
}

TEST_CASE("SlotListModel: an unbound slot's join roles are the inert empties",
          "[slotmodel][satjoin]") {
    SlotListModel model;
    model.setState({plainSlot()});
    model.setConnectionRows({connectedRow()}); // a row exists, but nothing binds it

    REQUIRE(roleOf(model, 0, SlotListModel::SatIpRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatLinkStateRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatChipRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatDotColorRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatGlyphRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatLatencyTextRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatLatencySamplesRole).toInt() == 0);
}

TEST_CASE("SlotListModel: a binding whose row has vanished degrades to the empties",
          "[slotmodel][satjoin]") {
    // A forget can drop the row while the slot still carries the stale binding
    // for a beat, and the Home cell has to render the ghost, not garbage.
    SlotListModel model;
    model.setState({richSlot()}); // bound to "conn-1"
    model.setConnectionRows({connectedRow("conn-OTHER")});

    REQUIRE(roleOf(model, 0, SlotListModel::SatIpRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatChipRole).toString().isEmpty());
    REQUIRE(roleOf(model, 0, SlotListModel::SatLatencySamplesRole).toInt() == 0);
}

TEST_CASE("SlotListModel: the latency text stays empty until the window has samples",
          "[slotmodel][satjoin]") {
    SlotListModel model;
    model.setState({richSlot()});
    auto row = connectedRow();
    row.latencySamples = 0; // value carried but unseeded
    model.setConnectionRows({row});
    REQUIRE(roleOf(model, 0, SlotListModel::SatLatencyTextRole).toString().isEmpty());
}

TEST_CASE("SlotListModel: setConnectionRows patches in place - no reset, no countChanged",
          "[slotmodel][satjoin][signals]") {
    SlotListModel model;
    model.setState({richSlot()});

    RowSpy spy(&model);
    int countEmissions = 0;
    QObject::connect(&model, &SlotListModel::countChanged, [&countEmissions] { ++countEmissions; });

    model.setConnectionRows({connectedRow()});

    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.removes == 0);
    REQUIRE(spy.changes == 1);
    REQUIRE(countEmissions == 0);
    REQUIRE(roleOf(model, 0, SlotListModel::SatLatencySamplesRole).toInt() == 64);
}

TEST_CASE("SlotListModel: setConnectionRows with no slots emits nothing", "[slotmodel][satjoin]") {
    SlotListModel model;
    RowSpy spy(&model);
    model.setConnectionRows({connectedRow()});
    REQUIRE(spy.changes == 0);
}

// The low-battery rule has one home, reducer::isLowBattery. A delegate that
// re-derives it from level and status drifts: it folds the charging, full AND
// wired statuses, because a pad with a cable has nothing to drain.
TEST_CASE("SlotListModel: batteryLow follows the reducer, not a delegate rule",
          "[slotmodel][battery]") {
    struct Case {
        std::uint8_t level;
        std::uint8_t status;
        bool low;
    };
    // status: 0 unknown, 1 discharging, 2 charging, 3 full, 4 wired.
    const Case cases[] = {
        {10, 1, true},   // discharging under the threshold
        {15, 1, true},   // the threshold is inclusive
        {16, 1, false},  // one over
        {80, 1, false},  //
        {10, 2, false},  // charging is never low
        {10, 3, false},  // full is never low
        {10, 4, false},  // wired has nothing to drain
        {255, 1, false}, // unknown cannot be judged
    };

    for (const Case& c : cases) {
        auto slot = plainSlot();
        slot.capabilities.batteryLevel = c.level;
        slot.capabilities.batteryStatus = c.status;
        SlotListModel model;
        model.setState({slot});
        INFO("level=" << int(c.level) << " status=" << int(c.status));
        REQUIRE(roleOf(model, 0, SlotListModel::BatteryLowRole).toBool() == c.low);
    }
}

TEST_CASE("SlotListModel: usbId names the pad's USB identity, or nothing", "[slotmodel][roles]") {
    SlotListModel model;
    m::ControllerSlot sony = plainSlot();
    sony.vendorId = 0x054C;
    sony.productId = 0x0CE6;
    model.setState({sony, plainSlot(QStringLiteral("slot-1"))});

    REQUIRE(roleOf(model, 0, SlotListModel::UsbIdRole).toString() == QStringLiteral("054c:0ce6"));
    REQUIRE(roleOf(model, 1, SlotListModel::UsbIdRole).toString().isEmpty());
}

TEST_CASE("SlotListModel: unchanged re-push emits zero dataChanged and targeted row/role diff",
          "[slotmodel][signals][d82]") {
    SlotListModel model;
    auto slotA = richSlot();
    auto slotB = plainSlot(QStringLiteral("slot-b"));
    model.setState({slotA, slotB});
    model.setConnectionRows({connectedRow()});

    RowSpy spy(&model);
    // Identical state & connection row re-pushes must stay completely silent.
    model.setState({slotA, slotB});
    model.setConnectionRows({connectedRow()});
    REQUIRE(spy.changes == 0);

    // Changing only slotA's gamepadHz emits dataChanged strictly for row 0 and GamepadHzRole.
    auto updatedA = slotA;
    updatedA.liveRates.gamepadHz = 500;
    model.setState({updatedA, slotB});
    REQUIRE(spy.changes == 1);
    REQUIRE(spy.changedTop == 0);
    REQUIRE(spy.changedBottom == 0);
    REQUIRE(spy.changedRoles.contains(SlotListModel::GamepadHzRole));
    REQUIRE_FALSE(spy.changedRoles.contains(SlotListModel::NameRole));

    // Unbound slotB never emits join-role updates when satellite rows tick.
    auto updatedRow = connectedRow();
    updatedRow.latencyOneWayMs = 7.4;
    model.setConnectionRows({updatedRow});
    REQUIRE(spy.changes == 2);
    REQUIRE(spy.changedTop == 0);
    REQUIRE(spy.changedBottom == 0);
    REQUIRE(spy.changedRoles == QList<int>{SlotListModel::SatLatencyTextRole});
}

TEST_CASE("SlotListModel: removing front slot by id preserves surviving delegate identity",
          "[slotmodel][signals][d82]") {
    SlotListModel model;
    auto slotA = plainSlot(QStringLiteral("slot-a"));
    auto slotB = plainSlot(QStringLiteral("slot-b"));
    model.setState({slotA, slotB});

    RowSpy spy(&model);
    model.setState({slotB});

    REQUIRE(spy.removes == 1);
    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.changes == 0);
    REQUIRE(spy.firstRow == 0);
    REQUIRE(spy.lastRow == 0);
    REQUIRE(model.rowCount() == 1);
    REQUIRE(roleOf(model, 0, SlotListModel::IdRole).toString() == QStringLiteral("slot-b"));

    // Prepending slotA back inserts at index 0 cleanly without overwriting slotB.
    RowSpy prependSpy(&model);
    model.setState({slotA, slotB});
    REQUIRE(prependSpy.inserts == 1);
    REQUIRE(prependSpy.removes == 0);
    REQUIRE(prependSpy.changes == 0);
    REQUIRE(prependSpy.firstRow == 0);
    REQUIRE(prependSpy.lastRow == 0);

    // Reordering moves row 1 -> 0 with zero destroy/create or dataChanged.
    RowSpy moveSpy(&model);
    model.setState({slotB, slotA});
    REQUIRE(moveSpy.moves == 1);
    REQUIRE(moveSpy.inserts == 0);
    REQUIRE(moveSpy.removes == 0);
    REQUIRE(moveSpy.changes == 0);
    REQUIRE(moveSpy.moveSource == 1);
    REQUIRE(moveSpy.moveDest == 0);
}

TEST_CASE("SlotListModel: updateLiveRates patches only rate roles on changed rows",
          "[slotmodel][rates][signals]") {
    SlotListModel model;
    const auto slotA = richSlot();
    const auto slotB = plainSlot(QStringLiteral("slot-b"));
    model.setState({slotA, slotB});

    RowSpy idleSpy(&model);
    model.updateLiveRates({slotA, slotB});
    REQUIRE(idleSpy.inserts == 0);
    REQUIRE(idleSpy.removes == 0);
    REQUIRE(idleSpy.moves == 0);
    REQUIRE(idleSpy.changes == 0);

    RowSpy tickSpy(&model);
    auto movedA = slotA;
    movedA.liveRates.gamepadHz = 500;
    movedA.liveRates.motionHz = 250;
    movedA.liveRates.directPollHz = 800;
    model.updateLiveRates({movedA, slotB});

    REQUIRE(tickSpy.inserts == 0);
    REQUIRE(tickSpy.removes == 0);
    REQUIRE(tickSpy.moves == 0);
    REQUIRE(tickSpy.changes == 1);
    REQUIRE(tickSpy.changedTop == 0);
    REQUIRE(tickSpy.changedBottom == 0);
    CHECK(tickSpy.changedRoles.contains(SlotListModel::GamepadHzRole));
    CHECK(tickSpy.changedRoles.contains(SlotListModel::MotionHzRole));
    CHECK(tickSpy.changedRoles.contains(SlotListModel::PollHzRole));
    CHECK_FALSE(tickSpy.changedRoles.contains(SlotListModel::NameRole));
    CHECK_FALSE(tickSpy.changedRoles.contains(SlotListModel::BoundRole));
    CHECK_FALSE(tickSpy.changedRoles.contains(SlotListModel::LiveRole));
    CHECK(roleOf(model, 0, SlotListModel::GamepadHzRole).toInt() == 500);
    CHECK(roleOf(model, 0, SlotListModel::MotionHzRole).toInt() == 250);
    CHECK(roleOf(model, 0, SlotListModel::PollHzRole).toInt() == 800);
}
