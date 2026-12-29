// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Canonical 10-knob Stream Settings model & 3-tier cascade resolver (D-103,
// amending D-95 and D-101):
//   1. Resolution       (Auto | 720p | 1080p | 1440p | 4K | Native)
//   2. Refresh rate     (Auto | 30 | 60 | 90 | 120 | 144 | 165 | 240 Hz)
//   3. HDR              (Auto | On (HDR10) | Off (SDR))
//   4. Bitrate          (Auto = 0, or 5..250 Mbps in kbps)
//   5. Frame pacing     (Lowest latency | Balanced | Smooth)
//   6. Codec            (Auto | AV1 | HEVC | H.264 | PyroWave)
//   7. Color            (4:2:0 | 4:4:4)
//   8. Sound format     (Auto | Stereo | 5.1 | 7.1)
//   9. Display strategy (Auto | Virtual display | Physical monitor)
//  10. Session mode     (Auto | Game | Desktop)
//
// Cascade order: Auto (live display probe) -> Tier 1 Global -> Tier 2 Per-PC
// -> Tier 3 Per-Game -> Tier 4 Live Session override. Pure Qt-free C++20.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::screen {

enum class ResolutionPreset : std::uint8_t {
    Auto = 0,
    R720p = 1,
    R1080p = 2,
    R1440p = 3,
    R4k = 4,
    Native = 5,
};

enum class FramePacingMode : std::uint8_t {
    LowestLatency = 0,
    Balanced = 1,
    Smooth = 2,
};

enum class HdrPreference : std::uint8_t {
    Auto = 0,
    Off = 1,
    On = 2,
};

enum class CodecPreference : std::uint8_t {
    Auto = 0,
    Av1 = 1,
    Hevc = 2,
    H264 = 3,
    PyroWave = 4,
};

enum class ChromaSubsampling : std::uint8_t {
    Yuv420 = 0,
    Yuv444 = 1,
};

enum class DisplayStrategyPreference : std::uint8_t {
    Auto = 0,
    VirtualDisplay = 1,
    PhysicalMonitor = 2,
};

enum class SoundStrategyPreference : std::uint8_t {
    Auto = 0,
    VirtualSink = 1,
    LoopbackShared = 2,
};

enum class SessionModePreference : std::uint8_t {
    Auto = 0,
    Game = 1,
    Desktop = 2,
};

enum class TelemetryHudMode : std::uint8_t {
    Off = 0,
    Compact = 1,
    Full = 2,
};

enum class StreamSettingsTier : std::uint8_t {
    Auto = 0,
    Global = 1,
    PerPc = 2,
    PerGame = 3,
    LiveSession = 4,
};

enum class LiveReconfigurePath : std::uint8_t {
    None = 0,
    FastPath1 = 1, // 0 ms atomic (bitrate, frame pacing)
    FastPath2 = 2, // In-place reconfigure (resolution, refresh, HDR, display, session mode)
    FastPath3 = 3, // Codec/chroma/audio switch or GameStream /resume reconnect
};

inline constexpr std::array<int, 11> kRefreshRateChoicesHz = {0,  30,  40,  45,  48, 60,
                                                              90, 120, 144, 165, 240};

// Canonical D-105 11-stop bitrate ladder (kbps; 0 = Auto).
inline constexpr std::array<int, 11> kBitrateChoicesKbps = {
    0, 5000, 10000, 20000, 35000, 50000, 80000, 100000, 150000, 200000, 250000};

inline constexpr bool isCanonicalBitrateKbps(int kbps) noexcept {
    for (const int stop : kBitrateChoicesKbps) {
        if (stop == kbps) { return true; }
    }
    return false;
}

inline constexpr std::string_view resolutionPresetWireToken(ResolutionPreset r) noexcept {
    switch (r) {
    case ResolutionPreset::R720p:
        return "720p";
    case ResolutionPreset::R1080p:
        return "1080p";
    case ResolutionPreset::R1440p:
        return "1440p";
    case ResolutionPreset::R4k:
        return "4k";
    case ResolutionPreset::Native:
        return "native";
    case ResolutionPreset::Auto:
    default:
        return "auto";
    }
}

inline ResolutionPreset parseResolutionPreset(std::string_view s) noexcept {
    if (s == "720p") { return ResolutionPreset::R720p; }
    if (s == "1080p") { return ResolutionPreset::R1080p; }
    if (s == "1440p") { return ResolutionPreset::R1440p; }
    if (s == "4k" || s == "4K" || s == "2160p") { return ResolutionPreset::R4k; }
    if (s == "native") { return ResolutionPreset::Native; }
    return ResolutionPreset::Auto;
}

inline ResolutionPreset resolutionPresetFromDimensions(int width, int height) noexcept {
    if (width <= 0 || height <= 0) { return ResolutionPreset::Auto; }
    if (width == 1280 && height == 720) { return ResolutionPreset::R720p; }
    if (width == 1920 && height == 1080) { return ResolutionPreset::R1080p; }
    if (width == 2560 && height == 1440) { return ResolutionPreset::R1440p; }
    if (width == 3840 && height == 2160) { return ResolutionPreset::R4k; }
    return ResolutionPreset::Native;
}

