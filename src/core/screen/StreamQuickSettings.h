// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Canonical 6-control Stream Quick Settings model (D-101):
//   1. Resolution & refresh (Auto | 720p60 | 1080p60 | 1080p120 | 1440p60 | 1440p120 | 4K60 | 4K120
//   | Native)
//   2. Bitrate limit        (Auto = 0, or 5..250 Mbps in kbps)
//   3. HDR                  (Auto | Off)
//   4. Frame pacing         (Lowest latency | Balanced | Smooth)
//   5. Codec                (Auto | AV1 | HEVC | H.264 | PyroWave)
//   6. Sound format         (Auto | Stereo | 5.1 | 7.1)
//
// Auto by default everywhere — zero technical setup required out of the box.

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace dish::screen {

enum class FramePacingMode : std::uint8_t {
    LowestLatency = 0,
    Balanced = 1,
    Smooth = 2,
};

enum class HdrPreference : std::uint8_t {
    Auto = 0,
    Off = 1,
};

enum class CodecPreference : std::uint8_t {
    Auto = 0,
    Av1 = 1,
    Hevc = 2,
    H264 = 3,
    PyroWave = 4,
};

enum class TelemetryHudMode : std::uint8_t {
    Off = 0,
    Compact = 1,
    Full = 2,
};

struct StreamQuickSettings {
    int maxWidth = 0;       // 0 = Auto (match display)
    int maxHeight = 0;      // 0 = Auto
    int maxFps = 0;         // 0 = Auto
    int maxBitrateKbps = 0; // 0 = Auto, else 5000..250000
    HdrPreference hdr = HdrPreference::Auto;
    FramePacingMode pacing = FramePacingMode::Balanced;
    CodecPreference codec = CodecPreference::Auto;
    int audioChannels = 0; // 0 = Auto, 2 = Stereo, 6 = 5.1, 8 = 7.1

    bool operator==(const StreamQuickSettings&) const = default;

    bool isDefaultAuto() const noexcept { return *this == StreamQuickSettings{}; }

    void clamp() noexcept {
        if (maxWidth < 0) { maxWidth = 0; }
        if (maxHeight < 0) { maxHeight = 0; }
        if (maxFps < 0) { maxFps = 0; }
        if (maxBitrateKbps != 0) { maxBitrateKbps = std::clamp(maxBitrateKbps, 5000, 250000); }
        if (audioChannels != 0 && audioChannels != 2 && audioChannels != 6 && audioChannels != 8) {
            audioChannels = 0;
        }
    }
};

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
    return h == HdrPreference::Off ? "off" : "auto";
}

inline HdrPreference parseHdrPreference(std::string_view s) noexcept {
    return s == "off" ? HdrPreference::Off : HdrPreference::Auto;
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

inline constexpr bool pacingAllowsTearing(FramePacingMode m) noexcept {
    return m == FramePacingMode::LowestLatency;
}

} // namespace dish::screen
