// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/SlotListModel.h"

#include "UI/SlotLiveStats.h"
#include "core/reducer/BatteryUi.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/SlotPathFields.h"
#include "qml/RenderTokens.h"

#include <QSet>

#include <utility>
#include <vector>

namespace dish::qml {

namespace {

constexpr std::uint8_t kBatteryLevelUnknown = 0xFF;

// Mirrors dish-android's phase strings, which are the shared vocabulary. Kept
// here rather than on the Qt-free FSM enum, which must not carry UI strings.
QString pathPhaseToken(reducer::UsbPhase phase) {
    switch (phase) {
    case reducer::UsbPhase::Routed:
        return QStringLiteral("routed");
    case reducer::UsbPhase::Claiming:
        return QStringLiteral("claiming");
    case reducer::UsbPhase::Direct:
        return QStringLiteral("direct");
    case reducer::UsbPhase::AwaitingFramework:
        return QStringLiteral("awaitingFramework");
    case reducer::UsbPhase::RestoreStuck:
        return QStringLiteral("restoreStuck");
    case reducer::UsbPhase::NeedsReplug:
        return QStringLiteral("needsReplug");
    }
    return QStringLiteral("routed"); // unreachable; total switch
}

QString directFailureToken(const std::optional<reducer::DirectClaimFailure>& failure) {
    return failure.has_value() ? tokens::directFailureToken(*failure) : QString();
}

QString dotColorToken(const models::ControllerSlot& s) {
    if (!s.boundStatus.has_value()) { return QStringLiteral("muted"); }
    return s.boundStatus->live == models::LinkState::Connected ? QStringLiteral("success")
                                                               : QStringLiteral("warning");
}

} // namespace

SlotListModel::SlotListModel(QObject* parent) : QAbstractListModel(parent) {}

int SlotListModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) { return 0; }
    return static_cast<int>(slots_.size());
}

// Null for a role this group does not answer, which is how data() walks its groups in turn.
std::optional<QVariant> SlotListModel::rateChipFor(const models::ControllerSlot& s, int role) {
    switch (role) {
    // Which rate chips render is the pure SlotLiveStats mapper's decision, not
    // the delegate's.
    case GamepadHzRole: {
        const auto chip = ui::gamepadRateChip(s.liveRates, s.usbDirect);
        return chip.hz;
    }
    case GamepadHzLiveRole: {
        const auto chip = ui::gamepadRateChip(s.liveRates, s.usbDirect);
        return chip.kind == ui::RateChipKind::Live;
    }
    case GamepadHzShownRole: {
        const auto chip = ui::gamepadRateChip(s.liveRates, s.usbDirect);
        return chip.kind != ui::RateChipKind::Hidden;
    }
    case MotionHzRole: {
        const auto chip =
            s.capabilities.hasMotion ? ui::motionRateChip(s.liveRates) : ui::RateChip{};
        return chip.hz;
    }
    case MotionHzShownRole: {
        const auto chip =
            s.capabilities.hasMotion ? ui::motionRateChip(s.liveRates) : ui::RateChip{};
        return chip.kind != ui::RateChipKind::Hidden;
    }
    case PollHzRole: {
        const auto chip = ui::pollRateChip(s.liveRates, s.usbDirect);
        return chip.hz;
    }
    case PollHzShownRole: {
        const auto chip = ui::pollRateChip(s.liveRates, s.usbDirect);
        return chip.kind != ui::RateChipKind::Hidden;
    }
    default:
        return std::nullopt;
    }
}