inline void dimensionsForResolutionPreset(ResolutionPreset preset, int& width,
                                          int& height) noexcept {
    switch (preset) {
    case ResolutionPreset::R720p:
        width = 1280;
        height = 720;
        break;
    case ResolutionPreset::R1080p:
        width = 1920;
        height = 1080;
        break;
    case ResolutionPreset::R1440p:
        width = 2560;
        height = 1440;
        break;
    case ResolutionPreset::R4k:
        width = 3840;
        height = 2160;
        break;
    case ResolutionPreset::Native:
    case ResolutionPreset::Auto:
    default:
        width = 0;
        height = 0;
        break;
    }
}

inline constexpr std::string_view pacingModeWireToken(FramePacingMode m) noexcept {
    switch (m) {
    case FramePacingMode::LowestLatency:
        return "lowest_latency";
    case FramePacingMode::Smooth:
        return "smooth";
    case FramePacingMode::Balanced:
    default:
        return "balanced";
    }
}

inline FramePacingMode parsePacingMode(std::string_view s) noexcept {
    if (s == "lowest_latency" || s == "lowestLatency") { return FramePacingMode::LowestLatency; }
    if (s == "smooth") { return FramePacingMode::Smooth; }
    return FramePacingMode::Balanced;
}

inline constexpr std::string_view hdrPreferenceWireToken(HdrPreference h) noexcept {
    switch (h) {
    case HdrPreference::On:
        return "hdr10";
    case HdrPreference::Off:
        return "sdr";
    case HdrPreference::Auto:
    default:
        return "auto";
    }
}

inline HdrPreference parseHdrPreference(std::string_view s) noexcept {
    if (s == "on" || s == "hdr10") { return HdrPreference::On; }
    if (s == "off" || s == "sdr") { return HdrPreference::Off; }
    return HdrPreference::Auto;
}

inline constexpr std::string_view codecPreferenceWireToken(CodecPreference c) noexcept {
    switch (c) {
    case CodecPreference::Av1:
        return "av1";
    case CodecPreference::Hevc:
        return "hevc";
    case CodecPreference::H264:
        return "h264";
    case CodecPreference::PyroWave:
        return "pyrowave";
    case CodecPreference::Auto:
    default:
        return "auto";
    }
}

inline CodecPreference parseCodecPreference(std::string_view s) noexcept {
    if (s == "av1") { return CodecPreference::Av1; }
    if (s == "hevc" || s == "h265") { return CodecPreference::Hevc; }
    if (s == "h264") { return CodecPreference::H264; }
    if (s == "pyrowave") { return CodecPreference::PyroWave; }
    return CodecPreference::Auto;
}

inline constexpr std::string_view chromaWireToken(ChromaSubsampling c) noexcept {
    return c == ChromaSubsampling::Yuv444 ? "444" : "420";
}

inline ChromaSubsampling parseChromaSubsampling(std::string_view s) noexcept {
    if (s == "444" || s == "4:4:4") { return ChromaSubsampling::Yuv444; }
    return ChromaSubsampling::Yuv420;
}

inline constexpr std::string_view displayStrategyWireToken(DisplayStrategyPreference d) noexcept {
    switch (d) {
    case DisplayStrategyPreference::VirtualDisplay:
        return "virtual";
    case DisplayStrategyPreference::PhysicalMonitor:
        return "physical";
    case DisplayStrategyPreference::Auto:
    default:
        return "auto";
    }
}

inline DisplayStrategyPreference parseDisplayStrategy(std::string_view s) noexcept {
    if (s == "virtual" || s == "virtual_display" || s == "virtualDisplay") {
        return DisplayStrategyPreference::VirtualDisplay;
    }
    if (s == "physical" || s == "physical_monitor" || s == "physicalMonitor" || s == "mirror") {
        return DisplayStrategyPreference::PhysicalMonitor;
    }
    return DisplayStrategyPreference::Auto;
}

inline constexpr std::string_view soundStrategyWireToken(SoundStrategyPreference s) noexcept {
    switch (s) {
    case SoundStrategyPreference::VirtualSink:
        return "virtual_sink";
    case SoundStrategyPreference::LoopbackShared:
        return "loopback_shared";
    case SoundStrategyPreference::Auto:
    default:
        return "auto";
    }
}

inline SoundStrategyPreference parseSoundStrategy(std::string_view s) noexcept {
    if (s == "virtual_sink" || s == "virtual") { return SoundStrategyPreference::VirtualSink; }
    if (s == "loopback_shared" || s == "shared") { return SoundStrategyPreference::LoopbackShared; }
    return SoundStrategyPreference::Auto;
}

inline constexpr std::string_view sessionModeWireToken(SessionModePreference m) noexcept {
    switch (m) {
    case SessionModePreference::Game:
        return "game";
    case SessionModePreference::Desktop:
        return "desktop";
    case SessionModePreference::Auto:
    default:
        return "auto";
    }
}

inline SessionModePreference parseSessionModePreference(std::string_view s) noexcept {
    if (s == "game") { return SessionModePreference::Game; }
    if (s == "desktop") { return SessionModePreference::Desktop; }
    return SessionModePreference::Auto;
}

