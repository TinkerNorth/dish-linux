// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ControllersViewModel.h"

#include "Input/SDLGamepadBridge.h"
#include "Models/CatalogAdapters.h"
#include "app/FeatureSettings.h"
#include "composer/StreamingSlotCount.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/TouchpadModeResolve.h"
#include "core/reducer/TrackpadPickResolve.h"
#include "qml/AppSettingsMaps.h"
#include "qml/HomeCards.h"
#include "qml/RenderTokens.h"
#include "repository/DeadzoneRepository.h"
#include "source/store/AudioEnabledStore.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"
#include "source/store/SlotSwitches.h"
#include "source/store/TouchpadModeStore.h"
#include "source/store/TrackpadPickStore.h"

#include <utility>

namespace dish::qml {

ControllersViewModel::ControllersViewModel(Deps deps, QObject* parent)
    : QObject(parent), deps_(std::move(deps)), slotModel_(this), bindingModel_(this) {
    if (deps_.featureSettings != nullptr) {
        QObject::connect(deps_.featureSettings, &FeatureSettings::changed, this, [this] {
            Q_EMIT lightbarChanged();
            Q_EMIT globalFeaturesChanged();
        });
    }
    if (deps_.capture != nullptr) {
        QObject::connect(deps_.capture, &composer::CaptureModeCoordinator::rawInputCaptured, this,
                         &ControllersViewModel::rawInputCaptured);
    }
}

void ControllersViewModel::applySlotsState(const QList<models::ControllerSlot>& slotList) {
    cachedSlots_ = slotList;
    slotCount_ = static_cast<int>(slotList.size());
    const bool preferBuiltIn = deps_.isHandheldMode && deps_.isHandheldMode();
    defaultPadSlotId_ = defaultPadSlotIdFor(slotList, preferBuiltIn);
    defaultUnboundPadSlotId_ = defaultUnboundPadSlotIdFor(slotList, preferBuiltIn);
    int bound = 0;
    int unboundBindable = 0;
    for (const auto& s : slotList) {
        if (s.boundConnectionId.has_value()) {
            ++bound;
        } else if (s.bindable && !s.waitingForController) {
            ++unboundBindable;
        }
    }
    boundSlotCount_ = bound;
    unboundBindableSlotCount_ = unboundBindable;
    streamingSlotCount_ = composer::streamingSlotCount(slotList);

    if (deps_.slotTracker != nullptr) {
        for (const auto& mig : deps_.slotTracker->updateFromSlots(slotList)) {
            if (mig.bothUnbound && deps_.motionStore != nullptr && deps_.rumbleStore != nullptr &&
                deps_.micStore != nullptr && deps_.speakerStore != nullptr) {
                source::SlotSwitchStores stores{*deps_.motionStore, *deps_.rumbleStore,
                                                *deps_.micStore, *deps_.speakerStore};
                source::carrySlotSwitches(stores, mig.fromId.toStdString(), mig.toId.toStdString());
                if (deps_.featureSettings != nullptr) {
                    deps_.featureSettings->carrySlotLightbar(mig.fromId, mig.toId);
                }
            }
            if (deps_.trackpadPickStore != nullptr && deps_.setSlotTrackpadPick) {
                const auto prevPick = deps_.trackpadPickStore->pickFor(mig.fromId.toStdString());
                const auto migrated = deps_.trackpadPickStore->pickFor(mig.toId.toStdString());
                if (prevPick.has_value() && !prevPick->empty() &&
                    (!migrated.has_value() || migrated->empty())) {
                    deps_.setSlotTrackpadPick(mig.toId, *prevPick);
                }
            }
        }
    }

    slotModel_.setState(slotList);
    QList<models::ControllerSlot> boundOnly;
    boundOnly.reserve(slotList.size());
    for (const auto& s : slotList) {
        if (s.boundConnectionId.has_value()) { boundOnly.append(s); }
    }
    bindingModel_.setState(boundOnly);

    emitDeadzonesIfChanged();
    if (deps_.onCountsUpdated) { deps_.onCountsUpdated(); }
    Q_EMIT stateChanged();
}

void ControllersViewModel::applySlotRates(const QList<models::ControllerSlot>& slotList) {
    cachedSlots_ = slotList;
    slotModel_.updateLiveRates(slotList);
    QList<models::ControllerSlot> boundOnly;
    boundOnly.reserve(slotList.size());
    for (const auto& s : slotList) {
        if (s.boundConnectionId.has_value()) { boundOnly.append(s); }
    }
    bindingModel_.updateLiveRates(boundOnly);
    Q_EMIT slotRatesChanged();
}

void ControllersViewModel::applyConnectionRows(const std::vector<composer::ConnectionRow>& rows) {
    slotModel_.setConnectionRows(rows);
    bindingModel_.setConnectionRows(rows);
}

QString ControllersViewModel::micIndicator() const {
    return deps_.micIndicator ? tokens::micIndicatorToken(deps_.micIndicator())
                              : QStringLiteral("hidden");
}

QString ControllersViewModel::activeGamepadFamily() const {
    return deps_.activeGamepadFamily ? deps_.activeGamepadFamily() : QStringLiteral("xbox");
}

bool ControllersViewModel::lightbarFollowGame() const {
    return deps_.featureSettings != nullptr &&
           deps_.featureSettings->lightbarMode() == LightbarMode::FollowGame;
}

void ControllersViewModel::setLightbarFollowGame(bool followGame) {
    if (deps_.featureSettings == nullptr) { return; }
    deps_.featureSettings->setLightbarMode(followGame ? LightbarMode::FollowGame
                                                      : LightbarMode::Off);
    Q_EMIT lightbarChanged();
    Q_EMIT globalFeaturesChanged();
}

bool ControllersViewModel::globalMotionEnabled() const {
    return deps_.featureSettings == nullptr || deps_.featureSettings->motionEnabled();
}

void ControllersViewModel::setGlobalMotionEnabled(bool enabled) {
    if (deps_.featureSettings != nullptr) { deps_.featureSettings->setMotionEnabled(enabled); }
}

bool ControllersViewModel::globalRumbleEnabled() const {
    return deps_.featureSettings == nullptr || deps_.featureSettings->rumbleEnabled();
}

void ControllersViewModel::setGlobalRumbleEnabled(bool enabled) {
    if (deps_.featureSettings != nullptr) { deps_.featureSettings->setRumbleEnabled(enabled); }
}

bool ControllersViewModel::globalTouchpadEnabled() const {
    return deps_.featureSettings == nullptr || deps_.featureSettings->touchpadEnabled();
}

void ControllersViewModel::setGlobalTouchpadEnabled(bool enabled) {
    if (deps_.featureSettings != nullptr) { deps_.featureSettings->setTouchpadEnabled(enabled); }
}

QString ControllersViewModel::effectiveSlotId(const QString& slotId) const {
    if (deps_.slotTracker == nullptr) { return slotId; }
    const QList<models::ControllerSlot> slotsNow = deps_.allSlots ? deps_.allSlots() : cachedSlots_;
    return deps_.slotTracker->effectiveSlotId(slotId, slotsNow);
}

QString ControllersViewModel::resolveCurrentSlotId(const QString& slotId) const {
    if (deps_.slotTracker == nullptr) { return slotId; }
    const QList<models::ControllerSlot> slotsNow = deps_.allSlots ? deps_.allSlots() : cachedSlots_;
    return deps_.slotTracker->resolveCurrentSlotId(slotId, slotsNow);
}

const models::ControllerSlot* ControllersViewModel::slotById(const QString& slotId) const {
    for (const auto& s : cachedSlots_) {
        if (s.id == slotId) { return &s; }
    }
    return nullptr;
}

std::optional<std::pair<int, int>>
ControllersViewModel::resolveSlotVidPid(const QString& slotId) const {
    const QString eff = effectiveSlotId(slotId);
    if (const auto pad = reducer::parseDirectSlotId(eff.toStdString())) {
        return std::make_pair(pad->vendorId, pad->productId);
    }
    if (deps_.bridge != nullptr) {
        for (const auto& d : deps_.bridge->devices()) {
            if (d.id == eff) {
                if (d.vendorId == 0 || d.productId == 0) { break; }
                return std::make_pair(d.vendorId, d.productId);
            }
        }
    }
    return deps_.slotTracker != nullptr ? deps_.slotTracker->knownUsbIdentity(slotId)
                                        : std::nullopt;
}

void ControllersViewModel::emitDeadzonesIfChanged() {
    const QVariantList next = deadzoneDevices();
    if (next == lastDeadzoneDevices_) { return; }
    lastDeadzoneDevices_ = next;
    Q_EMIT deadzonesChanged();
}

void ControllersViewModel::bindSlot(const QString& slotId, const QString& connectionId) {
    if (deps_.bindSatellite) { deps_.bindSatellite(effectiveSlotId(slotId), connectionId); }
}

void ControllersViewModel::unbindSlot(const QString& slotId) {
    if (deps_.unbindSlot) { deps_.unbindSlot(effectiveSlotId(slotId)); }
}

void ControllersViewModel::setSlotPath(const QString& slotId, const QString& choice) {
    if (!deps_.setPathChoice) { return; }
    const auto vidPid = resolveSlotVidPid(slotId);
    if (!vidPid.has_value()) { return; }
    deps_.setPathChoice(vidPid->first, vidPid->second, choice);
}

void ControllersViewModel::bindMoonlight(const QString& slotId, const QString& uuid) {
    if (deps_.bindMoonlight) { deps_.bindMoonlight(effectiveSlotId(slotId), uuid); }
}

QVariantMap ControllersViewModel::slotDetail(const QString& slotId) const {
    const QString resolvedId = resolveCurrentSlotId(slotId);
    const auto* slot = resolvedId.isEmpty() ? nullptr : slotById(resolvedId);
    const SlotHardwareRoutes routes = (slot != nullptr && deps_.slotHardwareRoutes)
                                          ? deps_.slotHardwareRoutes(resolvedId)
                                          : SlotHardwareRoutes{};
    return projectSlotDetail(slot, routes);
}

QVariantMap ControllersViewModel::directOffer() const { return projectDirectOffer(cachedSlots_); }

QVariantList ControllersViewModel::carriedPads(const QString& connectionId) const {
    return projectCarriedPads(cachedSlots_, connectionId);
}

QString ControllersViewModel::touchpadRoutingFor(const QString& slotId) const {
    if (deps_.moonlightTouchReachesHost) {
        if (const auto touchReaches = deps_.moonlightTouchReachesHost(slotId)) {
            return touchpadChoiceForMoonlight(*touchReaches);
        }
    }
    return touchpadChoiceForMode(deps_.declaredTouchpadMode ? deps_.declaredTouchpadMode(slotId)
                                                            : 0U);
}

QVariantMap ControllersViewModel::bindingFeatures(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    if (slot == nullptr || !deps_.canonicalCapabilities) { return {}; }
    const QString moon =
        deps_.moonlightBoundHostFor ? deps_.moonlightBoundHostFor(slotId) : QString();
    const bool isMoon = !moon.isEmpty();
    const QString hostId = isMoon ? moon : slot->boundConnectionId.value_or(QString());
    if (hostId.isEmpty()) { return {}; }
    const QString kind = isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    const int type =
        isMoon
            ? (deps_.moonlightBindingType ? deps_.moonlightBindingType(hostId, slotId) : 0)
            : (deps_.currentTypeForConnection ? deps_.currentTypeForConnection(hostId, slotId) : 0);
    const QString path = slot->usbDirect ? QStringLiteral("direct") : QStringLiteral("standard");
    const int touchpad = touchpadRoutingFor(slotId) == QLatin1String("pad") ? 1 : 0;
    const bool micLive = slot->micArmed && !slot->micMuted;
    const auto rows = deps_.canonicalCapabilities(
        slotId, type, kind, hostId, path, motionEnabledFor(slotId), rumbleEnabledFor(slotId),
        touchpad, micEnabledFor(slotId), speakerEnabledFor(slotId));
    return activeDirections(rows, micLive);
}

QVariantList ControllersViewModel::deadzoneDevices() const {
    return deadzoneDeviceRows(deps_.bridge, deps_.deadzoneRepo, deps_.motionStore);
}

void ControllersViewModel::setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat) {
    const input::deadzone::Deadzones dz{static_cast<std::int16_t>(stickFlat),
                                        static_cast<std::uint8_t>(triggerFlat)};
    if (deps_.deadzoneRepo != nullptr) { deps_.deadzoneRepo->setDeadzones(deviceId, dz); }
    if (deps_.applyDeadzones) { deps_.applyDeadzones(deviceId, dz); }
    emitDeadzonesIfChanged();
}