// The bound satellite's own row, or an empty answer when this slot has none.
std::optional<QVariant>
SlotListModel::satelliteFieldFor(const models::ControllerSlot& s,
                                 const std::vector<composer::ConnectionRow>& rows, int role) {
    const composer::ConnectionRow* row = findRowForSlot(s, rows);
    switch (role) {
    case SatIpRole:
        return row != nullptr ? QString::fromStdString(row->ip) : QString();
    case SatLinkStateRole:
        return row != nullptr ? tokens::linkStateToken(row->live) : QString();
    case SatChipRole:
        return row != nullptr ? tokens::chipToken(row->chip) : QString();
    case SatDotColorRole:
        return row != nullptr ? tokens::dotToken(row->dotColor) : QString();
    case SatGlyphRole:
        return row != nullptr ? tokens::glyphToken(row->glyph) : QString();
    case SatLatencyTextRole:
        // Same formatter and samples gate as ConnectionListModel, so the Home wire label and the
        // Connections row can never disagree.
        return row != nullptr && row->latencySamples > 0
                   ? QString::fromStdString(reducer::formatLatencyMs(row->latencyOneWayMs))
                   : QString();
    case SatLatencySamplesRole:
        return row != nullptr ? row->latencySamples : 0;
    case SatMaxControllersRole:
        return row != nullptr ? row->maxControllers : 0;
    case SatYourSlotsRole:
        return row != nullptr ? row->yourSlots : 0;
    case SatOtherSlotsRole:
        return row != nullptr ? row->otherSlots : 0;
    case SatSessionFailureRole:
        return row != nullptr ? QString::fromStdString(row->sessionFailure) : QString();
    case SatCloseReasonRole:
        return row != nullptr ? QString::fromStdString(row->closeReason) : QString();
    default:
        return std::nullopt;
    }
}

// Who the slot is and what it is bound to.
std::optional<QVariant> SlotListModel::identityFieldFor(const models::ControllerSlot& s, int role) {
    switch (role) {
    case IdRole:
        return s.id;
    case NameRole:
        return s.name;
    case BoundRole:
        return s.boundConnectionId.has_value();
    case BoundConnectionIdRole:
        return s.boundConnectionId.value_or(QString());
    case BoundLabelRole:
        return s.boundStatus.has_value() ? s.boundStatus->label : QString();
    case LiveRole:
        return s.boundStatus.has_value() && s.boundStatus->live == models::LinkState::Connected;
    case DotColorRole:
        return dotColorToken(s);
    case UsbDirectRole:
        return s.usbDirect;
    case BluetoothRole:
        return s.bluetooth;
    case RemappableRole:
        return s.remappable;
    case EmulateNameRole:
        return s.emulateName;
    case IsMoonlightBindingRole:
        return s.isMoonlightBinding;
    case BindingSlotOrdinalRole:
        return s.bindingSlotOrdinal;
    case BindingHostCapacityRole:
        return s.bindingHostCapacity;
    case RegisteringRole:
        return s.registering;
    case BindableRole:
        return s.bindable;
    default:
        return std::nullopt;
    }
}

// What the pad can do, as its descriptor and its last battery report say.
std::optional<QVariant> SlotListModel::capabilityFieldFor(const models::ControllerSlot& s,
                                                          int role) {
    switch (role) {
    case HasMotionRole:
        return s.capabilities.hasMotion;
    case HasLightbarRole:
        return s.capabilities.hasLightbar;
    case HasTouchpadRole:
        return s.capabilities.hasTouchpad;
    case HasRumbleRole:
        return s.capabilities.hasRumble;
    case HasTriggerEffectsRole:
        return s.capabilities.hasTriggerEffects;
    case HasTriggerRumbleRole:
        return s.capabilities.hasTriggerRumble;
    case HasMicRouteRole:
        return s.capabilities.hasMicRoute;
    case HasSpeakerRouteRole:
        return s.capabilities.hasSpeakerRoute;
    case HasHapticRouteRole:
        return s.capabilities.hasHapticRoute;
    case UsbIdRole:
        return tokens::usbIdToken(s.vendorId, s.productId);
    case VerifiedModelRole:
        return s.verifiedModel;
    case MicArmedRole:
        return s.micArmed;
    case MicMutedRole:
        return s.micMuted;
    case BatteryLevelRole:
        return static_cast<int>(s.capabilities.batteryLevel);
    case BatteryStatusRole:
        return static_cast<int>(s.capabilities.batteryStatus);
    case BatteryKnownRole:
        return s.capabilities.batteryLevel != kBatteryLevelUnknown;
    case BatteryLowRole: {
        const auto ui = reducer::batteryUiFromWire(static_cast<int>(s.capabilities.batteryLevel),
                                                   static_cast<int>(s.capabilities.batteryStatus));
        return ui.has_value() && reducer::isLowBattery(*ui);
    }
    default:
        return std::nullopt;
    }
}

