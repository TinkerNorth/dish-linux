// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PipeWire D-91 headphone-unplug privacy policy, transient 6-step 3.5 s
// recovery backoff, pre-streaming SDL2 fallback policy, and zero-allocation
// ITU-R BS.775 5.1/7.1 -> 2.0 stereo fold-down clamping.

#include <catch2/catch_test_macros.hpp>

#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/pipewire/PipeWireBridge.h"

#include <array>
#include <cstdint>
#include <string_view>

TEST_CASE("dish_pw_is_headphone_hint distinguishes headphones from speakers and HDMI",
          "[audio][pipewire][d91]") {
    CHECK(dish_pw_is_headphone_hint("headphone", "Analog Output", "alsa_output"));
    CHECK(dish_pw_is_headphone_hint("headset", "USB Headset", "alsa_output"));
    CHECK(dish_pw_is_headphone_hint("earbud", "Galaxy Buds", "bluez_output"));
    CHECK(dish_pw_is_headphone_hint("handset", "Earpiece", "audio-card"));
    CHECK(dish_pw_is_headphone_hint("", "Sony WH-1000XM5", "audio-headphones-bluetooth"));
    CHECK_FALSE(dish_pw_is_headphone_hint("internal", "Built-in Audio Analog Stereo",
                                          "alsa_output.pci-0000"));
    CHECK_FALSE(dish_pw_is_headphone_hint("hdmi", "HDMI / DisplayPort", "alsa_output.pci-hdmi"));
    CHECK_FALSE(dish_pw_is_headphone_hint(nullptr, nullptr, nullptr));
}

TEST_CASE("ScreenAudioOutput D-91 loss policy never reopens after headphone unplug",
          "[audio][pipewire][d91]") {
    using dish::source::screen::ScreenAudioOutput;
    using Policy = ScreenAudioOutput::EndpointLossPolicy;

    // D-91 privacy invariant: headphone unplug NEVER reopens onto speakers.
    CHECK_FALSE(ScreenAudioOutput::shouldReopenForLoss(Policy::RecoverOrStop,
                                                       DISH_PW_LOSS_HEADPHONE_UNPLUGGED, 0));
    CHECK_FALSE(ScreenAudioOutput::shouldReopenForLoss(Policy::AlwaysRecover,
                                                       DISH_PW_LOSS_HEADPHONE_UNPLUGGED, 0));

    // Pre-streaming PipeWire failure always allows immediate SDL2 fallback.
    CHECK(ScreenAudioOutput::shouldReopenForLoss(Policy::RecoverOrStop,
                                                 DISH_PW_LOSS_PRE_STREAM_ERROR, 0));
    CHECK(ScreenAudioOutput::shouldReopenForLoss(Policy::StopImmediately,
                                                 DISH_PW_LOSS_PRE_STREAM_ERROR, 0));

    // Transient sink disruption recovers for 6 attempts summing to 3.5 s.
    CHECK(ScreenAudioOutput::kMaxTransientRecoverAttempts == 6);
    int totalMs = 0;
    for (int i = 0; i < ScreenAudioOutput::kMaxTransientRecoverAttempts; ++i) {
        CHECK(ScreenAudioOutput::shouldReopenForLoss(Policy::RecoverOrStop, DISH_PW_LOSS_TRANSIENT,
                                                     i));
        totalMs += ScreenAudioOutput::transientRecoverDelayMs(i);
    }
    CHECK(totalMs == 3500);
    CHECK_FALSE(
        ScreenAudioOutput::shouldReopenForLoss(Policy::RecoverOrStop, DISH_PW_LOSS_TRANSIENT, 6));
}

TEST_CASE("ScreenAudioOutput::foldDownToStereo mixes 5.1/7.1 cleanly with saturation",
          "[audio][folddown]") {
    using dish::source::screen::ScreenAudioOutput;

    // 5.1 frame: FL=10000, FR=-10000, C=10000, LFE=0, RL=0, RR=0
    const std::array<std::int16_t, 6> frame51{10000, -10000, 10000, 0, 0, 0};
    std::array<std::int16_t, 2> out{};
    ScreenAudioOutput::foldDownToStereo(frame51.data(), 6U, out.data(), 1U);
    CHECK(out[0] > 15000);
    CHECK(out[1] < 0);
    CHECK(out[1] > -5000);

    // Full-scale saturation must clamp cleanly to int16 bounds without wraparound.
    const std::array<std::int16_t, 8> hot71{32767, 32767, 32767, 0, 32767, 32767, 32767, 32767};
    ScreenAudioOutput::foldDownToStereo(hot71.data(), 8U, out.data(), 1U);
    CHECK(out[0] == 32767);
    CHECK(out[1] == 32767);
}

TEST_CASE("dish_pw_extract_metadata_sink_name parses JSON via QJsonDocument callback",
          "[audio][pipewire][json]") {
    std::array<char, 128> out{};
    REQUIRE(dish_pw_extract_metadata_sink_name(
        R"({"nested":{"name":"wrong"},"name":"alsa_output\u002d1"})", out.data(), out.size()));
    CHECK(std::string_view(out.data()) == "alsa_output-1");

    CHECK_FALSE(dish_pw_extract_metadata_sink_name(R"({"other":"\"name\":\"fake\""})", out.data(),
                                                   out.size()));
    CHECK_FALSE(dish_pw_extract_metadata_sink_name("not json", out.data(), out.size()));
    CHECK_FALSE(dish_pw_extract_metadata_sink_name(R"({"name":""})", out.data(), out.size()));
}
