// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The single owner of the capability vocabulary shared by the wizard's type table
// and BindingEditor's capability matrix:
//
//     available = input n link n type n host (gated by global AND own switches)

#pragma once

#include <cstdint>
#include <vector>

namespace dish::reducer {

enum class CapLayer : std::uint8_t { Input, Link, Type, Host };
enum class CapVerdict : std::uint8_t { Available, Unavailable, Pending, Off };

// Declaration order for the 11-row legacy table and the 12-row Dish 1.0 canonical table (D-70).
enum class CapFeature : std::uint8_t {
    Gamepad,
    Triggers,
    Motion,
    Touchpad,
    Mouse,
    Rumble,
    Lightbar,
    TriggerEffects,
    PlayerLeds,
    Mic,
    Speaker,
    TriggerRumble,
    ExtendedButtons,
    MicLed,
    HapticAudio,
};

struct CapabilityInputs {
    bool padMotion = false;
    bool padTouchpad = false;
    bool padRumble = true;
    bool padLightbar = false;
    bool padTriggerEffects = false;
    bool padPlayerLeds = false;
    bool padMic = false;
    bool padSpeaker = false;
    bool padTriggerRumble = false;
    bool padExtendedButtons = false;
    bool padMicLed = false;
    bool padHapticAudio = false;

    bool linkDirect = false;
    bool linkUsb = false;
    bool padClaimable = false;
    bool linkStandardEffects = false;
    bool linkRoutesMouse = false;

    bool typeResolved = false;
    bool typeMotion = false, typeTouchpad = false, typeRumble = false, typeLightbar = false;
    bool typeTriggerEffects = false, typePlayerLeds = false;
    bool typeMic = false, typeSpeaker = false;
    bool typeTriggerRumble = false, typeExtendedButtons = false;
    bool typeMicLed = false, typeHapticAudio = false;

    bool hostResolved = false;
    bool hostIsBluetooth = false;
    bool hostMouseControl = false;
    bool hostRumble = false;
    bool hostMic = false, hostSpeaker = false;
    bool hostHapticAudio = false;
    bool hostExtendedButtons = true;

    // Global forwarded-feature switches (D-4): default true so existing tests keep working
    // unchanged; AppViewModel binds the live FeatureSettings values.
    bool globalMotionOn = true;
    bool globalRumbleOn = true;
    bool globalTouchpadOn = true;
    bool globalLightbarOn = true;