// Which route the pad takes to the host, and how far along a switch is.
std::optional<QVariant> SlotListModel::pathFieldFor(const models::ControllerSlot& s, int role) {
    switch (role) {
    case PathPhaseRole:
        return pathPhaseToken(s.pathPhase);
    case DesiredPathRole:
        return tokens::desiredPathToken(s.desiredPath);
    case PathSupportedRole:
        return s.pathSupported;
    case ClaimInProgressRole:
        // Wider than the FSM phase: a switch is not done until the device form and its telemetry
        // settle too (Direct until the synthetic's poll rate is measured, Standard until the
        // synthetic is gone). That is what lets the spinner end on a real event rather than an
        // arbitrary timer.
        return reducer::slotPathSwitching(s.pathPhase, s.desiredPath, s.usbDirect,
                                          s.liveRates.directPollHz, s.directFailure.has_value(),
                                          s.waitingForController);
    case DirectFailureRole:
        return directFailureToken(s.directFailure);
    case WaitingForControllerRole:
        return s.waitingForController;
    default:
        return std::nullopt;
    }
}

// An INVALID QVariant means no group claimed the role, which is what
// test_slot_list_roles asserts can never happen for a role roleNames() vends.
QVariant SlotListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= slots_.size()) { return {}; }
    return roleValue(slots_.at(index.row()), connectionRows_, role);
}

QVariant SlotListModel::roleValue(const models::ControllerSlot& s,
                                  const std::vector<composer::ConnectionRow>& rows, int role) {
    if (const auto v = identityFieldFor(s, role)) { return *v; }
    if (const auto v = capabilityFieldFor(s, role)) { return *v; }
    if (const auto v = rateChipFor(s, role)) { return *v; }
    if (const auto v = pathFieldFor(s, role)) { return *v; }
    if (const auto v = satelliteFieldFor(s, rows, role)) { return *v; }
    return {};
}

// One line per role, and long for exactly that reason: the table is the QML contract, read
// against the delegates that name these fields, and a split would hide half of it.
QHash<int, QByteArray> SlotListModel::roleNames() const {
    return {
        {IdRole, "slotId"},
        {NameRole, "name"},
        {BoundRole, "bound"},
        {BoundConnectionIdRole, "boundConnectionId"},
        {BoundLabelRole, "boundLabel"},
        {LiveRole, "live"},
        {DotColorRole, "dotColor"},
        {UsbDirectRole, "usbDirect"},
        {BluetoothRole, "bluetooth"},
        {RemappableRole, "remappable"},
        {EmulateNameRole, "emulateName"},
        {RegisteringRole, "registering"},
        {BindableRole, "bindable"},
        {HasMotionRole, "hasMotion"},
        {HasLightbarRole, "hasLightbar"},
        {BatteryLevelRole, "batteryLevel"},
        {BatteryStatusRole, "batteryStatus"},
        {BatteryKnownRole, "batteryKnown"},
        {BatteryLowRole, "batteryLow"},
        {GamepadHzRole, "gamepadHz"},
        {GamepadHzLiveRole, "gamepadHzLive"},
        {GamepadHzShownRole, "gamepadHzShown"},
        {MotionHzRole, "motionHz"},
        {MotionHzShownRole, "motionHzShown"},
        {PollHzRole, "pollHz"},
        {PollHzShownRole, "pollHzShown"},
        {PathPhaseRole, "pathPhase"},
        {DesiredPathRole, "desiredPath"},
        {PathSupportedRole, "pathSupported"},
        {ClaimInProgressRole, "claimInProgress"},
        {DirectFailureRole, "directFailure"},
        {WaitingForControllerRole, "waitingForController"},
        {SatIpRole, "satIp"},
        {SatLinkStateRole, "satLinkState"},
        {SatChipRole, "satChip"},
        {SatDotColorRole, "satDotColor"},
        {SatGlyphRole, "satGlyph"},
        {SatLatencyTextRole, "satLatencyText"},
        {SatLatencySamplesRole, "satLatencySamples"},
        {HasTouchpadRole, "hasTouchpad"},
        {HasRumbleRole, "hasRumble"},
        {VerifiedModelRole, "verifiedModel"},
        {UsbIdRole, "usbId"},
        {MicArmedRole, "micArmed"},
        {MicMutedRole, "micMuted"},
        {HasTriggerEffectsRole, "hasTriggerEffects"},
        {HasTriggerRumbleRole, "hasTriggerRumble"},
        {HasMicRouteRole, "hasMicRoute"},
        {HasSpeakerRouteRole, "hasSpeakerRoute"},
        {HasHapticRouteRole, "hasHapticRoute"},
        {IsMoonlightBindingRole, "isMoonlightBinding"},
        {BindingSlotOrdinalRole, "bindingSlotOrdinal"},
        {BindingHostCapacityRole, "bindingHostCapacity"},
        {SatMaxControllersRole, "satMaxControllers"},
        {SatYourSlotsRole, "satYourSlots"},
        {SatOtherSlotsRole, "satOtherSlots"},
        {SatSessionFailureRole, "satSessionFailure"},
        {SatCloseReasonRole, "satCloseReason"},
    };
}

