// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AudioVideoSettingsController.h"
#include "source/input/LinuxPointerLock.h"
#include "source/screen/GStreamerHwDecoder.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/system/BackgroundPortal.h"
#include "source/system/SteamShortcutInstaller.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>

using namespace dish::source;

TEST_CASE("LinuxPointerLock: XCB XInput2 XI_RawMotion 36-byte header & FP3232 decoding",
          "[input][pointer-lock][x11]") {
    // Build a synthetic XCB xcb_input_raw_motion_event_t:
    //   0: response_type = 35 (XCB_GE_GENERIC)
    //   1: extension = 131 (XInputExtension opcode)
    //   4..7: length = extraWords = 9 ((72 - 36) / 4 = 9 words)
    //   8..9: event_type = 17 (XI_RawMotion)
    //   22..23: valuators_len = 1 (one 32-bit mask word)
    //   32..35: XCB full_sequence (inserted by libxcb!)
    //   36..39: valuator_mask[0] = 0x03 (axes 0 & 1 present)
    //   40..55: axisvalues[2] (accelerated — skipped)
    //   56..71: axisvalues_raw[2] (unaccelerated FP3232 dx = +12.5, dy = -4.25)
    std::array<std::uint8_t, 80> buf{};
    buf[0] = 35U;
    buf[1] = 131U;
    const std::uint32_t extraWords = 9U;
    std::memcpy(buf.data() + 4U, &extraWords, sizeof(extraWords));
    const std::uint16_t evType = 17U;
    std::memcpy(buf.data() + 8U, &evType, sizeof(evType));
    const std::uint16_t valLen = 1U;
    std::memcpy(buf.data() + 22U, &valLen, sizeof(valLen));
    const std::uint32_t maskWord = 0x03U;
    std::memcpy(buf.data() + 36U, &maskWord, sizeof(maskWord));

    const std::int32_t rawDxInt = 12;
    const std::uint32_t rawDxFrac = 0x80000000U; // +0.5
    const std::int32_t rawDyInt = -5;
    const std::uint32_t rawDyFrac = 0xC0000000U; // -5 + 0.75 = -4.25
    std::memcpy(buf.data() + 56U, &rawDxInt, 4U);
    std::memcpy(buf.data() + 60U, &rawDxFrac, 4U);
    std::memcpy(buf.data() + 64U, &rawDyInt, 4U);
    std::memcpy(buf.data() + 68U, &rawDyFrac, 4U);

    double dx = 0.0;
    double dy = 0.0;
    REQUIRE(parseXInput2RawMotionDelta(buf.data(), buf.size(), 131U, dx, dy));
    CHECK(dx == Catch::Approx(12.5));
    CHECK(dy == Catch::Approx(-4.25));

    // Wrong extension opcode or event type cleanly rejected.
    CHECK_FALSE(parseXInput2RawMotionDelta(buf.data(), buf.size(), 99U, dx, dy));

    // Sub-pixel residual accumulator preserves fractional movement without truncation.
    RelativeMotionAccumulator acc;
    int ix = 0;
    int iy = 0;
    CHECK_FALSE(acc.accumulate(0.4, -0.4, ix, iy));
    CHECK(acc.accumulate(0.7, -0.7, ix, iy));
    CHECK(ix == 1);
    CHECK(iy == -1);
}

TEST_CASE("AudioVideoSettingsController: Sound-Alone live write omits video field (AUD-11)",
          "[screen][audio][regression]") {
    dish::screen::DisplayProbeSnapshot display{};
    dish::screen::StreamQuickSettings qs{};
    qs.audioChannels = 6;
    qs.hdr = dish::screen::HdrPreference::On;
    const auto resolved = dish::screen::resolveStreamSettings(display, qs);

    const auto soundAloneReq =
        dish::composer::AudioVideoSettingsController::buildLiveQuickSettingsWrite(
            resolved, false, /*streamHasVideo=*/false);
    CHECK_FALSE(soundAloneReq.video.has_value());
    REQUIRE(soundAloneReq.quickSettings.has_value());
    CHECK(soundAloneReq.quickSettings->value(QStringLiteral("hdr")).toString() ==
          QStringLiteral("hdr10"));

    const auto videoReq = dish::composer::AudioVideoSettingsController::buildLiveQuickSettingsWrite(
        resolved, false, /*streamHasVideo=*/true);
    REQUIRE(videoReq.video.has_value());
    CHECK(*videoReq.video == QStringLiteral("self"));
}

TEST_CASE("WaylandVideoHints, GStreamer PTS & BackgroundPortal Round-3 edge-case guards",
          "[wayland][gstreamer][portal][regression]") {
    // DESK-EDGE-17 / DIV-LIN-05: live HDR toggle NEVER destroys/recreates native window!
    CHECK_FALSE(screen::shouldRecreateWindowForLiveHdrToggle(true, true));
    CHECK_FALSE(screen::shouldRecreateWindowForLiveHdrToggle(false, true));

    // DESK-EDGE-19: real PTS pacing helpers.
    CHECK(screen::gstFrameDurationNs(60U) == 16'666'666ULL);
    CHECK(screen::gstBufferPtsNs(123'456ULL, 10U, 60U) == 123'456'000ULL);
    CHECK(screen::gstBufferPtsNs(0ULL, 10U, 60U) == 166'666'660ULL);

    // DESK-EDGE-24: only Flatpak uses XDG Background Portal for autostart.
    CHECK(BackgroundPortal::shouldUseBackgroundPortalForAutostart(true));
    CHECK_FALSE(BackgroundPortal::shouldUseBackgroundPortalForAutostart(false));
}