void ControllersViewModel::setMotionEnabled(const QString& deviceId, bool enabled) {
    if (deps_.motionStore != nullptr) {
        deps_.motionStore->setEnabled(effectiveSlotId(deviceId).toStdString(), enabled);
    }
    emitDeadzonesIfChanged();
}

QVariantMap ControllersViewModel::slotRemap(const QString& slotId) const {
    if (!deps_.remapFor) { return {}; }
    const auto vidPid = resolveSlotVidPid(slotId);
    if (!vidPid.has_value()) { return {}; }
    return projectSlotRemap(deps_.remapFor(vidPid->first, vidPid->second));
}

void ControllersViewModel::assignSlotInput(const QString& slotId, const QString& target, int kind,
                                           int index) {
    if (!deps_.remapFor || !deps_.setJoystickRemap) { return; }
    const auto vidPid = resolveSlotVidPid(slotId);
    const auto tgt = parseRemapTarget(target);
    if (!vidPid.has_value() || !tgt.has_value()) { return; }
    const input::JoystickRemap next =
        input::withAssignment(deps_.remapFor(vidPid->first, vidPid->second), *tgt, kind, index);
    deps_.setJoystickRemap(vidPid->first, vidPid->second, next);
}

void ControllersViewModel::setSlotInvert(const QString& slotId, const QString& which, bool on) {
    if (!deps_.remapFor || !deps_.setJoystickRemap) { return; }
    const auto vidPid = resolveSlotVidPid(slotId);
    if (!vidPid.has_value()) { return; }
    std::optional<input::InvertTarget> inv;
    if (which == QLatin1String("leftY")) {
        inv = input::InvertTarget::LeftY;
    } else if (which == QLatin1String("rightY")) {
        inv = input::InvertTarget::RightY;
    }
    if (!inv.has_value()) { return; }
    const input::JoystickRemap next =
        input::withInvert(deps_.remapFor(vidPid->first, vidPid->second), *inv, on);
    deps_.setJoystickRemap(vidPid->first, vidPid->second, next);
}