inline constexpr std::string_view telemetryHudModeToken(TelemetryHudMode m) noexcept {
    switch (m) {
    case TelemetryHudMode::Compact:
        return "compact";
    case TelemetryHudMode::Full:
        return "full";
    case TelemetryHudMode::Off:
    default:
        return "off";
    }
}

inline TelemetryHudMode parseTelemetryHudMode(std::string_view s) noexcept {
    if (s == "compact") { return TelemetryHudMode::Compact; }
    if (s == "full") { return TelemetryHudMode::Full; }
    return TelemetryHudMode::Off;
}

inline constexpr std::string_view streamSettingsTierToken(StreamSettingsTier tier) noexcept {
    switch (tier) {
    case StreamSettingsTier::Global:
        return "global";
    case StreamSettingsTier::PerPc:
        return "pc";
    case StreamSettingsTier::PerGame:
        return "game";
    case StreamSettingsTier::LiveSession:
        return "session";
    case StreamSettingsTier::Auto:
    default:
        return "auto";
    }
}

inline constexpr bool pacingAllowsTearing(FramePacingMode m) noexcept {
    return m == FramePacingMode::LowestLatency;
}

inline int clampRefreshRateHz(int fps) noexcept {
    if (fps <= 0) { return 0; }
    return std::clamp(fps, 24, 480);
}

struct DisplayProbeSnapshot {
    int width = 1920;
    int height = 1080;
    int refreshHz = 60;
    bool hdr10 = false;
    int maxLuminanceNits = 0;
    bool chroma444Supported = false;
    bool av1Supported = false;
    bool hevcSupported = false;
    bool hdr10DecodeSupported = false;
    int maxAudioChannels = 8;

    bool operator==(const DisplayProbeSnapshot&) const = default;
};

// Concrete 10-knob Stream Settings (Tier 1 Global or resolved effective state).
struct StreamQuickSettings {
    ResolutionPreset resolution = ResolutionPreset::Auto;
    int maxWidth = 0;       // 0 = Auto (match display), or explicit px
    int maxHeight = 0;      // 0 = Auto
    int maxFps = 0;         // 0 = Auto, else 30|60|90|120|144|165|240 (up to 480)
    int maxBitrateKbps = 0; // 0 = Auto, else 5000..250000
    HdrPreference hdr = HdrPreference::Auto;
    FramePacingMode pacing = FramePacingMode::Balanced;
    CodecPreference codec = CodecPreference::Auto;
    ChromaSubsampling chroma = ChromaSubsampling::Yuv420;
    int audioChannels = 0; // 0 = Auto, 2 = Stereo, 6 = 5.1, 8 = 7.1
    SoundStrategyPreference soundStrategy = SoundStrategyPreference::Auto;
    DisplayStrategyPreference displayStrategy = DisplayStrategyPreference::Auto;
    SessionModePreference sessionMode = SessionModePreference::Auto;

    bool operator==(const StreamQuickSettings&) const = default;

    bool isDefaultAuto() const noexcept { return *this == StreamQuickSettings{}; }

    void syncDimensionsFromPreset() noexcept {
        if (resolution == ResolutionPreset::R720p || resolution == ResolutionPreset::R1080p ||
            resolution == ResolutionPreset::R1440p || resolution == ResolutionPreset::R4k) {
            dimensionsForResolutionPreset(resolution, maxWidth, maxHeight);
        } else if (resolution == ResolutionPreset::Auto) {
            maxWidth = 0;
            maxHeight = 0;
        }
    }

    void clamp() noexcept {
        if (maxWidth < 0) { maxWidth = 0; }
        if (maxHeight < 0) { maxHeight = 0; }
        if (resolution == ResolutionPreset::Auto && maxWidth > 0 && maxHeight > 0) {
            resolution = resolutionPresetFromDimensions(maxWidth, maxHeight);
        } else if (resolution != ResolutionPreset::Auto && resolution != ResolutionPreset::Native) {
            dimensionsForResolutionPreset(resolution, maxWidth, maxHeight);
        }
        maxFps = clampRefreshRateHz(maxFps);
        if (maxBitrateKbps != 0) { maxBitrateKbps = std::clamp(maxBitrateKbps, 5000, 250000); }
        if (audioChannels != 0 && audioChannels != 2 && audioChannels != 6 && audioChannels != 8) {
            audioChannels = 0;
        }
    }
};

// Sparse override record for Tier 2 (Per-PC), Tier 3 (Per-Game), or Tier 4 (Live Session).
// Unset fields inherit from the tier below.
struct StreamSettingsOverride {
    std::optional<ResolutionPreset> resolution;
    std::optional<int> maxWidth;
    std::optional<int> maxHeight;
    std::optional<int> maxFps;
    std::optional<HdrPreference> hdr;
    std::optional<int> maxBitrateKbps;
    std::optional<FramePacingMode> pacing;
    std::optional<CodecPreference> codec;
    std::optional<ChromaSubsampling> chroma;
    std::optional<int> audioChannels;
    std::optional<SoundStrategyPreference> soundStrategy;
    std::optional<DisplayStrategyPreference> displayStrategy;
    std::optional<SessionModePreference> sessionMode;

    bool operator==(const StreamSettingsOverride&) const = default;