const QList<int>& SlotListModel::joinRoleIds() {
    static const QList<int> kJoinRoles{
        SatIpRole,        SatLinkStateRole,   SatChipRole,           SatDotColorRole,
        SatGlyphRole,     SatLatencyTextRole, SatLatencySamplesRole, SatMaxControllersRole,
        SatYourSlotsRole, SatOtherSlotsRole,  SatSessionFailureRole, SatCloseReasonRole,
    };
    return kJoinRoles;
}

const QList<int>& SlotListModel::allRoleIds() {
    static const QList<int> kRoles{
        IdRole,
        NameRole,
        BoundRole,
        BoundConnectionIdRole,
        BoundLabelRole,
        LiveRole,
        DotColorRole,
        UsbDirectRole,
        BluetoothRole,
        RemappableRole,
        EmulateNameRole,
        RegisteringRole,
        BindableRole,
        HasMotionRole,
        HasLightbarRole,
        BatteryLevelRole,
        BatteryStatusRole,
        BatteryKnownRole,
        BatteryLowRole,
        GamepadHzRole,
        GamepadHzLiveRole,
        GamepadHzShownRole,
        MotionHzRole,
        MotionHzShownRole,
        PollHzRole,
        PollHzShownRole,
        PathPhaseRole,
        DesiredPathRole,
        PathSupportedRole,
        ClaimInProgressRole,
        DirectFailureRole,
        WaitingForControllerRole,
        SatIpRole,
        SatLinkStateRole,
        SatChipRole,
        SatDotColorRole,
        SatGlyphRole,
        SatLatencyTextRole,
        SatLatencySamplesRole,
        HasTouchpadRole,
        HasRumbleRole,
        VerifiedModelRole,
        UsbIdRole,
        MicArmedRole,
        MicMutedRole,
        HasTriggerEffectsRole,
        HasTriggerRumbleRole,
        HasMicRouteRole,
        HasSpeakerRouteRole,
        HasHapticRouteRole,
        IsMoonlightBindingRole,
        BindingSlotOrdinalRole,
        BindingHostCapacityRole,
        SatMaxControllersRole,
        SatYourSlotsRole,
        SatOtherSlotsRole,
        SatSessionFailureRole,
        SatCloseReasonRole,
    };
    return kRoles;
}