void ControllersViewModel::resetSlotRemap(const QString& slotId) {
    if (!deps_.clearJoystickRemap) { return; }
    const auto vidPid = resolveSlotVidPid(slotId);
    if (!vidPid.has_value()) { return; }
    deps_.clearJoystickRemap(vidPid->first, vidPid->second);
}

void ControllersViewModel::startInputCapture(const QString& slotId) {
    if (deps_.capture != nullptr) { deps_.capture->startInputCapture(slotId); }
}

void ControllersViewModel::stopInputCapture() {
    if (deps_.capture != nullptr) { deps_.capture->stopInputCapture(); }
}

QString ControllersViewModel::touchpadModeFor(const QString& connectionId) const {
    const auto pick = deps_.touchpadModeStore != nullptr
                          ? deps_.touchpadModeStore->modeFor(connectionId.toStdString())
                          : std::nullopt;
    const bool hostAdvertisesMouse =
        deps_.catalogHostFeatures &&
        reducer::hostAdvertisesMouseControl(deps_.catalogHostFeatures(connectionId));
    return touchpadChoiceForPick(pick, reducer::mouseModeAvailable(hostAdvertisesMouse));
}

void ControllersViewModel::setTouchpadMode(const QString& connectionId, const QString& mode) {
    if (connectionId.isEmpty() || deps_.touchpadModeStore == nullptr) { return; }
    const auto pick = touchpadPickForChoice(mode);
    if (!pick.has_value()) { return; }
    deps_.touchpadModeStore->setMode(connectionId.toStdString(), *pick);
}