    bool hasResolutionOverride() const noexcept {
        return resolution.has_value() || maxWidth.has_value() || maxHeight.has_value();
    }

    int overrideCount() const noexcept {
        int count = 0;
        if (hasResolutionOverride()) { ++count; }
        if (maxFps.has_value()) { ++count; }
        if (hdr.has_value()) { ++count; }
        if (maxBitrateKbps.has_value()) { ++count; }
        if (pacing.has_value()) { ++count; }
        if (codec.has_value()) { ++count; }
        if (chroma.has_value()) { ++count; }
        if (audioChannels.has_value()) { ++count; }
        if (soundStrategy.has_value()) { ++count; }
        if (displayStrategy.has_value()) { ++count; }
        if (sessionMode.has_value()) { ++count; }
        return count;
    }

    bool isEmpty() const noexcept { return overrideCount() == 0; }

    void clamp() noexcept {
        if (maxWidth.has_value() && *maxWidth < 0) { maxWidth = 0; }
        if (maxHeight.has_value() && *maxHeight < 0) { maxHeight = 0; }
        if (resolution.has_value()) {
            if (*resolution == ResolutionPreset::R720p || *resolution == ResolutionPreset::R1080p ||
                *resolution == ResolutionPreset::R1440p || *resolution == ResolutionPreset::R4k) {
                int w = 0;
                int h = 0;
                dimensionsForResolutionPreset(*resolution, w, h);
                maxWidth = w;
                maxHeight = h;
            } else if (*resolution == ResolutionPreset::Auto) {
                maxWidth = 0;
                maxHeight = 0;
            }
        } else if (maxWidth.has_value() && maxHeight.has_value()) {
            resolution = resolutionPresetFromDimensions(*maxWidth, *maxHeight);
        }
        if (maxFps.has_value()) { maxFps = clampRefreshRateHz(*maxFps); }
        if (maxBitrateKbps.has_value() && *maxBitrateKbps != 0) {
            maxBitrateKbps = std::clamp(*maxBitrateKbps, 5000, 250000);
        }
        if (audioChannels.has_value() && *audioChannels != 0 && *audioChannels != 2 &&
            *audioChannels != 6 && *audioChannels != 8) {
            audioChannels = 0;
        }
    }

    void mergeFrom(const StreamSettingsOverride& higher) noexcept {
        if (higher.hasResolutionOverride()) {
            resolution = higher.resolution;
            maxWidth = higher.maxWidth;
            maxHeight = higher.maxHeight;
        }
        if (higher.maxFps.has_value()) { maxFps = higher.maxFps; }
        if (higher.hdr.has_value()) { hdr = higher.hdr; }
        if (higher.maxBitrateKbps.has_value()) { maxBitrateKbps = higher.maxBitrateKbps; }
        if (higher.pacing.has_value()) { pacing = higher.pacing; }
        if (higher.codec.has_value()) { codec = higher.codec; }
        if (higher.chroma.has_value()) { chroma = higher.chroma; }
        if (higher.audioChannels.has_value()) { audioChannels = higher.audioChannels; }
        if (higher.soundStrategy.has_value()) { soundStrategy = higher.soundStrategy; }
        if (higher.displayStrategy.has_value()) { displayStrategy = higher.displayStrategy; }
        if (higher.sessionMode.has_value()) { sessionMode = higher.sessionMode; }
        clamp();
    }

    static StreamSettingsOverride diffFromBase(const StreamQuickSettings& base,
                                               const StreamQuickSettings& target) noexcept {
        StreamSettingsOverride out;
        if (target.resolution != base.resolution || target.maxWidth != base.maxWidth ||
            target.maxHeight != base.maxHeight) {
            out.resolution = target.resolution;
            out.maxWidth = target.maxWidth;
            out.maxHeight = target.maxHeight;
        }
        if (target.maxFps != base.maxFps) { out.maxFps = target.maxFps; }
        if (target.hdr != base.hdr) { out.hdr = target.hdr; }
        if (target.maxBitrateKbps != base.maxBitrateKbps) {
            out.maxBitrateKbps = target.maxBitrateKbps;
        }
        if (target.pacing != base.pacing) { out.pacing = target.pacing; }
        if (target.codec != base.codec) { out.codec = target.codec; }
        if (target.chroma != base.chroma) { out.chroma = target.chroma; }
        if (target.audioChannels != base.audioChannels) {
            out.audioChannels = target.audioChannels;
        }
        if (target.soundStrategy != base.soundStrategy) {
            out.soundStrategy = target.soundStrategy;
        }
        if (target.displayStrategy != base.displayStrategy) {
            out.displayStrategy = target.displayStrategy;
        }
        if (target.sessionMode != base.sessionMode) { out.sessionMode = target.sessionMode; }
        out.clamp();
        return out;
    }
};

