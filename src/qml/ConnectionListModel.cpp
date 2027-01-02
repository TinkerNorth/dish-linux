// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ConnectionListModel.h"

#include "core/reducer/ConnectionRows.h"
#include "core/reducer/LatencyWindow.h"
#include "qml/RenderTokens.h"

#include <unordered_set>
#include <utility>
#include <vector>

namespace dish::qml {

namespace {

namespace rd = dish::reducer;
using tokens::chipToken;
using tokens::compatToken;
using tokens::dotToken;
using tokens::glyphToken;
using tokens::hostBackendToken;
using tokens::linkStateToken;
using tokens::satelliteTrustToken;
using tokens::tierToken;

} // namespace

ConnectionListModel::ConnectionListModel(QObject* parent) : QAbstractListModel(parent) {}

int ConnectionListModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) { return 0; }
    return static_cast<int>(rows_.size());
}

QVariant ConnectionListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }
    return rowValue(rows_.at(static_cast<std::size_t>(index.row())), role);
}

QVariant ConnectionListModel::rowValue(const composer::ConnectionRow& r, int role) {
    switch (role) {
    case IdRole:
        return QString::fromStdString(r.id);
    case LabelRole:
        return QString::fromStdString(r.label);
    case IpRole:
        return QString::fromStdString(r.ip);
    case UdpPortRole:
        return r.udpPort;
    case LinkStateRole:
        return linkStateToken(r.live);
    case TrustRole:
        return satelliteTrustToken(r.trust);
    case ChipRole:
        return chipToken(r.chip);
    case DotColorRole:
        return dotToken(r.dotColor);
    case GlyphRole:
        return glyphToken(r.glyph);
    case BoundSlotIdRole:
        return QString::fromStdString(r.boundSlotId);
    case LiveLinkRole:
        return rd::isLiveLink(r.live);
    case LatencyTextRole:
        // Empty until the window has samples — never a fabricated "~0.0 ms".
        return r.latencySamples > 0 ? QString::fromStdString(rd::formatLatencyMs(r.latencyOneWayMs))
                                    : QString();
    case LatencySamplesRole:
        return r.latencySamples;
    case TierRole:
        return tierToken(r.tier);
    case CompatRole:
        return compatToken(r.compat);
    case MaxControllersRole:
        return r.maxControllers;
    case YourSlotsRole:
        return r.yourSlots;
    case OtherSlotsRole:
        return r.otherSlots;
    case MouseControlStateRole:
        return QString::fromStdString(r.mouseControlState);
    case PointerRefusedRole:
        return r.pointerRefused;
    case SessionFailureRole:
        return QString::fromStdString(r.sessionFailure);
    case CloseReasonRole:
        return QString::fromStdString(r.closeReason);
    case RetryCountdownSecRole:
        return r.retryCountdownSec;
    case SettledProtocolRole:
        return r.settledProtocolVersion;
    case ServerVersionRole:
        return QString::fromStdString(r.serverVersion);
    case BackendIdRole:
        return QString::fromStdString(r.backendId);
    case HostBackendRole:
        return hostBackendToken(r.hostBackend);
    case BackendAvailableRole:
        return r.backendAvailable;
    case HapticAudioAvailableRole:
        return r.hapticAudioAvailable;
    default:
        return {};
    }
}

QHash<int, QByteArray> ConnectionListModel::roleNames() const {
    return {
        {IdRole, "connectionId"},
        {LabelRole, "label"},
        {IpRole, "ip"},
        {UdpPortRole, "udpPort"},
        {LinkStateRole, "linkState"},
        {TrustRole, "trust"},
        {ChipRole, "chip"},
        {DotColorRole, "dotColor"},
        {GlyphRole, "glyph"},
        {BoundSlotIdRole, "boundSlotId"},
        {LiveLinkRole, "liveLink"},
        {LatencyTextRole, "latencyText"},
        {LatencySamplesRole, "latencySamples"},
        {TierRole, "tier"},
        {CompatRole, "compat"},
        {MaxControllersRole, "maxControllers"},
        {YourSlotsRole, "yourSlots"},
        {OtherSlotsRole, "otherSlots"},
        {MouseControlStateRole, "mouseControlState"},
        {PointerRefusedRole, "pointerRefused"},
        {SessionFailureRole, "sessionFailure"},
        {CloseReasonRole, "closeReason"},
        {RetryCountdownSecRole, "retryCountdownSec"},
        {SettledProtocolRole, "settledProtocolVersion"},
        {ServerVersionRole, "serverVersion"},
        {BackendIdRole, "backendId"},
        {HostBackendRole, "hostBackend"},
        {BackendAvailableRole, "backendAvailable"},
        {HapticAudioAvailableRole, "hapticAudioAvailable"},
    };
}