void SlotListModel::setState(const QList<models::ControllerSlot>& slotList) {
    const int oldCount = static_cast<int>(slots_.size());
    const int newCount = static_cast<int>(slotList.size());

    QSet<QString> targetIds;
    targetIds.reserve(newCount);
    for (const auto& s : slotList) { targetIds.insert(s.id); }

    // 1. Remove departed slots back-to-front by stable id so unplugging a front
    // or middle pad preserves QML delegate identity and focus on survivors.
    for (int i = static_cast<int>(slots_.size()) - 1; i >= 0; --i) {
        if (!targetIds.contains(slots_.at(i).id)) {
            beginRemoveRows({}, i, i);
            slots_.removeAt(i);
            endRemoveRows();
        }
    }

    // 2. Align surviving slots and insert newly arrived slots at exact index.
    std::vector<bool> freshlyInserted(static_cast<std::size_t>(newCount), false);
    for (int i = 0; i < newCount; ++i) {
        const QString& wantedId = slotList.at(i).id;
        int foundAt = -1;
        for (int j = i; j < static_cast<int>(slots_.size()); ++j) {
            if (slots_.at(j).id == wantedId) {
                foundAt = j;
                break;
            }
        }
        if (foundAt == i) { continue; }
        if (foundAt > i) {
            beginMoveRows({}, foundAt, foundAt, {}, i);
            slots_.move(foundAt, i);
            endMoveRows();
        } else {
            beginInsertRows({}, i, i);
            slots_.insert(i, slotList.at(i));
            endInsertRows();
            freshlyInserted[static_cast<std::size_t>(i)] = true;
        }
    }

    // 3. Patch surviving rows in-place with targeted role-level dataChanged.
    for (int i = 0; i < newCount; ++i) {
        if (freshlyInserted[static_cast<std::size_t>(i)]) { continue; }
        const models::ControllerSlot& oldSlot = slots_.at(i);
        const models::ControllerSlot& newSlot = slotList.at(i);
        if (oldSlot == newSlot) { continue; }
        QList<int> changed;
        for (int role : allRoleIds()) {
            if (roleValue(oldSlot, connectionRows_, role) !=
                roleValue(newSlot, connectionRows_, role)) {
                changed.append(role);
            }
        }
        slots_[i] = newSlot;
        if (!changed.isEmpty()) { emit dataChanged(index(i), index(i), changed); }
    }

    if (oldCount != newCount) { emit countChanged(); }
}

void SlotListModel::updateLiveRates(const QList<models::ControllerSlot>& slotList) {
    static const QList<int> kRateRoles = {
        GamepadHzRole,     GamepadHzLiveRole, GamepadHzShownRole, MotionHzRole,
        MotionHzShownRole, PollHzRole,        PollHzShownRole,    ClaimInProgressRole,
    };
    const int countNow = static_cast<int>(slots_.size());
    for (int i = 0; i < countNow; ++i) {
        const models::ControllerSlot& oldSlot = slots_.at(i);
        const models::ControllerSlot* match = nullptr;
        if (i < slotList.size() && slotList.at(i).id == oldSlot.id) {
            match = &slotList.at(i);
        } else {
            for (const auto& candidate : slotList) {
                if (candidate.id == oldSlot.id) {
                    match = &candidate;
                    break;
                }
            }
        }
        if (match == nullptr || oldSlot.liveRates == match->liveRates) { continue; }
        models::ControllerSlot updated = oldSlot;
        updated.liveRates = match->liveRates;
        QList<int> changed;
        for (int role : kRateRoles) {
            if (roleValue(oldSlot, connectionRows_, role) !=
                roleValue(updated, connectionRows_, role)) {
                changed.append(role);
            }
        }
        slots_[i].liveRates = match->liveRates;
        if (!changed.isEmpty()) { emit dataChanged(index(i), index(i), changed); }
    }
}

void SlotListModel::setConnectionRows(const std::vector<composer::ConnectionRow>& rows) {
    std::vector<std::pair<int, QList<int>>> updates;
    updates.reserve(static_cast<std::size_t>(slots_.size()));
    for (int i = 0; i < slots_.size(); ++i) {
        const auto& s = slots_.at(i);
        if (!s.boundConnectionId.has_value()) { continue; }
        const composer::ConnectionRow* oldRow = findRowForSlot(s, connectionRows_);
        const composer::ConnectionRow* newRow = findRowForSlot(s, rows);
        if (oldRow == nullptr && newRow == nullptr) { continue; }
        if (oldRow != nullptr && newRow != nullptr && *oldRow == *newRow) { continue; }
        QList<int> changed;
        for (int role : joinRoleIds()) {
            if (satelliteFieldFor(s, connectionRows_, role) != satelliteFieldFor(s, rows, role)) {
                changed.append(role);
            }
        }
        if (!changed.isEmpty()) { updates.emplace_back(i, std::move(changed)); }
    }

    connectionRows_ = rows;

    for (const auto& [row, changed] : updates) {
        emit dataChanged(index(row), index(row), changed);
    }
}

const composer::ConnectionRow*
SlotListModel::findRowForSlot(const models::ControllerSlot& slot,
                              const std::vector<composer::ConnectionRow>& rows) {
    if (!slot.boundConnectionId.has_value()) { return nullptr; }
    const std::string id = slot.boundConnectionId->toStdString();
    for (const auto& row : rows) {
        if (row.id == id) { return &row; }
    }
    return nullptr;
}

} // namespace dish::qml
