// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/BindingDraftReducer.h"

#include <catch2/catch_test_macros.hpp>

#include <array>

using namespace dish::reducer;

namespace {

CapabilityRow makeRow(CapFeature feature, CapVerdict verdict, bool inOk = true, bool linkOk = true,
                      bool typeOk = true, bool hostOk = true, bool hasFail = false,
                      CapLayer failLayer = CapLayer::Input) {
    CapabilityRow r{};
    r.feature = feature;
    r.inOk = inOk;
    r.linkOk = linkOk;
    r.typeOk = typeOk;
    r.hostOk = hostOk;
    r.verdict = verdict;
    r.hasFailingLayer = hasFail;
    r.failingLayer = failLayer;
    return r;
}

} // namespace

TEST_CASE("BindingDraftReducer resolves link-layer quick fixes with Moonlight and gate guards",
          "[core][reducer][binding-draft]") {
    BindingDraftState draft{};
    draft.padClaimable = true;
    draft.desiredDirect = false;
    draft.hostKind = DraftHostKind::Satellite;

    const auto linkFailMotion = makeRow(CapFeature::Motion, CapVerdict::Unavailable, true, false,
                                        true, true, true, CapLayer::Link);
    const auto fixDirect = resolveQuickFix(draft, linkFailMotion);
    CHECK(fixDirect.kind == QuickFixKind::SwitchDirect);

    // Moonlight never offers SwitchDirect even if pad is USB-claimable.
    draft.hostKind = DraftHostKind::Moonlight;
    CHECK_FALSE(resolveQuickFix(draft, linkFailMotion).active());

    // Direct mode offers SwitchStandard when link fails on Direct.
    draft.desiredDirect = true;
    CHECK(resolveQuickFix(draft, linkFailMotion).kind == QuickFixKind::SwitchStandard);

    // Link failure with typeOk == false or hostOk == false must not offer a bogus path switch.
    draft.hostKind = DraftHostKind::Satellite;
    draft.desiredDirect = false;
    const auto alsoTypeFail = makeRow(CapFeature::Motion, CapVerdict::Unavailable, true, false,
                                      false, true, true, CapLayer::Link);
    CHECK_FALSE(resolveQuickFix(draft, alsoTypeFail).active());

    // Mouse never suggests a link switch.
    const auto linkFailMouse = makeRow(CapFeature::Mouse, CapVerdict::Unavailable, true, false,
                                       true, true, true, CapLayer::Link);
    CHECK_FALSE(resolveQuickFix(draft, linkFailMouse).active());
}

TEST_CASE("BindingDraftReducer prioritizes global switches before slot toggles",
          "[core][reducer][binding-draft]") {
    BindingDraftState draft{};
    draft.globalMotionEnabled = false;
    draft.globalRumbleEnabled = false;
    draft.globalTouchpadEnabled = false;
    draft.globalLightbarFollowGame = false;

    CHECK(resolveQuickFix(draft, makeRow(CapFeature::Motion, CapVerdict::Off)).kind ==
          QuickFixKind::AllowGlobalMotion);
    CHECK(resolveQuickFix(draft, makeRow(CapFeature::TriggerRumble, CapVerdict::Off)).kind ==
          QuickFixKind::AllowGlobalRumble);
    CHECK(resolveQuickFix(draft, makeRow(CapFeature::Mouse, CapVerdict::Off)).kind ==
          QuickFixKind::AllowGlobalTouchpad);
    CHECK(resolveQuickFix(draft, makeRow(CapFeature::Lightbar, CapVerdict::Off)).kind ==
          QuickFixKind::AllowGlobalLightbar);

    draft.globalMotionEnabled = true;
    draft.globalTouchpadEnabled = true;
    const auto slotMotion = resolveQuickFix(draft, makeRow(CapFeature::Motion, CapVerdict::Off));
    CHECK(slotMotion.kind == QuickFixKind::AllowSlotFeature);
    CHECK(slotMotion.slotFeature == CapFeature::Motion);

    // When touchpad is routed to mouse, Touchpad Off has no quick fix.
    draft.touchpadMode = DraftTouchpadMode::Mouse;
    CHECK_FALSE(resolveQuickFix(draft, makeRow(CapFeature::Touchpad, CapVerdict::Off)).active());
}

TEST_CASE("BindingDraftReducer sanitizes touchpad mode and computes apply choice",
          "[core][reducer][binding-draft]") {
    const std::array rows = {
        makeRow(CapFeature::Touchpad, CapVerdict::Available, true, true, true, true),
        makeRow(CapFeature::Mouse, CapVerdict::Unavailable, true, true, true, false, true,
                CapLayer::Host),
    };

    CHECK_FALSE(offersMouse(rows));
    CHECK(sanitizeTouchpadMode(DraftTouchpadMode::Pad, rows) == DraftTouchpadMode::Pad);
    CHECK(sanitizeTouchpadMode(DraftTouchpadMode::Mouse, rows) == DraftTouchpadMode::Off);

    BindingDraftState draft{};
    draft.touchpadMode = DraftTouchpadMode::Pad;
    CHECK(resolveTouchpadModeToApply(draft, rows) == DraftTouchpadMode::Pad);

    draft.steamTrackpads = true;
    CHECK(resolveTouchpadModeToApply(draft, rows) == DraftTouchpadMode::Keep);

    // When neither touchpad nor mouse is carried, Keep preserves the host's setting.
    draft.steamTrackpads = false;
    const std::array uncarried = {
        makeRow(CapFeature::Touchpad, CapVerdict::Unavailable, false, true, true, true, true,
                CapLayer::Input),
        makeRow(CapFeature::Mouse, CapVerdict::Unavailable, false, true, true, true, true,
                CapLayer::Input),
    };
    CHECK(resolveTouchpadModeToApply(draft, uncarried) == DraftTouchpadMode::Keep);
    CHECK(touchpadModeFromChoice("pad") == DraftTouchpadMode::Pad);
    CHECK(touchpadModeFromChoice("mouse") == DraftTouchpadMode::Mouse);
    CHECK(touchpadModeFromChoice("off") == DraftTouchpadMode::Off);
}
