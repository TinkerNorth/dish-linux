// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure C++20 reducer for the in-flight binding draft shared by the Setup Wizard
// and EditBindingPage: quick-fix resolution, touchpad-mode sanitization and
// apply-value selection, and mouse-routing availability. Zero Qt dependencies.

#pragma once

#include "core/reducer/CapabilitySolver.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace dish::reducer {

enum class DraftHostKind : std::uint8_t { Satellite, Bluetooth, Moonlight };

enum class DraftTouchpadMode : std::int8_t {
    Keep = -1,
    Off = 0,
    Pad = 1,
    Mouse = 2,
};

enum class QuickFixKind : std::uint8_t {
    None,
    SwitchDirect,
    SwitchStandard,
    AllowGlobalMotion,
    AllowGlobalRumble,
    AllowGlobalTouchpad,
    AllowGlobalLightbar,
    AllowSlotFeature,
};

struct BindingDraftState {
    DraftHostKind hostKind = DraftHostKind::Satellite;
    bool desiredDirect = false;
    bool padClaimable = false;
    bool steamTrackpads = false;
    bool globalMotionEnabled = true;
    bool globalRumbleEnabled = true;
    bool globalTouchpadEnabled = true;
    bool globalLightbarFollowGame = true;
    DraftTouchpadMode touchpadMode = DraftTouchpadMode::Off;
};

struct BindingQuickFix {
    QuickFixKind kind = QuickFixKind::None;
    CapFeature slotFeature = CapFeature::Gamepad;

    constexpr bool active() const noexcept { return kind != QuickFixKind::None; }
};

[[nodiscard]] constexpr DraftTouchpadMode touchpadModeFromChoice(std::string_view choice) noexcept {
    if (choice == "pad") { return DraftTouchpadMode::Pad; }
    if (choice == "mouse") { return DraftTouchpadMode::Mouse; }
    return DraftTouchpadMode::Off;
}

[[nodiscard]] inline bool layersCarryFeature(std::span<const CapabilityRow> rows,
                                             CapFeature feature) noexcept {
    for (const CapabilityRow& row : rows) {
        if (row.feature != feature) { continue; }
        if (row.verdict == CapVerdict::Pending) { return true; }
        return row.inOk && row.linkOk && row.typeOk && row.hostOk;
    }
    return true;
}

[[nodiscard]] inline bool offersMouse(std::span<const CapabilityRow> rows) noexcept {
    for (const CapabilityRow& row : rows) {
        if (row.feature == CapFeature::Mouse) {
            return row.inOk && row.linkOk && row.typeOk && row.hostOk;
        }
    }
    return false;
}

[[nodiscard]] inline DraftTouchpadMode
sanitizeTouchpadMode(DraftTouchpadMode mode, std::span<const CapabilityRow> rows) noexcept {
    if (mode == DraftTouchpadMode::Pad && !layersCarryFeature(rows, CapFeature::Touchpad)) {
        return DraftTouchpadMode::Off;
    }
    if (mode == DraftTouchpadMode::Mouse && !layersCarryFeature(rows, CapFeature::Mouse)) {
        return DraftTouchpadMode::Off;
    }
    return mode;
}

[[nodiscard]] inline DraftTouchpadMode
resolveTouchpadModeToApply(const BindingDraftState& draft,
                           std::span<const CapabilityRow> rows) noexcept {
    if (draft.steamTrackpads) { return DraftTouchpadMode::Keep; }
    const bool carried = layersCarryFeature(rows, CapFeature::Touchpad) ||
                         layersCarryFeature(rows, CapFeature::Mouse);
    return carried ? sanitizeTouchpadMode(draft.touchpadMode, rows) : DraftTouchpadMode::Keep;
}

[[nodiscard]] constexpr bool isSlotToggleableFeature(CapFeature feature) noexcept {
    switch (feature) {
    case CapFeature::Motion:
    case CapFeature::Rumble:
    case CapFeature::TriggerRumble:
    case CapFeature::Lightbar:
    case CapFeature::Mic:
    case CapFeature::MicLed:
    case CapFeature::Speaker:
    case CapFeature::HapticAudio:
    case CapFeature::Touchpad:
        return true;
    case CapFeature::Gamepad:
    case CapFeature::Triggers:
    case CapFeature::Mouse:
    case CapFeature::TriggerEffects:
    case CapFeature::PlayerLeds:
    case CapFeature::ExtendedButtons:
        return false;
    }
    return false;
}

[[nodiscard]] constexpr BindingQuickFix resolveQuickFix(const BindingDraftState& draft,
                                                        const CapabilityRow& row) noexcept {
    if (row.verdict == CapVerdict::Unavailable && row.hasFailingLayer &&
        row.failingLayer == CapLayer::Link) {
        if (row.feature == CapFeature::Mouse || !row.typeOk || !row.hostOk) { return {}; }
        if (draft.desiredDirect) { return {QuickFixKind::SwitchStandard, row.feature}; }
        if (draft.padClaimable && draft.hostKind != DraftHostKind::Moonlight) {
            return {QuickFixKind::SwitchDirect, row.feature};
        }
        return {};
    }

    if (row.verdict == CapVerdict::Off) {
        if (row.feature == CapFeature::Motion && !draft.globalMotionEnabled) {
            return {QuickFixKind::AllowGlobalMotion, row.feature};
        }
        if ((row.feature == CapFeature::Rumble || row.feature == CapFeature::TriggerRumble) &&
            !draft.globalRumbleEnabled) {
            return {QuickFixKind::AllowGlobalRumble, row.feature};
        }
        if ((row.feature == CapFeature::Touchpad || row.feature == CapFeature::Mouse) &&
            !draft.globalTouchpadEnabled) {
            return {QuickFixKind::AllowGlobalTouchpad, row.feature};
        }
        if (row.feature == CapFeature::Lightbar && !draft.globalLightbarFollowGame) {
            return {QuickFixKind::AllowGlobalLightbar, row.feature};
        }
        if (row.feature == CapFeature::Touchpad && draft.touchpadMode == DraftTouchpadMode::Mouse) {
            return {};
        }
        if (isSlotToggleableFeature(row.feature)) {
            return {QuickFixKind::AllowSlotFeature, row.feature};
        }
    }

    return {};
}

} // namespace dish::reducer
