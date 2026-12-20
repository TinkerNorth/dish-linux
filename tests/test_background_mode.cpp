// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The close policy, as a truth table. Both halves are pure, so every row is an
// assertion rather than a scenario: the shell performs, this decides.

#include "core/reducer/BackgroundMode.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using dish::reducer::decideWindowCloseAction;
using dish::reducer::kBackgroundStatusMaxUtf8Bytes;
using dish::reducer::shouldAnnounceBackground;
using dish::reducer::shouldStartHidden;
using dish::reducer::truncateUtf8Bytes;
using dish::reducer::WindowCloseAction;

TEST_CASE("decideWindowCloseAction: enabled with a tray host hides to the background",
          "[background]") {
    REQUIRE(decideWindowCloseAction(true, true) == WindowCloseAction::HideToBackground);
}

TEST_CASE("decideWindowCloseAction: enabled but no tray still quits", "[background]") {
    // The safety property. Hiding with no tray host leaves a running Dish behind
    // no window and no menu, so the preference alone is never enough: on a
    // desktop without a StatusNotifier host, closing has to mean quitting.
    REQUIRE(decideWindowCloseAction(true, false) == WindowCloseAction::Quit);
}

TEST_CASE("decideWindowCloseAction: disabled quits even where a tray host exists", "[background]") {
    REQUIRE(decideWindowCloseAction(false, true) == WindowCloseAction::Quit);
}

TEST_CASE("decideWindowCloseAction: disabled with no tray quits", "[background]") {
    REQUIRE(decideWindowCloseAction(false, false) == WindowCloseAction::Quit);
}

TEST_CASE("shouldAnnounceBackground: the first hide is announced", "[background]") {
    // A window that vanishes without a word reads as a crash.
    REQUIRE(shouldAnnounceBackground(WindowCloseAction::HideToBackground, false));
}

TEST_CASE("shouldAnnounceBackground: a later hide is silent", "[background]") {
    REQUIRE_FALSE(shouldAnnounceBackground(WindowCloseAction::HideToBackground, true));
}

TEST_CASE("shouldAnnounceBackground: a quit is never announced", "[background]") {
    // Nothing keeps running, so there is nothing to tell the user about.
    REQUIRE_FALSE(shouldAnnounceBackground(WindowCloseAction::Quit, false));
}

TEST_CASE("shouldAnnounceBackground: a quit stays silent once announced", "[background]") {
    REQUIRE_FALSE(shouldAnnounceBackground(WindowCloseAction::Quit, true));
}

TEST_CASE("shouldStartHidden: requires --background, preference enabled, and a tray host",
          "[background]") {
    REQUIRE(shouldStartHidden(true, true, true));
    REQUIRE_FALSE(shouldStartHidden(false, true, true));
    REQUIRE_FALSE(shouldStartHidden(true, false, true));
    REQUIRE_FALSE(shouldStartHidden(true, true, false));
    REQUIRE_FALSE(shouldStartHidden(false, false, false));
}

TEST_CASE("truncateUtf8Bytes: caps status text without splitting UTF-8 code points",
          "[background]") {
    REQUIRE(kBackgroundStatusMaxUtf8Bytes == 96u);
    REQUIRE(truncateUtf8Bytes("Idle").size() == 4u);
    REQUIRE(truncateUtf8Bytes(std::string(96u, 'a')).size() == 96u);
    REQUIRE(truncateUtf8Bytes(std::string(120u, 'a')).size() == 96u);
    REQUIRE(truncateUtf8Bytes("abc", 0u).empty());

    // 95 ASCII bytes + a 2-byte UTF-8 sequence ("·" = 0xC2 0xB7): truncating at 96 must
    // drop the partial lead byte rather than emitting invalid UTF-8.
    const std::string withTwoByte = std::string(95u, 'x') + "\xC2\xB7";
    REQUIRE(truncateUtf8Bytes(withTwoByte) == std::string(95u, 'x'));

    // 94 ASCII bytes + a 3-byte UTF-8 sequence ("…" = 0xE2 0x80 0xA6): must back up to 94.
    const std::string withThreeByte = std::string(94u, 'y') + "\xE2\x80\xA6";
    REQUIRE(truncateUtf8Bytes(withThreeByte) == std::string(94u, 'y'));

    // 93 ASCII bytes + a 4-byte UTF-8 sequence (U+1F3AE = 0xF0 0x9F 0x8E 0xAE): backs up to 93.
    const std::string withFourByte = std::string(93u, 'z') + "\xF0\x9F\x8E\xAE";
    REQUIRE(truncateUtf8Bytes(withFourByte) == std::string(93u, 'z'));
}