QString ControllersViewModel::steamTrackpadsFor(const QString& slotId) const {
    return deps_.steamTrackpadsFor
               ? steamTrackpadsToken(deps_.steamTrackpadsFor(effectiveSlotId(slotId)))
               : QStringLiteral("none");
}

QString ControllersViewModel::trackpadPickFor(const QString& slotId) const {
    return deps_.trackpadPickFor ? trackpadPickToken(deps_.trackpadPickFor(effectiveSlotId(slotId)))
                                 : QStringLiteral("stick");
}

QStringList ControllersViewModel::trackpadPickChoicesFor(const QString& slotId) const {
    if (!deps_.steamTrackpadsFor) { return {}; }
    const QString eff = effectiveSlotId(slotId);
    const QString connId = deps_.boundHubHostFor ? deps_.boundHubHostFor(eff) : QString();
    const bool hostAdvertisesMouse =
        deps_.catalogHostFeatures &&
        reducer::hostAdvertisesMouseControl(deps_.catalogHostFeatures(connId));
    return trackpadPickTokens(reducer::offeredTrackpadPicks(
        deps_.steamTrackpadsFor(eff), reducer::mouseModeAvailable(hostAdvertisesMouse)));
}

void ControllersViewModel::setTrackpadPick(const QString& slotId, const QString& pick) {
    if (slotId.isEmpty() || !deps_.setSlotTrackpadPick) { return; }
    deps_.setSlotTrackpadPick(effectiveSlotId(slotId), pick.toStdString());
}