struct StreamFieldProvenance {
    StreamSettingsTier resolution = StreamSettingsTier::Auto;
    StreamSettingsTier maxFps = StreamSettingsTier::Auto;
    StreamSettingsTier hdr = StreamSettingsTier::Auto;
    StreamSettingsTier maxBitrateKbps = StreamSettingsTier::Auto;
    StreamSettingsTier pacing = StreamSettingsTier::Auto;
    StreamSettingsTier codec = StreamSettingsTier::Auto;
    StreamSettingsTier chroma = StreamSettingsTier::Auto;
    StreamSettingsTier audioChannels = StreamSettingsTier::Auto;
    StreamSettingsTier soundStrategy = StreamSettingsTier::Auto;
    StreamSettingsTier displayStrategy = StreamSettingsTier::Auto;
    StreamSettingsTier sessionMode = StreamSettingsTier::Auto;

    bool operator==(const StreamFieldProvenance&) const = default;
};

struct SatelliteAutoBitrateRange {
    int floorMbps = 2;
    int startMbps = 15;
    int ceilingMbps = 150;

    bool operator==(const SatelliteAutoBitrateRange&) const = default;
};

inline SatelliteAutoBitrateRange estimateSatelliteAutoBitrateRange(int width, int height, int fps,
                                                                   CodecPreference codec,
                                                                   bool av1Supported,
                                                                   bool hevcSupported) noexcept {
    const double safeW = static_cast<double>(std::max(width, 320));
    const double safeH = static_cast<double>(std::max(height, 240));
    const double safeFps = static_cast<double>(std::clamp(fps, 24, 480));
    const bool isAuto = codec == CodecPreference::Auto;
    double bpp = 0.16;
    if (codec == CodecPreference::Av1 || (isAuto && av1Supported)) {
        bpp = 0.09;
    } else if (codec == CodecPreference::Hevc || (isAuto && hevcSupported)) {
        bpp = 0.11;
    } else if (codec == CodecPreference::PyroWave) {
        bpp = 0.24;
    }
    const double rawStart = (safeW * safeH * safeFps * bpp) / 1'000'000.0;
    const int startMbps = std::clamp(static_cast<int>(std::lround(rawStart)), 2, 150);
    const int ceilingMbps = std::clamp(startMbps * 3, startMbps, 150);
    return SatelliteAutoBitrateRange{2, startMbps, ceilingMbps};
}

struct ResolvedStreamSettings {
    StreamQuickSettings effective;
    StreamFieldProvenance source;
    DisplayProbeSnapshot display;

    // Concrete display/protocol-resolved targets when knobs are set to Auto.
    int resolvedWidth = 1920;
    int resolvedHeight = 1080;
    int resolvedFps = 60;
    bool resolvedHdr10 = false;
    CodecPreference resolvedCodec = CodecPreference::H264;
    int resolvedMoonlightBitrateKbps = 35000;
    SatelliteAutoBitrateRange resolvedSatelliteAutoBitrate{};
    int resolvedAudioChannels = 2;

    bool operator==(const ResolvedStreamSettings&) const = default;
};

// Dynamic Auto bitrate calculator for GameStream / Moonlight hosts (replaces
// the hardcoded 35000 kbps constant). Scales smoothly with pixel rate, codec
// efficiency, and 10-bit HDR10 headroom within [10000, 150000] kbps.
inline int computeMoonlightAutoBitrateKbps(int width, int height, int fps, CodecPreference codec,
                                           bool hdr10, bool chroma444 = false) noexcept {
    const double w = static_cast<double>(std::clamp(width > 0 ? width : 1920, 640, 7680));
    const double h = static_cast<double>(std::clamp(height > 0 ? height : 1080, 360, 4320));
    const double rate = static_cast<double>(std::clamp(fps > 0 ? fps : 60, 24, 360));
    // Anchor: 1920x1080@60 H.264 SDR ~= 20000 kbps.
    // Sublinear pixel-rate scaling (exponent 0.72) keeps 720p/800p crisp and
    // scales 1440p120 -> ~48 Mbps, 4K60 -> ~58 Mbps, 4K120 HDR -> ~105 Mbps.
    const double pixelRate = w * h * rate;
    constexpr double kBaselinePixelRate = 1920.0 * 1080.0 * 60.0;
    double kbps = 20000.0 * std::pow(pixelRate / kBaselinePixelRate, 0.72);

    if (codec == CodecPreference::Av1) {
        kbps *= 0.80;
    } else if (codec == CodecPreference::Hevc) {
        kbps *= 0.88;
    }
    if (hdr10) { kbps *= 1.15; }
    if (chroma444) { kbps *= 1.25; }

    // Round to nearest 1000 kbps and clamp safely.
    const int rounded = static_cast<int>(std::llround(kbps / 1000.0)) * 1000;
    return std::clamp(rounded, 10000, 150000);
}

// Host-advertised stream capabilities relevant to D-103 UI option gating and
// resolution clamping.
struct HostStreamCapabilitySummary {
    bool known = false;
    bool hdr10Supported = true;
    bool chroma444 = false;
    bool pyrowave = false;
    int virtualDisplayMaxWidth = 0;
    int virtualDisplayMaxHeight = 0;
    int virtualDisplayMaxRefreshHz = 0;
    int physicalMaxRefreshHz = 0;
    int maxEncoderWidth = 0;
    int maxEncoderHeight = 0;
    bool hasCodecList = false;
    bool codecAv1 = true;
    bool codecHevc = true;
    bool codecH264 = true;
    bool hasPacingList = false;
    bool pacingLowestLatency = true;
    bool pacingBalanced = true;
    bool pacingSmooth = true;
};

