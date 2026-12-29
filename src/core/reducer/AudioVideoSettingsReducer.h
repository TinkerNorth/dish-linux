// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free C++20 type-level separation of Video (9 knobs) vs Audio (4 knobs)
// 4-tier cascade (Global -> PC -> Game -> Live), canonical 11-stop bitrate ladder,
// 40/45/48 Hz Steam Deck presets, sparse domain-isolated Reset & Save, and
// viewer.audio offer probing (D-110, ERR-WIRE-01, ERR-WIRE-12, DRIFT-001..010).

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::reducer {

inline constexpr std::array<int, 11> kCanonicalBitrateLadderKbps{
    0, 5000, 10000, 20000, 35000, 50000, 80000, 100000, 150000, 200000, 250000,
};

inline constexpr std::array<int, 11> kCanonicalRefreshPresetsHz{
    0, 30, 40, 45, 48, 60, 90, 120, 144, 165, 240,
};

enum class AvResolutionPreset : std::uint8_t {
    Auto = 0,
    P720,
    P1080,
    P1440,
    P2160,
    Native,
};

enum class AvHdrPreference : std::uint8_t {
    Auto = 0,
    Hdr10,
    Sdr,
};

enum class AvPacingMode : std::uint8_t {
    LowestLatency = 0,
    Balanced,
    Smooth,
};

enum class AvCodecPreference : std::uint8_t {
    Auto = 0,
    Av1,
    Hevc,
    H264,
    PyroWave,
};

enum class AvChromaPreference : std::uint8_t {
    Yuv420 = 0,
    Yuv444,
};

enum class AvDisplayStrategy : std::uint8_t {
    Auto = 0,
    MatchClient,
    VirtualDisplay,
    PhysicalMonitor,
    Mirror,
};

enum class AvSessionMode : std::uint8_t {
    Auto = 0,
    Game,
    Desktop,
};

enum class AvSoundStrategy : std::uint8_t {
    Auto = 0,
    VirtualSink,
    LoopbackShared,
};

enum class AvAudioRoute : std::uint8_t {
    WithStream = 0,
    DeviceOnly,
    PcOnly,
    Both,
    Off,
};

enum class AvAudioSource : std::uint8_t {
    SystemDefault = 0,
    AppProcess,
    ExcludeVoice,
};

struct VideoSettings {
    AvResolutionPreset resolution = AvResolutionPreset::Auto;
    int refreshHz = 0; // 0 = Auto | 30|40|45|48|60|90|120|144|165|240
    AvHdrPreference hdr = AvHdrPreference::Auto;
    int maxBitrateKbps = 0; // 0 = Auto | 5000..250000
    AvPacingMode pacing = AvPacingMode::Balanced;
    AvCodecPreference codec = AvCodecPreference::Auto;
    AvChromaPreference chroma = AvChromaPreference::Yuv420;
    AvDisplayStrategy displayStrategy = AvDisplayStrategy::Auto;
    AvSessionMode sessionMode = AvSessionMode::Auto;

    bool operator==(const VideoSettings&) const = default;
};

struct AudioSettings {
    int audioChannels = 0; // 0 = Auto | 2 | 6 | 8
    AvSoundStrategy soundStrategy = AvSoundStrategy::Auto;
    AvAudioRoute audioRoute = AvAudioRoute::WithStream;
    AvAudioSource audioSource = AvAudioSource::SystemDefault;

    bool operator==(const AudioSettings&) const = default;
};

struct VideoSettingsOverride {
    std::optional<AvResolutionPreset> resolution;
    std::optional<int> refreshHz;
    std::optional<AvHdrPreference> hdr;
    std::optional<int> maxBitrateKbps;
    std::optional<AvPacingMode> pacing;
    std::optional<AvCodecPreference> codec;
    std::optional<AvChromaPreference> chroma;
    std::optional<AvDisplayStrategy> displayStrategy;
    std::optional<AvSessionMode> sessionMode;

    constexpr bool isEmpty() const noexcept {
        return !resolution.has_value() && !refreshHz.has_value() && !hdr.has_value() &&
               !maxBitrateKbps.has_value() && !pacing.has_value() && !codec.has_value() &&
               !chroma.has_value() && !displayStrategy.has_value() && !sessionMode.has_value();
    }

    bool operator==(const VideoSettingsOverride&) const = default;
};

struct AudioSettingsOverride {
    std::optional<int> audioChannels;
    std::optional<AvSoundStrategy> soundStrategy;
    std::optional<AvAudioRoute> audioRoute;
    std::optional<AvAudioSource> audioSource;

    constexpr bool isEmpty() const noexcept {
        return !audioChannels.has_value() && !soundStrategy.has_value() &&
               !audioRoute.has_value() && !audioSource.has_value();
    }

    bool operator==(const AudioSettingsOverride&) const = default;
};

struct SettingsCascade {
    VideoSettings globalVideo{};
    AudioSettings globalAudio{};
    VideoSettingsOverride pcVideo{};
    AudioSettingsOverride pcAudio{};
    VideoSettingsOverride gameVideo{};
    AudioSettingsOverride gameAudio{};
    VideoSettingsOverride liveVideo{};
    AudioSettingsOverride liveAudio{};

    bool operator==(const SettingsCascade&) const = default;
};

struct ViewerAudioOffer {
    int maxChannels = 8;
    int preferredChannels = 2;
    bool liveAudioSwitch = true;

    bool operator==(const ViewerAudioOffer&) const = default;
};

inline int sanitizeAudioChannels(int ch) noexcept {
    if (ch == 2 || ch == 6 || ch == 8) { return ch; }
    return 0;
}

inline int sanitizeProbedEndpointChannels(int probed) noexcept {
    if (probed >= 8) { return 8; }
    if (probed >= 6) { return 6; }
    return 2;
}

// ERR-WIRE-01 & AUD-6: Always advertise maxChannels=8 + top-level liveAudioSwitch=true
// while setting preferredChannels from the probed output sink so Auto stays stereo on 2.0
// sinks and explicit 5.1/7.1 succeeds live!
inline ViewerAudioOffer buildViewerAudioOffer(int probedEndpointChannels) noexcept {
    return ViewerAudioOffer{
        .maxChannels = 8,
        .preferredChannels = sanitizeProbedEndpointChannels(probedEndpointChannels),
        .liveAudioSwitch = true,
    };
}

inline int sanitizeRefreshPresetHz(int hz) noexcept {
    for (const int preset : kCanonicalRefreshPresetsHz) {
        if (preset == hz) { return hz; }
    }
    return 0;
}

inline int sanitizeBitrateKbps(int kbps) noexcept {
    if (kbps <= 0) { return 0; }
    return std::clamp(kbps, 5000, 250000);
}

// Canonical wire tokens (ERR-WIRE-05/08/12): NEVER emits legacy "on"/"off" for HDR.
inline std::string_view hdrWireToken(AvHdrPreference hdr) noexcept {
    switch (hdr) {
    case AvHdrPreference::Hdr10:
        return "hdr10";
    case AvHdrPreference::Sdr:
        return "sdr";
    case AvHdrPreference::Auto:
        break;
    }
    return "auto";
}

inline AvHdrPreference parseHdrWireToken(std::string_view token) noexcept {
    if (token == "hdr10" || token == "on") { return AvHdrPreference::Hdr10; }
    if (token == "sdr" || token == "off") { return AvHdrPreference::Sdr; }
    return AvHdrPreference::Auto;
}

inline std::string_view audioRouteWireToken(AvAudioRoute route) noexcept {
    switch (route) {
    case AvAudioRoute::WithStream:
        return "with_stream";
    case AvAudioRoute::DeviceOnly:
        return "device_only";
    case AvAudioRoute::PcOnly:
        return "pc_only";
    case AvAudioRoute::Both:
        return "both";
    case AvAudioRoute::Off:
        return "off";
    }
    return "with_stream";
}

inline AvAudioRoute parseAudioRouteWireToken(std::string_view token) noexcept {
    if (token == "device_only" || token == "self") { return AvAudioRoute::DeviceOnly; }
    if (token == "pc_only" || token == "pc") { return AvAudioRoute::PcOnly; }
    if (token == "both") { return AvAudioRoute::Both; }
    if (token == "off" || token == "none" || token == "muted") { return AvAudioRoute::Off; }
    return AvAudioRoute::WithStream;
}

inline void mergeVideoOverride(VideoSettingsOverride& dst, const VideoSettingsOverride& src) {
    if (src.resolution.has_value()) { dst.resolution = src.resolution; }
    if (src.refreshHz.has_value()) { dst.refreshHz = sanitizeRefreshPresetHz(*src.refreshHz); }
    if (src.hdr.has_value()) { dst.hdr = src.hdr; }
    if (src.maxBitrateKbps.has_value()) {
        dst.maxBitrateKbps = sanitizeBitrateKbps(*src.maxBitrateKbps);
    }
    if (src.pacing.has_value()) { dst.pacing = src.pacing; }
    if (src.codec.has_value()) { dst.codec = src.codec; }
    if (src.chroma.has_value()) { dst.chroma = src.chroma; }
    if (src.displayStrategy.has_value()) { dst.displayStrategy = src.displayStrategy; }
    if (src.sessionMode.has_value()) { dst.sessionMode = src.sessionMode; }
}

inline void mergeAudioOverride(AudioSettingsOverride& dst, const AudioSettingsOverride& src) {
    if (src.audioChannels.has_value()) {
        dst.audioChannels = sanitizeAudioChannels(*src.audioChannels);
    }
    if (src.soundStrategy.has_value()) { dst.soundStrategy = src.soundStrategy; }
    if (src.audioRoute.has_value()) { dst.audioRoute = src.audioRoute; }
    if (src.audioSource.has_value()) { dst.audioSource = src.audioSource; }
}

inline VideoSettings resolveEffectiveVideo(const SettingsCascade& c, bool includeLive = true) {
    VideoSettings out = c.globalVideo;
    const auto apply = [&out](const VideoSettingsOverride& ov) {
        if (ov.resolution.has_value()) { out.resolution = *ov.resolution; }
        if (ov.refreshHz.has_value()) { out.refreshHz = *ov.refreshHz; }
        if (ov.hdr.has_value()) { out.hdr = *ov.hdr; }
        if (ov.maxBitrateKbps.has_value()) { out.maxBitrateKbps = *ov.maxBitrateKbps; }
        if (ov.pacing.has_value()) { out.pacing = *ov.pacing; }
        if (ov.codec.has_value()) { out.codec = *ov.codec; }
        if (ov.chroma.has_value()) { out.chroma = *ov.chroma; }
        if (ov.displayStrategy.has_value()) { out.displayStrategy = *ov.displayStrategy; }
        if (ov.sessionMode.has_value()) { out.sessionMode = *ov.sessionMode; }
    };
    apply(c.pcVideo);
    apply(c.gameVideo);
    if (includeLive) { apply(c.liveVideo); }
    return out;
}

inline AudioSettings resolveEffectiveAudio(const SettingsCascade& c, bool includeLive = true) {
    AudioSettings out = c.globalAudio;
    const auto apply = [&out](const AudioSettingsOverride& ov) {
        if (ov.audioChannels.has_value()) { out.audioChannels = *ov.audioChannels; }
        if (ov.soundStrategy.has_value()) { out.soundStrategy = *ov.soundStrategy; }
        if (ov.audioRoute.has_value()) { out.audioRoute = *ov.audioRoute; }
        if (ov.audioSource.has_value()) { out.audioSource = *ov.audioSource; }
    };
    apply(c.pcAudio);
    apply(c.gameAudio);
    if (includeLive) { apply(c.liveAudio); }
    return out;
}

// Compile-time D-110 isolation: video mutations/resets/promotions NEVER touch audio, and vice
// versa.
inline void applyLiveVideoPatch(SettingsCascade& c, const VideoSettingsOverride& patch) {
    mergeVideoOverride(c.liveVideo, patch);
}

inline void applyLiveAudioPatch(SettingsCascade& c, const AudioSettingsOverride& patch) {
    mergeAudioOverride(c.liveAudio, patch);
}

inline void resetLiveVideo(SettingsCascade& c) noexcept { c.liveVideo = VideoSettingsOverride{}; }

inline void resetLiveAudio(SettingsCascade& c) noexcept { c.liveAudio = AudioSettingsOverride{}; }

inline bool promoteLiveVideoToGame(SettingsCascade& c) {
    if (c.liveVideo.isEmpty()) { return false; }
    mergeVideoOverride(c.gameVideo, c.liveVideo);
    c.liveVideo = VideoSettingsOverride{};
    return true;
}

inline bool promoteLiveVideoToPc(SettingsCascade& c) {
    if (c.liveVideo.isEmpty()) { return false; }
    mergeVideoOverride(c.pcVideo, c.liveVideo);
    c.liveVideo = VideoSettingsOverride{};
    return true;
}

inline bool promoteLiveAudioToGame(SettingsCascade& c) {
    if (c.liveAudio.isEmpty()) { return false; }
    mergeAudioOverride(c.gameAudio, c.liveAudio);
    c.liveAudio = AudioSettingsOverride{};
    return true;
}

inline bool promoteLiveAudioToPc(SettingsCascade& c) {
    if (c.liveAudio.isEmpty()) { return false; }
    mergeAudioOverride(c.pcAudio, c.liveAudio);
    c.liveAudio = AudioSettingsOverride{};
    return true;
}

} // namespace dish::reducer
