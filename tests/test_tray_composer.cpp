// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The derive half of the tray. Both upstreams are plain Observables here, so
// the composer is exercised without a panel, a session bus or a live slot.

#include "architecture/Observable.h"
#include "composer/TrayComposer.h"

#include "ComposerProbe.h"

#include <catch2/catch_test_macros.hpp>

using dish::arch::Observable;
using dish::composer::TrayComposer;
using dish::reducer::MicIndicatorState;
using dish::reducer::TrayActivity;
using dish::reducer::TrayPresentation;
using dish::test::ComposerProbe;

TEST_CASE("TrayComposer: eager initial reflects the current inputs", "[tray]") {
    // The controller applies the current value the moment it starts, so an
    // initial that lagged behind would register the item showing the wrong
    // thing until the first upstream change.
    Observable<bool> windowVisible(false);
    Observable<int> slotCount(2);
    Observable<int> onlinePcs(1);
    Observable<int> troublePcs(0);
    Observable<bool> scanning(false);
    Observable<MicIndicatorState> micState(MicIndicatorState::Live);
    TrayComposer composer(windowVisible, slotCount, onlinePcs, troublePcs, scanning, micState);

    const auto initial = composer.state().value();
    REQUIRE(initial.activity == TrayActivity::Streaming);
    REQUIRE(initial.streamingSlots == 2);
    REQUIRE_FALSE(initial.windowVisible);
    REQUIRE(initial.onlinePcs == 1);
    REQUIRE(initial.troublePcs == 0);
    REQUIRE_FALSE(initial.scanning);
    REQUIRE(initial.micState == MicIndicatorState::Live);
}

TEST_CASE("TrayComposer: a window-visibility change recomputes", "[tray]") {
    Observable<bool> windowVisible(true);
    Observable<int> slotCount(0);
    Observable<int> onlinePcs(0);
    Observable<int> troublePcs(0);
    Observable<bool> scanning(false);
    Observable<MicIndicatorState> micState(MicIndicatorState::Hidden);
    TrayComposer composer(windowVisible, slotCount, onlinePcs, troublePcs, scanning, micState);
    ComposerProbe<TrayPresentation> probe(composer.state());

    windowVisible.set(false);
    REQUIRE_FALSE(composer.state().value().windowVisible);
    // eager initial + the change
    REQUIRE(probe.count() == 2);
}

TEST_CASE("TrayComposer: a streaming-count change recomputes", "[tray]") {
    Observable<bool> windowVisible(true);
    Observable<int> slotCount(0);
    Observable<int> onlinePcs(0);
    Observable<int> troublePcs(0);
    Observable<bool> scanning(false);
    Observable<MicIndicatorState> micState(MicIndicatorState::Hidden);
    TrayComposer composer(windowVisible, slotCount, onlinePcs, troublePcs, scanning, micState);
    ComposerProbe<TrayPresentation> probe(composer.state());

    slotCount.set(1);
    REQUIRE(composer.state().value().activity == TrayActivity::Streaming);
    REQUIRE(composer.state().value().streamingSlots == 1);

    slotCount.set(0);
    REQUIRE(composer.state().value().activity == TrayActivity::Idle);
    REQUIRE(probe.count() == 3); // initial(0) + ->1 + ->0
}

TEST_CASE("TrayComposer: online, trouble, scanning, and mic changes recompute", "[tray]") {
    Observable<bool> windowVisible(true);
    Observable<int> slotCount(0);
    Observable<int> onlinePcs(0);
    Observable<int> troublePcs(0);
    Observable<bool> scanning(false);
    Observable<MicIndicatorState> micState(MicIndicatorState::Hidden);
    TrayComposer composer(windowVisible, slotCount, onlinePcs, troublePcs, scanning, micState);
    ComposerProbe<TrayPresentation> probe(composer.state());

    onlinePcs.set(2);
    REQUIRE(composer.state().value().onlinePcs == 2);
    troublePcs.set(1);
    REQUIRE(composer.state().value().troublePcs == 1);
    scanning.set(true);
    REQUIRE(composer.state().value().scanning);
    micState.set(MicIndicatorState::Muted);
    REQUIRE(composer.state().value().micState == MicIndicatorState::Muted);
    REQUIRE(probe.count() == 5);
}

TEST_CASE("TrayComposer: distinct-until-changed suppresses a same-value push", "[tray]") {
    Observable<bool> windowVisible(true);
    Observable<int> slotCount(1);
    Observable<int> onlinePcs(0);
    Observable<int> troublePcs(0);
    Observable<bool> scanning(false);
    Observable<MicIndicatorState> micState(MicIndicatorState::Hidden);
    TrayComposer composer(windowVisible, slotCount, onlinePcs, troublePcs, scanning, micState);
    ComposerProbe<TrayPresentation> probe(composer.state());
    REQUIRE(probe.count() == 1);

    slotCount.set(1);
    REQUIRE(probe.count() == 1);
    windowVisible.set(true);
    REQUIRE(probe.count() == 1);
    onlinePcs.set(0);
    REQUIRE(probe.count() == 1);
    scanning.set(false);
    REQUIRE(probe.count() == 1);
    micState.set(MicIndicatorState::Hidden);
    REQUIRE(probe.count() == 1);

    // A real change still lands.
    slotCount.set(2);
    REQUIRE(probe.count() == 2);
}

TEST_CASE("TrayComposer: an upstream change that derives the same value does not re-emit",
          "[tray]") {
    // The clamp collapses every negative count onto zero, so the upstream moves
    // while the presentation does not: the guard is on the derived value, not
    // on the inputs, and the panel is not asked to redraw the same item.
    Observable<bool> windowVisible(true);
    Observable<int> slotCount(0);
    Observable<int> onlinePcs(0);
    Observable<int> troublePcs(0);
    Observable<bool> scanning(false);
    Observable<MicIndicatorState> micState(MicIndicatorState::Hidden);
    TrayComposer composer(windowVisible, slotCount, onlinePcs, troublePcs, scanning, micState);
    ComposerProbe<TrayPresentation> probe(composer.state());

    slotCount.set(-1);
    slotCount.set(-2);
    onlinePcs.set(-3);
    troublePcs.set(-4);
    REQUIRE(probe.count() == 1);
    REQUIRE(composer.state().value().activity == TrayActivity::Idle);
}
