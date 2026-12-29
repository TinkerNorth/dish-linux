// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/BindingSetupViewModel.h"

#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightSessionUi.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/LinuxPlatformPolicy.h"
#include "core/reducer/SlotIdentity.h"
#include "qml/CapabilityMaps.h"
#include "qml/ConnectionMaps.h"
#include "source/system/DesktopSettingsLauncher.h"
#include "source/system/UdevRuleProbe.h"

#include <algorithm>
#include <utility>

namespace dish::qml {

BindingSetupViewModel::BindingSetupViewModel(Deps deps, QObject* parent)
    : QObject(parent), deps_(std::move(deps)) {
    if (deps_.bluetoothRadio != nullptr) {
        QObject::connect(deps_.bluetoothRadio, &source::system::IBluetoothRadioSource::stateChanged,
                         this, &BindingSetupViewModel::bluetoothChanged);
    }
    udevRuleInstalled_ = probeUdevRuleInstalled();
}

bool BindingSetupViewModel::runningInFlatpak() const {
    return deps_.runningInFlatpak && deps_.runningInFlatpak();
}

bool BindingSetupViewModel::probeUdevRuleInstalled() const {
    if (!reducer::shouldProbeHostUdevPaths(runningInFlatpak())) { return false; }
    if (udevRuleProbeForTest_) { return udevRuleProbeForTest_(); }
    return source::system::isHidrawUdevRuleInstalled();
}

QString BindingSetupViewModel::effectiveId(const QString& slotId) const {
    return deps_.effectiveSlotId ? deps_.effectiveSlotId(slotId) : slotId;
}

bool BindingSetupViewModel::emulateLoading() const {
    if (!deps_.catalogState) { return false; }
    const auto s = deps_.catalogState();
    return s.isLoading() && !s.hasData();
}

QString BindingSetupViewModel::emulateError() const {
    if (!deps_.catalogState) { return {}; }
    const auto s = deps_.catalogState();
    if (!s.isError() || !s.error.has_value()) { return {}; }
    switch (*s.error) {
    case source::CatalogError::Unreachable:
        return tr("Couldn’t reach the satellite to load controller types.");
    case source::CatalogError::ServerError:
        return tr("The satellite couldn’t provide controller types right now.");
    case source::CatalogError::Malformed:
        return tr("The satellite sent an unreadable controller-type list.");
    }
    return {};
}

bool BindingSetupViewModel::emulateStale() const {
    return deps_.catalogState && deps_.catalogState().stale;
}

bool BindingSetupViewModel::bluetoothPresent() const {
    return deps_.bluetoothRadio != nullptr && deps_.bluetoothRadio->present();
}

bool BindingSetupViewModel::bluetoothEnabled() const {
    return deps_.bluetoothRadio != nullptr && deps_.bluetoothRadio->enabled();
}

void BindingSetupViewModel::refreshEmulateForHost(const QString& connectionId, bool force) {
    if (deps_.refreshCatalogForConnection) {
        deps_.refreshCatalogForConnection(connectionId, force);
    }
}

QVariantList BindingSetupViewModel::emulateTypesForHost(const QString& connectionId) const {
    if (!deps_.pickableTypesForConnection) { return {}; }
    return projectPickableTypeRows(deps_.pickableTypesForConnection(connectionId));
}

int BindingSetupViewModel::emulateCurrentTypeForHost(const QString& connectionId,
                                                     const QString& slotId) const {
    return deps_.currentTypeForConnection
               ? deps_.currentTypeForConnection(connectionId, effectiveId(slotId))
               : -1;
}

bool BindingSetupViewModel::hasRememberedTypeForHost(const QString& connectionId,
                                                     const QString& slotId) const {
    return deps_.hasRememberedTypeForConnection &&
           deps_.hasRememberedTypeForConnection(connectionId, effectiveId(slotId));
}

int BindingSetupViewModel::moonlightResolvedType(const QString& slotId, int candidateType) const {
    bool hasMotion = false;
    const QString eff = effectiveId(slotId);
    if (deps_.slotById) {
        if (const auto* slot = deps_.slotById(eff)) { hasMotion = slot->capabilities.hasMotion; }
    }
    return moonlight::resolveControllerType(candidateType, hasMotion);
}

QString BindingSetupViewModel::moonlightBoundHost(const QString& slotId) const {
    return deps_.moonlightBoundHostFor ? deps_.moonlightBoundHostFor(effectiveId(slotId))
                                       : QString();
}

int BindingSetupViewModel::moonlightBindingType(const QString& hostId,
                                                const QString& slotId) const {
    return deps_.moonlightBindingType ? deps_.moonlightBindingType(hostId, effectiveId(slotId))
                                      : repository::kMoonlightControllerTypeAuto;
}

QVariantList BindingSetupViewModel::solveCapabilities(const QString& slotId, int type,
                                                      const QString& hostKind,
                                                      const QString& hostId,
                                                      const QString& desiredPath, bool motionOn,
                                                      bool rumbleOn, int touchpadMode, bool micOn,
                                                      bool speakerOn, bool canonical) const {
    const QString eff = effectiveId(slotId);
    CapabilitySolveContext ctx;
    ctx.slot = deps_.slotById ? deps_.slotById(eff) : nullptr;
    if (deps_.slotHardwareRoutes && ctx.slot != nullptr) {
        ctx.hwRoutes = deps_.slotHardwareRoutes(eff);
    }
    ctx.globalMotionOn = !deps_.globalMotionEnabled || deps_.globalMotionEnabled();
    ctx.globalRumbleOn = !deps_.globalRumbleEnabled || deps_.globalRumbleEnabled();
    ctx.globalTouchpadOn = !deps_.globalTouchpadEnabled || deps_.globalTouchpadEnabled();
    ctx.globalLightbarOn = !deps_.globalLightbarFollowGame || deps_.globalLightbarFollowGame();
    ctx.userLightbarOn = !deps_.lightbarEnabledFor || deps_.lightbarEnabledFor(eff);
    ctx.hostKind = hostKind;
    ctx.hostId = hostId;
    ctx.desiredPath = desiredPath;
    ctx.type = type;
    ctx.motionOn = motionOn;
    ctx.rumbleOn = rumbleOn;
    ctx.touchpadMode = touchpadMode;
    ctx.micOn = micOn;
    ctx.speakerOn = speakerOn;
    ctx.hostCatalogResolved = deps_.hasCatalogFor && deps_.hasCatalogFor(hostId);
    if (ctx.hostCatalogResolved && deps_.catalogHostFeatures) {
        ctx.hostFeatures = deps_.catalogHostFeatures(hostId);
    }
    if (deps_.hostControllerAudioFor) { ctx.hostAudio = deps_.hostControllerAudioFor(hostId); }
    if (deps_.catalogTypeFor) { ctx.catalogType = deps_.catalogTypeFor(hostId, type); }
    return projectCapabilityRows(ctx, canonical);
}

QVariantList BindingSetupViewModel::capabilityForCandidate(
    const QString& slotId, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    return solveCapabilities(slotId, type, hostKind, hostId, desiredPath, motionOn, rumbleOn,
                             touchpadMode, micOn, speakerOn, /*canonical=*/false);
}

QVariantList BindingSetupViewModel::canonicalCapabilitiesForCandidate(
    const QString& slotId, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    return solveCapabilities(slotId, type, hostKind, hostId, desiredPath, motionOn, rumbleOn,
                             touchpadMode, micOn, speakerOn, /*canonical=*/true);
}

int BindingSetupViewModel::hostBoundSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty() || !deps_.allSlots) { return 0; }
    int count = 0;
    for (const auto& s : deps_.allSlots()) {
        if (s.boundConnectionId.has_value() && *s.boundConnectionId == connectionId) { ++count; }
    }
    return count;
}