// Resolves the sparse 4-tier cascade (Global -> Per-PC -> Per-Game -> Live)
// against the active Play window's probed display capabilities (and optional
// host capability limits), tracking exact provenance per knob and computing
// concrete target resolution, FPS, HDR10, codec, audio channels, and auto
// Moonlight bitrate.
inline ResolvedStreamSettings
resolveStreamSettings(const DisplayProbeSnapshot& display, const StreamQuickSettings& globalRaw,
                      const std::optional<StreamSettingsOverride>& pcOverride = std::nullopt,
                      const std::optional<StreamSettingsOverride>& gameOverride = std::nullopt,
                      const std::optional<StreamSettingsOverride>& liveOverride = std::nullopt,
                      const HostStreamCapabilitySummary& hostCaps = {}) {
    ResolvedStreamSettings out;
    out.display = display;

    // Tier 1: clamp global defaults and tag any field deviating from built-in Auto.
    StreamQuickSettings global = globalRaw;
    global.clamp();

    out.effective = global;
    const StreamQuickSettings defaults{};
    if (global.resolution != defaults.resolution || global.maxWidth != defaults.maxWidth ||
        global.maxHeight != defaults.maxHeight) {
        out.source.resolution = StreamSettingsTier::Global;
    }
    if (global.maxFps != defaults.maxFps) { out.source.maxFps = StreamSettingsTier::Global; }
    if (global.hdr != defaults.hdr) { out.source.hdr = StreamSettingsTier::Global; }
    if (global.maxBitrateKbps != defaults.maxBitrateKbps) {
        out.source.maxBitrateKbps = StreamSettingsTier::Global;
    }
    if (global.pacing != defaults.pacing) { out.source.pacing = StreamSettingsTier::Global; }
    if (global.codec != defaults.codec) { out.source.codec = StreamSettingsTier::Global; }
    if (global.chroma != defaults.chroma) { out.source.chroma = StreamSettingsTier::Global; }
    if (global.audioChannels != defaults.audioChannels) {
        out.source.audioChannels = StreamSettingsTier::Global;
    }
    if (global.soundStrategy != defaults.soundStrategy) {
        out.source.soundStrategy = StreamSettingsTier::Global;
    }
    if (global.displayStrategy != defaults.displayStrategy) {
        out.source.displayStrategy = StreamSettingsTier::Global;
    }
    if (global.sessionMode != defaults.sessionMode) {
        out.source.sessionMode = StreamSettingsTier::Global;
    }

    // Sparse overlay helper: only present knobs overwrite the inherited value
    // and update the field's provenance tier.
    const auto applyLayer = [&](const std::optional<StreamSettingsOverride>& opt,
                                StreamSettingsTier tier) {
        if (!opt.has_value()) { return; }
        StreamSettingsOverride layer = *opt;
        layer.clamp();
        if (layer.hasResolutionOverride()) {
            out.effective.resolution = layer.resolution.value_or(ResolutionPreset::Auto);
            out.effective.maxWidth = layer.maxWidth.value_or(0);
            out.effective.maxHeight = layer.maxHeight.value_or(0);
            out.source.resolution = tier;
        }
        if (layer.maxFps.has_value()) {
            out.effective.maxFps = *layer.maxFps;
            out.source.maxFps = tier;
        }
        if (layer.hdr.has_value()) {
            out.effective.hdr = *layer.hdr;
            out.source.hdr = tier;
        }
        if (layer.maxBitrateKbps.has_value()) {
            out.effective.maxBitrateKbps = *layer.maxBitrateKbps;
            out.source.maxBitrateKbps = tier;
        }
        if (layer.pacing.has_value()) {
            out.effective.pacing = *layer.pacing;
            out.source.pacing = tier;
        }
        if (layer.codec.has_value()) {
            out.effective.codec = *layer.codec;
            out.source.codec = tier;
        }
        if (layer.chroma.has_value()) {
            out.effective.chroma = *layer.chroma;
            out.source.chroma = tier;
        }
        if (layer.audioChannels.has_value()) {
            out.effective.audioChannels = *layer.audioChannels;
            out.source.audioChannels = tier;
        }
        if (layer.soundStrategy.has_value()) {
            out.effective.soundStrategy = *layer.soundStrategy;
            out.source.soundStrategy = tier;
        }
        if (layer.displayStrategy.has_value()) {
            out.effective.displayStrategy = *layer.displayStrategy;
            out.source.displayStrategy = tier;
        }
        if (layer.sessionMode.has_value()) {
            out.effective.sessionMode = *layer.sessionMode;
            out.source.sessionMode = tier;
        }
    };

    // Apply Tier 2 (Per-PC), Tier 3 (Per-Game), and Tier 4 (Live Session) in order.
    applyLayer(pcOverride, StreamSettingsTier::PerPc);
    applyLayer(gameOverride, StreamSettingsTier::PerGame);
    applyLayer(liveOverride, StreamSettingsTier::LiveSession);
    out.effective.clamp();

    // Concrete target resolution & refresh rate (never clamps Auto to 120 Hz).
    const int dispW = display.width > 0 ? display.width : 1920;
    const int dispH = display.height > 0 ? display.height : 1080;
    const int dispHz = display.refreshHz >= 24 ? display.refreshHz : 60;

    if (out.effective.resolution == ResolutionPreset::Auto ||
        out.effective.resolution == ResolutionPreset::Native) {
        out.resolvedWidth = (out.effective.maxWidth > 0 && out.effective.maxHeight > 0)
                                ? out.effective.maxWidth
                                : dispW;
        out.resolvedHeight = (out.effective.maxWidth > 0 && out.effective.maxHeight > 0)
                                 ? out.effective.maxHeight
                                 : dispH;
    } else {
        out.resolvedWidth = out.effective.maxWidth > 0 ? out.effective.maxWidth : dispW;
        out.resolvedHeight = out.effective.maxHeight > 0 ? out.effective.maxHeight : dispH;
    }
    out.resolvedFps = out.effective.maxFps > 0 ? out.effective.maxFps : dispHz;

    // Resolve HDR10, video codec, audio channels, and auto Moonlight bitrate.
    if (out.effective.hdr == HdrPreference::Off) {
        out.resolvedHdr10 = false;
    } else if (out.effective.hdr == HdrPreference::On) {
        out.resolvedHdr10 = true;
    } else {
        out.resolvedHdr10 = display.hdr10;
    }

    // Clamp resolved video dimensions, refresh rate, and HDR10 against known
    // host capabilities so Auto / explicit choices never exceed encoder or
    // display bounds.
    if (hostCaps.known) {
        int capW = hostCaps.maxEncoderWidth;
        int capH = hostCaps.maxEncoderHeight;
        if (out.effective.displayStrategy != DisplayStrategyPreference::PhysicalMonitor &&
            hostCaps.virtualDisplayMaxWidth > 0 && hostCaps.virtualDisplayMaxHeight > 0) {
            capW = capW > 0 ? std::min(capW, hostCaps.virtualDisplayMaxWidth)
                            : hostCaps.virtualDisplayMaxWidth;
            capH = capH > 0 ? std::min(capH, hostCaps.virtualDisplayMaxHeight)
                            : hostCaps.virtualDisplayMaxHeight;
        }
        if (capW > 0 && out.resolvedWidth > capW) { out.resolvedWidth = capW; }
        if (capH > 0 && out.resolvedHeight > capH) { out.resolvedHeight = capH; }

        int capHz = 0;
        if (out.effective.displayStrategy == DisplayStrategyPreference::VirtualDisplay) {
            capHz = hostCaps.virtualDisplayMaxRefreshHz;
        } else if (out.effective.displayStrategy == DisplayStrategyPreference::PhysicalMonitor) {
            capHz = hostCaps.physicalMaxRefreshHz;
        } else {
            capHz = std::max(hostCaps.virtualDisplayMaxRefreshHz, hostCaps.physicalMaxRefreshHz);
        }
        if (capHz > 0 && out.resolvedFps > capHz) { out.resolvedFps = capHz; }
        if (!hostCaps.hdr10Supported) { out.resolvedHdr10 = false; }
    }

    if (out.effective.codec == CodecPreference::Auto) {
        const bool hostAv1 = !hostCaps.known || !hostCaps.hasCodecList || hostCaps.codecAv1;
        const bool hostHevc = !hostCaps.known || !hostCaps.hasCodecList || hostCaps.codecHevc;
        out.resolvedCodec = (display.av1Supported && hostAv1)     ? CodecPreference::Av1
                            : (display.hevcSupported && hostHevc) ? CodecPreference::Hevc
                                                                  : CodecPreference::H264;
    } else {
        out.resolvedCodec = out.effective.codec;
    }

    const int autoAudioChannels = (display.maxAudioChannels == 8)   ? 8
                                  : (display.maxAudioChannels == 6) ? 6
                                                                    : 2;
    out.resolvedAudioChannels =
        out.effective.audioChannels > 0 ? out.effective.audioChannels : autoAudioChannels;
    out.resolvedMoonlightBitrateKbps =
        out.effective.maxBitrateKbps > 0
            ? out.effective.maxBitrateKbps
            : computeMoonlightAutoBitrateKbps(out.resolvedWidth, out.resolvedHeight,
                                              out.resolvedFps, out.resolvedCodec, out.resolvedHdr10,
                                              out.effective.chroma == ChromaSubsampling::Yuv444);
    out.resolvedSatelliteAutoBitrate = estimateSatelliteAutoBitrateRange(
        out.resolvedWidth, out.resolvedHeight, out.resolvedFps, out.effective.codec,
        display.av1Supported, display.hevcSupported);
    return out;
}