const QList<int>& ConnectionListModel::allRoleIds() {
    static const QList<int> kRoles{
        IdRole,
        LabelRole,
        IpRole,
        UdpPortRole,
        LinkStateRole,
        TrustRole,
        ChipRole,
        DotColorRole,
        GlyphRole,
        BoundSlotIdRole,
        LiveLinkRole,
        LatencyTextRole,
        LatencySamplesRole,
        TierRole,
        CompatRole,
        MaxControllersRole,
        YourSlotsRole,
        OtherSlotsRole,
        MouseControlStateRole,
        PointerRefusedRole,
        SessionFailureRole,
        CloseReasonRole,
        RetryCountdownSecRole,
        SettledProtocolRole,
        ServerVersionRole,
        BackendIdRole,
        HostBackendRole,
        BackendAvailableRole,
        HapticAudioAvailableRole,
    };
    return kRoles;
}

QString ConnectionListModel::latencyTextFor(const QString& connectionId) const {
    const auto id = connectionId.toStdString();
    for (const auto& row : rows_) {
        if (row.id == id) { return rowValue(row, LatencyTextRole).toString(); }
    }
    return {};
}

bool ConnectionListModel::setRows(const std::vector<composer::ConnectionRow>& rows) {
    const int oldCount = static_cast<int>(rows_.size());
    const int newCount = static_cast<int>(rows.size());

    std::unordered_set<std::string> targetIds;
    targetIds.reserve(rows.size());
    for (const auto& r : rows) { targetIds.insert(r.id); }

    bool structureMoved = false;

    // 1. Remove departed rows back-to-front by stable id so surviving delegates
    // keep their instance and focus across middle or front removals.
    for (int i = static_cast<int>(rows_.size()) - 1; i >= 0; --i) {
        const auto idx = static_cast<std::size_t>(i);
        if (targetIds.count(rows_[idx].id) == 0) {
            beginRemoveRows({}, i, i);
            rows_.erase(rows_.begin() + i);
            endRemoveRows();
            structureMoved = true;
        }
    }

    // 2. Align surviving rows and insert new rows at their exact target index.
    std::vector<bool> freshlyInserted(rows.size(), false);
    for (int i = 0; i < newCount; ++i) {
        const auto targetIdx = static_cast<std::size_t>(i);
        const std::string& wantedId = rows[targetIdx].id;
        int foundAt = -1;
        for (int j = i; j < static_cast<int>(rows_.size()); ++j) {
            if (rows_[static_cast<std::size_t>(j)].id == wantedId) {
                foundAt = j;
                break;
            }
        }
        if (foundAt == i) { continue; }
        if (foundAt > i) {
            beginMoveRows({}, foundAt, foundAt, {}, i);
            composer::ConnectionRow moved = std::move(rows_[static_cast<std::size_t>(foundAt)]);
            rows_.erase(rows_.begin() + foundAt);
            rows_.insert(rows_.begin() + i, std::move(moved));
            endMoveRows();
            structureMoved = true;
        } else {
            beginInsertRows({}, i, i);
            rows_.insert(rows_.begin() + i, rows[targetIdx]);
            endInsertRows();
            freshlyInserted[targetIdx] = true;
            structureMoved = true;
        }
    }

    // 3. Patch surviving rows with targeted role-level dataChanged.
    bool latencyMoved = false;
    bool factsChanged = false;
    for (int i = 0; i < newCount; ++i) {
        const auto idx = static_cast<std::size_t>(i);
        if (freshlyInserted[idx] || rows_[idx] == rows[idx]) { continue; }
        QList<int> changed;
        for (int role : allRoleIds()) {
            if (rowValue(rows_[idx], role) != rowValue(rows[idx], role)) { changed.append(role); }
        }
        rows_[idx] = rows[idx];
        if (!changed.isEmpty()) {
            emit dataChanged(index(i), index(i), changed);
            for (const int role : std::as_const(changed)) {
                if (role == LatencyTextRole || role == LatencySamplesRole) {
                    latencyMoved = true;
                } else {
                    factsChanged = true;
                }
            }
        }
    }

    if (oldCount != newCount) { emit countChanged(); }
    if (structureMoved || factsChanged) { emit nonLatencyChanged(); }
    if (latencyMoved) { emit latencyChanged(); }
    return structureMoved || factsChanged || latencyMoved;
}

} // namespace dish::qml
