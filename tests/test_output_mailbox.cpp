// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/input/OutputMailbox.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

using dish::input::OutputMailbox;
namespace output = dish::input::output;

TEST_CASE("an untouched mailbox has nothing to take", "[output-mailbox]") {
    OutputMailbox box;
    CHECK_FALSE(box.pending());
    CHECK_FALSE(box.take().has_value());
}

TEST_CASE("the newest rumble wins over the ones before it", "[output-mailbox]") {
    OutputMailbox box;
    box.postRumble(100, 200, 10);
    box.postRumble(300, 400, 20);
    box.postRumble(500, 600, 30);
    const auto taken = box.take();
    REQUIRE(taken.has_value());
    CHECK(taken->kinds == output::kRumble);
    CHECK(taken->state.strong == 500);
    CHECK(taken->state.weak == 600);
    CHECK(taken->state.durationMs == 30);
}

TEST_CASE("each kind posted sets its own pending bit, and a take clears them all",
          "[output-mailbox]") {
    OutputMailbox box;
    box.postLightbar(1, 2, 3);
    box.postPlayerLeds(0x15);
    box.postMicLed(2);
    std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes> left{};
    left.fill(7);
    std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes> right{};
    right.fill(9);
    box.postTriggerEffects(left, right);
    CHECK(box.pending());
    const auto taken = box.take();
    REQUIRE(taken.has_value());
    CHECK(taken->kinds ==
          (output::kLightbar | output::kPlayerLeds | output::kMicLed | output::kTriggerEffects));
    CHECK(taken->state.b == 3);
    CHECK(taken->state.ledMask == 0x15);
    CHECK(taken->state.micLedState == 2);
    CHECK(taken->state.leftTrigger == left);
    CHECK(taken->state.rightTrigger == right);
    CHECK_FALSE(box.pending());
    CHECK_FALSE(box.take().has_value());
}

// Every post stores the state word by word and every take loads it, on the receive and pump
// threads: the trigger motors joined it without making it a word longer.
TEST_CASE("a pad's whole output state copies as five words", "[output-mailbox]") {
    CHECK(sizeof(dish::input::OutputState) == 40U);
    CHECK(dish::thread::AtomicWords<dish::input::OutputState>::kWords == 5U);
}

TEST_CASE("the trigger motors post as their own kind, apart from the body motors",
          "[output-mailbox]") {
    OutputMailbox box;
    box.postRumble(1, 2, 3);
    box.postTriggerRumble(48000, 0, 400);
    const auto taken = box.take();
    REQUIRE(taken.has_value());
    CHECK(taken->kinds == (output::kRumble | output::kTriggerRumble));
    CHECK(taken->state.leftTriggerMotor == 48000);
    CHECK(taken->state.rightTriggerMotor == 0);
    CHECK(taken->state.triggerRumbleMs == 400);
    CHECK(taken->state.strong == 1);
}

TEST_CASE("the pad's link posts like any other kind, the newest winning", "[output-mailbox]") {
    OutputMailbox box;
    box.postPadLink(true);
    box.postPadLink(false);
    const auto taken = box.take();
    REQUIRE(taken.has_value());
    CHECK(taken->kinds == output::kPadLink);
    CHECK_FALSE(taken->state.padLinked);
    box.postPadLink(true);
    const auto again = box.take();
    REQUIRE(again.has_value());
    CHECK(again->state.padLinked);
}

TEST_CASE("a kind not posted again keeps its value for the next take", "[output-mailbox]") {
    OutputMailbox box;
    box.postLightbar(10, 20, 30);
    REQUIRE(box.take().has_value());
    box.postRumble(1, 1, 1);
    const auto taken = box.take();
    REQUIRE(taken.has_value());
    CHECK(taken->kinds == output::kRumble);
    CHECK(taken->state.r == 10);
}

