// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ControllerCardMaps.h"

#include "Models/CatalogAdapters.h"
#include "core/reducer/CarriedPads.h"
#include "core/reducer/HostBuiltInPad.h"
#include "qml/RenderTokens.h"

#include <map>
#include <vector>

namespace dish::qml {

namespace {

QVariantMap triggerSourceToMap(const input::TriggerSource& src) {
    QVariantMap m;
    m[QStringLiteral("kind")] = src.kind == input::TriggerSourceKind::Button
                                    ? QStringLiteral("button")
                                    : QStringLiteral("axis");
    m[QStringLiteral("index")] = src.index;
    return m;
}

} // namespace

QString defaultPadSlotIdFor(const QList<models::ControllerSlot>& slotList, bool preferBuiltIn) {
    std::vector<const models::ControllerSlot*> candidates;
    std::vector<bool> hostBuiltIn;
    for (const auto& s : slotList) {
        if (!s.bindable) { continue; }
        candidates.push_back(&s);
        hostBuiltIn.push_back(s.hostBuiltIn);
    }
    const int index = reducer::defaultPadIndex(hostBuiltIn, preferBuiltIn);
    return index < 0 ? QString() : candidates[static_cast<std::size_t>(index)]->id;
}

QString defaultUnboundPadSlotIdFor(const QList<models::ControllerSlot>& slotList,
                                   bool preferBuiltIn) {
    std::vector<const models::ControllerSlot*> candidates;
    std::vector<bool> hostBuiltIn;
    for (const auto& s : slotList) {
        if (!s.bindable || s.waitingForController || s.boundConnectionId.has_value()) { continue; }
        candidates.push_back(&s);
        hostBuiltIn.push_back(s.hostBuiltIn);
    }
    const int index = reducer::defaultPadIndex(hostBuiltIn, preferBuiltIn);
    return index < 0 ? QString() : candidates[static_cast<std::size_t>(index)]->id;
}

QVariantMap projectSlotDetail(const models::ControllerSlot* slot,
                              const SlotHardwareRoutes& routes) {
    QVariantMap out;
    if (slot == nullptr) {
        out[QStringLiteral("exists")] = false;
        return out;
    }
    out[QStringLiteral("exists")] = true;
    out[QStringLiteral("slotId")] = slot->id;
    out[QStringLiteral("name")] = slot->name;
    out[QStringLiteral("bound")] = slot->boundConnectionId.has_value();
    out[QStringLiteral("streaming")] = slot->streaming();
    out[QStringLiteral("bindingFailure")] = tokens::bindingFailureToken(slot->bindingResult);
    out[QStringLiteral("boundConnectionId")] = slot->boundConnectionId.value_or(QString());
    out[QStringLiteral("boundLabel")] =
        slot->boundStatus.has_value() ? slot->boundStatus->label : QString();
    out[QStringLiteral("emulateName")] = slot->emulateName;
    out[QStringLiteral("usbDirect")] = slot->usbDirect;
    out[QStringLiteral("bluetooth")] = slot->bluetooth;
    out[QStringLiteral("remappable")] = slot->remappable;
    out[QStringLiteral("bindable")] = slot->bindable;
    out[QStringLiteral("pathSupported")] = slot->pathSupported;
    out[QStringLiteral("desiredPath")] = slot->desiredPath == reducer::PathChoice::Direct
                                             ? QStringLiteral("direct")
                                             : QStringLiteral("standard");
    out[QStringLiteral("directFailure")] = slot->directFailure.has_value()
                                               ? tokens::directFailureToken(*slot->directFailure)
                                               : QString();
    out[QStringLiteral("verifiedModel")] = slot->verifiedModel;
    out[QStringLiteral("hasMotion")] = slot->capabilities.hasMotion;
    out[QStringLiteral("hasRumble")] = slot->capabilities.hasRumble;
    out[QStringLiteral("hasTouchpad")] = slot->capabilities.hasTouchpad;
    out[QStringLiteral("hasLightbar")] = slot->capabilities.hasLightbar;
    out[QStringLiteral("hasTriggerEffects")] = routes.hw.hasTriggerEffects;
    out[QStringLiteral("hasTriggerRumble")] = routes.hw.hasTriggerRumble;
    out[QStringLiteral("hasExtendedButtons")] = routes.hw.hasExtendedButtons;
    out[QStringLiteral("hasMicRoute")] = routes.hasMicRoute;
    out[QStringLiteral("hasSpeakerRoute")] = routes.hasSpeakerRoute;
    out[QStringLiteral("hasHapticRoute")] = routes.hasHapticRoute;
    out[QStringLiteral("micArmed")] = slot->micArmed;
    out[QStringLiteral("micMuted")] = slot->micMuted;
    out[QStringLiteral("batteryLevel")] = static_cast<int>(slot->capabilities.batteryLevel);
    out[QStringLiteral("batteryStatus")] = static_cast<int>(slot->capabilities.batteryStatus);
    out[QStringLiteral("gamepadHz")] = slot->liveRates.gamepadHz;
    out[QStringLiteral("motionHz")] = slot->liveRates.motionHz;
    out[QStringLiteral("pollHz")] = slot->liveRates.directPollHz;
    return out;
}

QVariantMap projectDirectOffer(const QList<models::ControllerSlot>& slotList) {
    QVariantMap out;
    for (const auto& s : slotList) {
        if (!s.pathSupported) { continue; }
        if (s.directFailure.has_value()) {
            out[QStringLiteral("slotId")] = s.id;
            out[QStringLiteral("name")] = s.name;
            out[QStringLiteral("failure")] = tokens::directFailureToken(*s.directFailure);
            return out;
        }
    }
    for (const auto& s : slotList) {
        if (!s.pathSupported) { continue; }
        if (s.desiredPath != reducer::PathChoice::Direct) {
            out[QStringLiteral("slotId")] = s.id;
            out[QStringLiteral("name")] = s.name;
            out[QStringLiteral("failure")] = QString();
            return out;
        }
    }
    return out;
}

QVariantList projectCarriedPads(const QList<models::ControllerSlot>& slotList,
                                const QString& connectionId) {
    QVariantList out;
    for (const auto& pad : reducer::carriedPads(slotList, connectionId)) {
        QVariantMap row;
        row[QStringLiteral("slotId")] = pad.slotId;
        row[QStringLiteral("name")] = pad.name;
        row[QStringLiteral("emulateName")] = pad.emulateName;
        out.append(row);
    }
    return out;
}

QVariantMap projectSlotRemap(const input::JoystickRemap& r) {
    QVariantMap out;
    using Btn = input::RemapButton;
    const auto btn = [&](Btn b) { return r.buttons[static_cast<std::size_t>(b)]; };
    out[QStringLiteral("a")] = btn(Btn::A);
    out[QStringLiteral("b")] = btn(Btn::B);
    out[QStringLiteral("x")] = btn(Btn::X);
    out[QStringLiteral("y")] = btn(Btn::Y);
    out[QStringLiteral("dpadUp")] = btn(Btn::DpadUp);
    out[QStringLiteral("dpadDown")] = btn(Btn::DpadDown);
    out[QStringLiteral("dpadLeft")] = btn(Btn::DpadLeft);
    out[QStringLiteral("dpadRight")] = btn(Btn::DpadRight);
    out[QStringLiteral("leftShoulder")] = btn(Btn::LeftShoulder);
    out[QStringLiteral("rightShoulder")] = btn(Btn::RightShoulder);
    out[QStringLiteral("back")] = btn(Btn::Back);
    out[QStringLiteral("start")] = btn(Btn::Start);
    out[QStringLiteral("leftThumb")] = btn(Btn::LeftThumb);
    out[QStringLiteral("rightThumb")] = btn(Btn::RightThumb);
    out[QStringLiteral("leftStickX")] = r.leftStickX;
    out[QStringLiteral("leftStickY")] = r.leftStickY;
    out[QStringLiteral("rightStickX")] = r.rightStickX;
    out[QStringLiteral("rightStickY")] = r.rightStickY;
    out[QStringLiteral("leftTrigger")] = triggerSourceToMap(r.leftTrigger);
    out[QStringLiteral("rightTrigger")] = triggerSourceToMap(r.rightTrigger);
    out[QStringLiteral("hatIndex")] = r.hatIndex;
    out[QStringLiteral("invertLeftY")] = r.invertLeftY;
    out[QStringLiteral("invertRightY")] = r.invertRightY;
    return out;
}

std::optional<input::RemapTarget> parseRemapTarget(const QString& t) {
    using T = input::RemapTarget;
    static const std::map<QString, T> kMap{
        {QStringLiteral("a"), T::A},
        {QStringLiteral("b"), T::B},
        {QStringLiteral("x"), T::X},
        {QStringLiteral("y"), T::Y},
        {QStringLiteral("dpadUp"), T::DpadUp},
        {QStringLiteral("dpadDown"), T::DpadDown},
        {QStringLiteral("dpadLeft"), T::DpadLeft},
        {QStringLiteral("dpadRight"), T::DpadRight},
        {QStringLiteral("leftShoulder"), T::LeftShoulder},
        {QStringLiteral("rightShoulder"), T::RightShoulder},
        {QStringLiteral("back"), T::Back},
        {QStringLiteral("start"), T::Start},
        {QStringLiteral("leftThumb"), T::LeftThumb},
        {QStringLiteral("rightThumb"), T::RightThumb},
        {QStringLiteral("leftStickX"), T::LeftStickX},
        {QStringLiteral("leftStickY"), T::LeftStickY},
        {QStringLiteral("rightStickX"), T::RightStickX},
        {QStringLiteral("rightStickY"), T::RightStickY},
        {QStringLiteral("leftTrigger"), T::LeftTrigger},
        {QStringLiteral("rightTrigger"), T::RightTrigger},
    };
    const auto it = kMap.find(t);
    if (it == kMap.end()) { return std::nullopt; }
    return it->second;
}

} // namespace dish::qml