inline LiveReconfigurePath classifyLiveReconfigurePath(const StreamQuickSettings& before,
                                                       const StreamQuickSettings& after,
                                                       bool isMoonlight) noexcept {
    if (before == after) { return LiveReconfigurePath::None; }

    const bool fast3Changed = before.codec != after.codec || before.chroma != after.chroma ||
                              before.audioChannels != after.audioChannels;
    const bool fast2Changed =
        before.resolution != after.resolution || before.maxWidth != after.maxWidth ||
        before.maxHeight != after.maxHeight || before.maxFps != after.maxFps ||
        before.hdr != after.hdr || before.displayStrategy != after.displayStrategy ||
        before.sessionMode != after.sessionMode;
    const bool bitrateChanged = before.maxBitrateKbps != after.maxBitrateKbps;
    const bool pacingChanged = before.pacing != after.pacing;
    const bool soundStrategyChanged = before.soundStrategy != after.soundStrategy;

    if (isMoonlight) {
        // On Moonlight/GameStream, only local frame pacing is 0 ms client-side;
        // every other change requires /resume + RTSP ANNOUNCE (Fast Path 3).
        if (fast3Changed || fast2Changed || bitrateChanged) {
            return LiveReconfigurePath::FastPath3;
        }
        return pacingChanged ? LiveReconfigurePath::FastPath1 : LiveReconfigurePath::None;
    }

    if (fast3Changed) { return LiveReconfigurePath::FastPath3; }
    if (fast2Changed) { return LiveReconfigurePath::FastPath2; }
    if (bitrateChanged || pacingChanged || soundStrategyChanged) {
        return LiveReconfigurePath::FastPath1;
    }
    return LiveReconfigurePath::None;
}