TEST_CASE("producers on two threads never leave the owner a torn state", "[output-mailbox]") {
    OutputMailbox box;
    std::atomic<bool> stop{false};
    const auto produce = [&](std::uint16_t base) {
        for (std::uint16_t n = base; !stop.load(std::memory_order_relaxed);
             n = static_cast<std::uint16_t>(n + 2)) {
            box.postRumble(n, n, n);
        }
    };
    std::thread even(produce, std::uint16_t{0});
    std::thread odd(produce, std::uint16_t{1});
    int taken = 0;
    bool whole = true;
    while (taken < 20'000) {
        const auto t = box.take();
        if (!t.has_value()) { continue; }
        whole = whole && t->state.strong == t->state.weak && t->state.weak == t->state.durationMs;
        ++taken;
    }
    stop.store(true);
    even.join();
    odd.join();
    CHECK(whole);
}

TEST_CASE("a cleared mailbox has nothing to take until the next post", "[output-mailbox]") {
    OutputMailbox box;
    box.postRumble(1, 2, 3);
    box.clear();
    CHECK_FALSE(box.take().has_value());
    CHECK_FALSE(box.takeLast().has_value());
    box.postLightbar(4, 5, 6);
    const auto taken = box.take();
    REQUIRE(taken.has_value());
    CHECK(taken->kinds == output::kLightbar);
}

TEST_CASE("takeLast stops running motors and releases stiff triggers, and leaves an idle pad alone",
          "[output-mailbox]") {
    OutputMailbox box;
    CHECK_FALSE(box.takeLast().has_value());

    box.postRumble(0x4000, 0x2000, 0);
    REQUIRE(box.take().has_value());
    const auto stopRumble = box.takeLast();
    REQUIRE(stopRumble.has_value());
    CHECK(stopRumble->kinds == output::kRumble);
    CHECK(stopRumble->state.strong == 0U);
    CHECK(stopRumble->state.weak == 0U);
    CHECK(stopRumble->state.durationMs == 0U);
    CHECK_FALSE(box.takeLast().has_value());

    std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes> stiff{};
    stiff[0] = 2;
    box.postTriggerEffects(stiff, {});
    box.postTriggerRumble(0x3000, 0, 50);
    box.postLightbar(10, 20, 30);
    REQUIRE(box.take().has_value());
    const auto stopAll = box.takeLast();
    REQUIRE(stopAll.has_value());
    CHECK(stopAll->kinds == (output::kTriggerRumble | output::kTriggerEffects));
    CHECK(stopAll->state.leftTriggerMotor == 0U);
    CHECK(stopAll->state.rightTriggerMotor == 0U);
    CHECK(stopAll->state.leftTrigger ==
          std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes>{});
    CHECK(stopAll->state.rightTrigger ==
          std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes>{});
    CHECK_FALSE(box.takeLast().has_value());
}

TEST_CASE("stopMotors posts only what is actually running", "[output-mailbox]") {
    OutputMailbox box;
    CHECK_FALSE(box.stopMotors(/*releaseTriggers=*/true));
    CHECK_FALSE(box.pending());

    std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes> stiff{};
    stiff[0] = 1;
    box.postRumble(0x8000, 0, 0);
    box.postTriggerEffects(stiff, stiff);
    REQUIRE(box.take().has_value());

    // Rumble switch off: stops motors without dropping trigger effects.
    CHECK(box.stopMotors(/*releaseTriggers=*/false));
    const auto motorsOnly = box.take();
    REQUIRE(motorsOnly.has_value());
    CHECK(motorsOnly->kinds == output::kRumble);
    CHECK(motorsOnly->state.strong == 0U);
    CHECK(motorsOnly->state.leftTrigger == stiff);
    CHECK_FALSE(box.stopMotors(/*releaseTriggers=*/false));

    // Session end: releases stiff triggers too.
    CHECK(box.stopMotors(/*releaseTriggers=*/true));
    const auto triggersOnly = box.take();
    REQUIRE(triggersOnly.has_value());
    CHECK(triggersOnly->kinds == output::kTriggerEffects);
    CHECK(triggersOnly->state.leftTrigger ==
          std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes>{});
    CHECK_FALSE(box.stopMotors(/*releaseTriggers=*/true));
}