int BindingSetupViewModel::hostSlotCapacityFor(const QString& connectionId) const {
    if (deps_.hostSlotCapacityFor) { return deps_.hostSlotCapacityFor(connectionId); }
    return kDefaultSatelliteSlotCapacity;
}

QString BindingSetupViewModel::displacedSlotName(const QString& connectionId) const {
    if (!deps_.allSlots) { return {}; }
    const int capacity = hostSlotCapacityFor(connectionId);
    if (hostBoundSlotCount(connectionId) < capacity) { return {}; }
    for (const auto& s : deps_.allSlots()) {
        if (s.boundConnectionId.has_value() && *s.boundConnectionId == connectionId) {
            return s.name;
        }
    }
    return {};
}

QString BindingSetupViewModel::resolveSlotIdForBind(const QString& slotId) const {
    return deps_.resolveSlotIdForBind ? deps_.resolveSlotIdForBind(slotId) : slotId;
}

QVariantMap BindingSetupViewModel::smartBindingDefault(const QString& slotId) const {
    QVariantMap out;
    out[QStringLiteral("hasSelection")] = false;
    const QString eff = deps_.resolveCurrentSlotId ? deps_.resolveCurrentSlotId(slotId) : slotId;
    if (eff.isEmpty()) { return out; }

    std::vector<reducer::DestinationCandidate> candidates;
    if (deps_.connectionRows) {
        for (const auto& link : deps_.connectionRows()) {
            const bool online = reducer::isLiveLink(link.live);
            const int openSlots =
                std::max(0, link.maxControllers - link.yourSlots - link.otherSlots);
            candidates.push_back(
                reducer::DestinationCandidate{link.id, false, true, online, openSlots});
        }
    }
    if (deps_.moonlightRows) {
        for (const auto& row : deps_.moonlightRows()) {
            const int openSlots =
                std::max(0, kMoonlightSlotCapacity - hostBoundSlotCount(row.uuid));
            const bool online =
                row.paired && row.discovered && row.phase != moonlight::HostPhase::Failed;
            candidates.push_back(reducer::DestinationCandidate{row.uuid.toStdString(), true,
                                                               row.paired, online, openSlots});
        }
    }

    const auto picked = reducer::pickSmartPreselectedDestination(candidates);
    if (!picked.has_value()) { return out; }

    const QString hostId = QString::fromStdString(picked->id);
    const QString hostKind =
        picked->isMoonlight ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    int pickedType = -1;
    if (picked->isMoonlight) {
        pickedType = moonlightBindingType(hostId, eff);
    } else {
        pickedType = emulateCurrentTypeForHost(hostId, eff);
        if (pickedType < 0) {
            const QVariantList types = emulateTypesForHost(hostId);
            if (!types.isEmpty()) {
                pickedType = types.first().toMap().value(QStringLiteral("type"), -1).toInt();
            }
        }
    }

    out[QStringLiteral("hasSelection")] = true;
    out[QStringLiteral("hostId")] = hostId;
    out[QStringLiteral("hostKind")] = hostKind;
    out[QStringLiteral("type")] = pickedType;
    return out;
}