    // Per-controller switches drive Off, never Unavailable.
    bool userMotionOn = true, userRumbleOn = true, userLightbarOn = true;
    bool userMicOn = false, userSpeakerOn = true;
    int userTouchpadMode = 0; // 0=off 1=pad 2=mouse
};

struct CapabilityRow {
    CapFeature feature{};
    bool inOk = false, linkOk = false, typeOk = false, hostOk = false;
    CapVerdict verdict = CapVerdict::Pending;
    CapLayer failingLayer = CapLayer::Input; // meaningful iff verdict == Unavailable
    bool hasFailingLayer = false;
};

namespace detail {

inline bool inputCarries(const CapabilityInputs& in, CapFeature f) {
    switch (f) {
    case CapFeature::Gamepad:
    case CapFeature::Triggers:
        return true;
    case CapFeature::Motion:
        return in.padMotion;
    case CapFeature::Touchpad:
    case CapFeature::Mouse:
        return in.padTouchpad;
    case CapFeature::Rumble:
        return in.padRumble;
    case CapFeature::TriggerRumble:
        return in.padTriggerRumble;
    case CapFeature::Lightbar:
        return in.padLightbar;
    case CapFeature::TriggerEffects:
        return in.padTriggerEffects;
    case CapFeature::PlayerLeds:
        return in.padPlayerLeds;
    case CapFeature::ExtendedButtons:
        return in.padExtendedButtons;
    case CapFeature::MicLed:
        return in.padMicLed;
    case CapFeature::Mic:
        return in.padMic;
    case CapFeature::Speaker:
        return in.padSpeaker;
    case CapFeature::HapticAudio:
        return in.padHapticAudio;
    }
    return false;
}

inline bool linkCarries(const CapabilityInputs& in, CapFeature f) {
    if (f == CapFeature::Mouse) { return in.linkRoutesMouse; }
    if (f == CapFeature::TriggerRumble) {
        // SDL drives trigger motors; no Direct family writer drives Xbox impulse triggers.
        return !in.linkDirect;
    }
    if (in.linkDirect) { return true; }
    if (f == CapFeature::TriggerEffects || f == CapFeature::PlayerLeds || f == CapFeature::MicLed) {
        return in.linkStandardEffects;
    }
    return true;
}

inline bool typeCarries(const CapabilityInputs& in, CapFeature f) {
    if (!in.typeResolved) { return true; }
    switch (f) {
    case CapFeature::Gamepad:
    case CapFeature::Triggers:
        return true;
    case CapFeature::Motion:
        return in.typeMotion;
    case CapFeature::Touchpad:
        return in.typeTouchpad;
    case CapFeature::Mouse:
        return true;
    case CapFeature::Rumble:
        return in.typeRumble;
    case CapFeature::TriggerRumble:
        return in.typeTriggerRumble;
    case CapFeature::Lightbar:
        return in.typeLightbar;
    case CapFeature::TriggerEffects:
        return in.typeTriggerEffects;
    case CapFeature::PlayerLeds:
        return in.typePlayerLeds;
    case CapFeature::ExtendedButtons:
        return in.typeExtendedButtons;
    case CapFeature::MicLed:
        return in.typeMicLed;
    case CapFeature::Mic:
        return in.typeMic;
    case CapFeature::Speaker:
        return in.typeSpeaker;
    case CapFeature::HapticAudio:
        return in.typeHapticAudio;
    }
    return false;
}

inline bool hostCarries(const CapabilityInputs& in, CapFeature f) {
    if (!in.hostResolved) { return true; }
    if (in.hostIsBluetooth) {
        return f == CapFeature::Gamepad || f == CapFeature::Triggers || f == CapFeature::Rumble;
    }
    switch (f) {
    case CapFeature::Gamepad:
    case CapFeature::Triggers:
    case CapFeature::Motion:
    case CapFeature::Touchpad:
    case CapFeature::Lightbar:
    case CapFeature::TriggerEffects:
    case CapFeature::PlayerLeds:
        return true;
    case CapFeature::TriggerRumble:
        return in.hostRumble;
    case CapFeature::ExtendedButtons:
        return in.hostExtendedButtons;
    case CapFeature::MicLed:
        return in.hostMic;
    case CapFeature::Mouse:
        return in.hostMouseControl;
    case CapFeature::Rumble:
        return in.hostRumble;
    case CapFeature::Mic:
        return in.hostMic;
    case CapFeature::Speaker:
        return in.hostSpeaker;
    case CapFeature::HapticAudio:
        return in.hostHapticAudio;
    }
    return false;
}

inline bool userEnabled(const CapabilityInputs& in, CapFeature f) {
    switch (f) {
    case CapFeature::Motion:
        return in.globalMotionOn && in.userMotionOn;
    case CapFeature::Rumble:
    case CapFeature::TriggerRumble:
        return in.globalRumbleOn && in.userRumbleOn;
    case CapFeature::Lightbar:
        return in.globalLightbarOn && in.userLightbarOn;
    case CapFeature::Touchpad:
        return in.globalTouchpadOn && in.userTouchpadMode == 1;
    case CapFeature::Mouse:
        return in.globalTouchpadOn && in.userTouchpadMode == 2;
    case CapFeature::Mic:
    case CapFeature::MicLed:
        return in.userMicOn;
    case CapFeature::Speaker:
    case CapFeature::HapticAudio:
        return in.userSpeakerOn;
    default:
        return true;
    }
}

template <std::size_t N>
inline std::vector<CapabilityRow> solveFeatureList(const CapabilityInputs& in,
                                                   const CapFeature (&order)[N], bool pending) {
    std::vector<CapabilityRow> rows;
    rows.reserve(N);
    for (const CapFeature f : order) {
        CapabilityRow row;
        row.feature = f;
        row.inOk = inputCarries(in, f);
        row.linkOk = linkCarries(in, f);
        row.typeOk = typeCarries(in, f);
        row.hostOk = hostCarries(in, f);

        if (pending) {
            row.verdict = CapVerdict::Pending;
        } else if (row.inOk && row.linkOk && row.typeOk && row.hostOk) {
            row.verdict = userEnabled(in, f) ? CapVerdict::Available : CapVerdict::Off;
        } else {
            row.verdict = CapVerdict::Unavailable;
            row.hasFailingLayer = true;
            row.failingLayer = !row.inOk     ? CapLayer::Input
                               : !row.linkOk ? CapLayer::Link
                               : !row.typeOk ? CapLayer::Type
                                             : CapLayer::Host;
        }
        rows.push_back(row);
    }
    return rows;
}

} // namespace detail

inline bool capabilitiesPending(const CapabilityInputs& in) {
    return !in.hostResolved || (!in.hostIsBluetooth && !in.typeResolved);
}

// The 11-row feature set kept for wizard/existing solver callers.
inline std::vector<CapabilityRow> solveCapabilities(const CapabilityInputs& in) {
    static constexpr CapFeature kOrder[] = {
        CapFeature::Gamepad,  CapFeature::Triggers,       CapFeature::Motion,
        CapFeature::Touchpad, CapFeature::Mouse,          CapFeature::Rumble,
        CapFeature::Lightbar, CapFeature::TriggerEffects, CapFeature::PlayerLeds,
        CapFeature::Mic,      CapFeature::Speaker};
    return detail::solveFeatureList(in, kOrder, capabilitiesPending(in));
}

// The 12 canonical Dish 1.0 features in exact D-70 / model.py order for BindingEditor.
inline std::vector<CapabilityRow> solveCanonicalCapabilities(const CapabilityInputs& in) {
    static constexpr CapFeature kCanonicalOrder[] = {
        CapFeature::Motion,        CapFeature::Touchpad,        CapFeature::Rumble,
        CapFeature::TriggerRumble, CapFeature::TriggerEffects,  CapFeature::Lightbar,
        CapFeature::PlayerLeds,    CapFeature::ExtendedButtons, CapFeature::MicLed,
        CapFeature::Mic,           CapFeature::Speaker,         CapFeature::HapticAudio};
    return detail::solveFeatureList(in, kCanonicalOrder, capabilitiesPending(in));
}

} // namespace dish::reducer