// Formats the live display summary string per D-103:
// e.g. "3840×2160 · 120 Hz · HDR10" or "1920×1080 · 60 Hz · SDR".
inline std::string formatDisplayProbeSummary(const DisplayProbeSnapshot& d) {
    const int w = d.width > 0 ? d.width : 1920;
    const int h = d.height > 0 ? d.height : 1080;
    const int hz = d.refreshHz >= 24 ? d.refreshHz : 60;
    std::string out = std::to_string(w) + "\xC3\x97" + std::to_string(h) + " \xC2\xB7 " +
                      std::to_string(hz) + " Hz \xC2\xB7 ";
    out += d.hdr10 ? "HDR10" : "SDR";
    return out;
}

// Precomputed per-option support flags for Stream Settings UI surfaces,
// intersecting local client capabilities with host-advertised limits.
struct StreamOptionSupport {
    bool resolution720p = true;
    bool resolution1080p = true;
    bool resolution1440p = true;
    bool resolution4k = true;
    int maxAllowedRefreshHz = 0; // 0 = unrestricted
    bool hdrOn = true;
    bool pacingLowestLatency = true;
    bool pacingBalanced = true;
    bool pacingSmooth = true;
    bool codecAv1 = true;
    bool codecHevc = true;
    bool codecH264 = true;
    bool codecPyrowave = false;
    bool chroma444 = false;

    constexpr bool refreshAllowed(int fps) const noexcept {
        return fps <= 0 || maxAllowedRefreshHz <= 0 || fps <= maxAllowedRefreshHz;
    }
};

inline StreamOptionSupport computeStreamOptionSupport(
    const DisplayProbeSnapshot& display, const HostStreamCapabilitySummary& host,
    DisplayStrategyPreference strategy, bool clientPyrowaveSupported = false) noexcept {
    StreamOptionSupport out{};
    if (host.known) {
        int maxW = host.maxEncoderWidth;
        int maxH = host.maxEncoderHeight;
        if (strategy != DisplayStrategyPreference::PhysicalMonitor &&
            host.virtualDisplayMaxWidth > 0 && host.virtualDisplayMaxHeight > 0) {
            maxW = maxW > 0 ? std::min(maxW, host.virtualDisplayMaxWidth)
                            : host.virtualDisplayMaxWidth;
            maxH = maxH > 0 ? std::min(maxH, host.virtualDisplayMaxHeight)
                            : host.virtualDisplayMaxHeight;
        }
        if (maxW > 0 && maxH > 0) {
            out.resolution720p = (1280 <= maxW && 720 <= maxH);
            out.resolution1080p = (1920 <= maxW && 1080 <= maxH);
            out.resolution1440p = (2560 <= maxW && 1440 <= maxH);
            out.resolution4k = (3840 <= maxW && 2160 <= maxH);
        }

        if (strategy == DisplayStrategyPreference::VirtualDisplay) {
            out.maxAllowedRefreshHz = host.virtualDisplayMaxRefreshHz;
        } else if (strategy == DisplayStrategyPreference::PhysicalMonitor) {
            out.maxAllowedRefreshHz = host.physicalMaxRefreshHz;
        } else {
            out.maxAllowedRefreshHz =
                std::max(host.virtualDisplayMaxRefreshHz, host.physicalMaxRefreshHz);
        }

        out.hdrOn = host.hdr10Supported;
        if (host.hasPacingList) {
            out.pacingLowestLatency = host.pacingLowestLatency;
            out.pacingBalanced = host.pacingBalanced;
            out.pacingSmooth = host.pacingSmooth;
        }
    }

    out.codecPyrowave = clientPyrowaveSupported && (!host.known || host.pyrowave);
    out.codecAv1 = display.av1Supported && (!host.known || !host.hasCodecList || host.codecAv1);
    out.codecHevc = display.hevcSupported && (!host.known || !host.hasCodecList || host.codecHevc);
    out.codecH264 = !host.known || !host.hasCodecList || host.codecH264;
    out.chroma444 = display.chroma444Supported && (!host.known || host.chroma444);
    return out;
}

} // namespace dish::screen
