// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/AudioVideoSettingsReducer.h"

#include <catch2/catch_test_macros.hpp>

using namespace dish::reducer;

TEST_CASE("AudioVideoSettingsReducer: type-level Video vs Audio domain isolation",
          "[reducer][d110]") {
    SettingsCascade c{};
    c.pcVideo.codec = AvCodecPreference::Hevc;
    c.pcAudio.audioChannels = 6;

    // Live Video mutation NEVER touches live Audio.
    VideoSettingsOverride videoPatch{};
    videoPatch.refreshHz = 45;
    videoPatch.hdr = AvHdrPreference::Hdr10;
    applyLiveVideoPatch(c, videoPatch);

    AudioSettingsOverride audioPatch{};
    audioPatch.audioChannels = 8;
    audioPatch.soundStrategy = AvSoundStrategy::VirtualSink;
    applyLiveAudioPatch(c, audioPatch);

    CHECK(resolveEffectiveVideo(c).refreshHz == 45);
    CHECK(resolveEffectiveVideo(c).hdr == AvHdrPreference::Hdr10);
    CHECK(resolveEffectiveAudio(c).audioChannels == 8);
    CHECK(resolveEffectiveAudio(c).soundStrategy == AvSoundStrategy::VirtualSink);

    // Resetting live Audio MUST leave live Video completely untouched!
    resetLiveAudio(c);
    CHECK(resolveEffectiveVideo(c).refreshHz == 45);
    CHECK(resolveEffectiveVideo(c).hdr == AvHdrPreference::Hdr10);
    CHECK(resolveEffectiveAudio(c).audioChannels == 6); // Falls back cleanly to PC tier!

    // Promoting live Video to Game MUST NOT touch Game Audio or PC Audio!
    CHECK(promoteLiveVideoToGame(c));
    CHECK(c.gameVideo.refreshHz == 45);
    CHECK(c.gameAudio.isEmpty());
    CHECK(c.liveVideo.isEmpty());
}

TEST_CASE("AudioVideoSettingsReducer: canonical 11-stop bitrate, 40/45/48 Hz presets, HDR10/SDR "
          "tokens & viewer.audio offer",
          "[reducer][d110][wire]") {
    CHECK(kCanonicalBitrateLadderKbps.size() == 11U);
    CHECK(kCanonicalBitrateLadderKbps.front() == 0);
    CHECK(kCanonicalBitrateLadderKbps.back() == 250000);

    CHECK(sanitizeRefreshPresetHz(40) == 40);
    CHECK(sanitizeRefreshPresetHz(45) == 45);
    CHECK(sanitizeRefreshPresetHz(48) == 48);
    CHECK(sanitizeRefreshPresetHz(75) == 0);

    CHECK(hdrWireToken(AvHdrPreference::Auto) == "auto");
    CHECK(hdrWireToken(AvHdrPreference::Hdr10) == "hdr10");
    CHECK(hdrWireToken(AvHdrPreference::Sdr) == "sdr");
    CHECK(parseHdrWireToken("on") == AvHdrPreference::Hdr10);
    CHECK(parseHdrWireToken("off") == AvHdrPreference::Sdr);
    CHECK(parseHdrWireToken("hdr10") == AvHdrPreference::Hdr10);
    CHECK(parseHdrWireToken("sdr") == AvHdrPreference::Sdr);

    // ERR-WIRE-01 / AUD-6: always maxChannels=8 + liveAudioSwitch=true + probed preferredChannels.
    const auto stereoOffer = buildViewerAudioOffer(2);
    CHECK(stereoOffer.maxChannels == 8);
    CHECK(stereoOffer.preferredChannels == 2);
    CHECK(stereoOffer.liveAudioSwitch);

    const auto surroundOffer = buildViewerAudioOffer(8);
    CHECK(surroundOffer.maxChannels == 8);
    CHECK(surroundOffer.preferredChannels == 8);
    CHECK(surroundOffer.liveAudioSwitch);
}