bool BindingSetupViewModel::isVerifiedModel(const QString& slotId) const {
    const auto* slot = deps_.slotById ? deps_.slotById(effectiveId(slotId)) : nullptr;
    return slot != nullptr && slot->verifiedModel;
}

void BindingSetupViewModel::refreshBluetoothState() {
    if (deps_.bluetoothRadio != nullptr) { deps_.bluetoothRadio->refresh(); }
}

void BindingSetupViewModel::openBluetoothSettings() {
    if (reducer::resolveBluetoothSettingsRoute(runningInFlatpak()) ==
        reducer::BluetoothSettingsRoute::FlatpakManualGuidance) {
        Q_EMIT errorMessage(tr("Flatpak apps cannot open system Bluetooth settings directly. "
                               "Open your desktop Bluetooth settings to turn Bluetooth on."));
        return;
    }
    if (!source::system::openSystemBluetoothSettings()) {
        Q_EMIT errorMessage(tr("Open your desktop Bluetooth settings to turn Bluetooth on."));
    }
}

void BindingSetupViewModel::refreshUdevRuleState() {
    const bool installed = probeUdevRuleInstalled();
    if (installed == udevRuleInstalled_) { return; }
    udevRuleInstalled_ = installed;
    Q_EMIT udevRuleInstalledChanged();
}

} // namespace dish::qml