bool ControllersViewModel::motionEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty() || deps_.motionStore == nullptr) {
        return source::MotionEnabledStore::kDefaultEnabled;
    }
    return deps_.motionStore->isEnabled(effectiveSlotId(slotId).toStdString());
}

bool ControllersViewModel::rumbleEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty() || deps_.rumbleStore == nullptr) {
        return source::RumbleEnabledStore::kDefaultEnabled;
    }
    return deps_.rumbleStore->isEnabled(effectiveSlotId(slotId));
}

void ControllersViewModel::setRumbleEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty() || deps_.rumbleStore == nullptr) { return; }
    deps_.rumbleStore->setEnabled(effectiveSlotId(slotId), on);
}

bool ControllersViewModel::lightbarEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty() || deps_.featureSettings == nullptr) { return true; }
    return deps_.featureSettings->slotLightbarFollowGame(effectiveSlotId(slotId));
}

void ControllersViewModel::setLightbarEnabled(const QString& slotId, bool followGame) {
    if (slotId.isEmpty() || deps_.featureSettings == nullptr) { return; }
    deps_.featureSettings->setSlotLightbarFollowGame(effectiveSlotId(slotId), followGame);
}

bool ControllersViewModel::micEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty() || deps_.micStore == nullptr) {
        return source::MicEnabledStore::kDefaultEnabled;
    }
    return deps_.micStore->isEnabled(effectiveSlotId(slotId).toStdString());
}

void ControllersViewModel::setMicEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty() || deps_.micStore == nullptr) { return; }
    deps_.micStore->setEnabled(effectiveSlotId(slotId).toStdString(), on);
}

bool ControllersViewModel::speakerEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty() || deps_.speakerStore == nullptr) {
        return source::SpeakerEnabledStore::kDefaultEnabled;
    }
    return deps_.speakerStore->isEnabled(effectiveSlotId(slotId).toStdString());
}

void ControllersViewModel::setSpeakerEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty() || deps_.speakerStore == nullptr) { return; }
    deps_.speakerStore->setEnabled(effectiveSlotId(slotId).toStdString(), on);
}

void ControllersViewModel::toggleSlotMicMute(const QString& slotId) {
    if (slotId.isEmpty() || !deps_.toggleSlotMicMute) { return; }
    deps_.toggleSlotMicMute(effectiveSlotId(slotId));
}

void ControllersViewModel::toggleAllMics() {
    if (deps_.toggleAllMics) { deps_.toggleAllMics(); }
}

} // namespace dish::qml
