// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Canonical D-95 14-field per-stage screen telemetry snapshot and lock-free
// seqlock mailbox (contracts/screen-telemetry.json). Pure Qt-free C++20;
// zero mutexes and zero heap allocations on hot paths.

#pragma once

#include "core/thread/Seqlock.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>

namespace dish::screen {

enum class ScreenCodec : std::uint8_t { Unknown = 0, H264 = 1, Hevc = 2, Av1 = 3, PyroWave = 4 };

enum class ScreenHdrProfile : std::uint8_t { Unknown = 0, Sdr = 1, Hdr10 = 2 };

enum class HostDisplayStrategy : std::uint8_t {
    Unknown = 0,
    Auto = 1,
    VirtualDriverEncode = 2,
    VirtualCapture = 3,
    PhysicalMirror = 4,
};

enum class HostSoundStrategy : std::uint8_t {
    Unknown = 0,
    Auto = 1,
    VirtualSink = 2,
    LoopbackShared = 3,
};

inline constexpr std::string_view screenCodecName(ScreenCodec codec) noexcept {
    switch (codec) {
    case ScreenCodec::H264:
        return "h264";
    case ScreenCodec::Hevc:
        return "hevc";
    case ScreenCodec::Av1:
        return "av1";
    case ScreenCodec::PyroWave:
        return "pyrowave";
    case ScreenCodec::Unknown:
        break;
    }
    return {};
}

inline constexpr ScreenCodec parseScreenCodec(std::string_view wire) noexcept {
    if (wire == "h264" || wire == "avc") { return ScreenCodec::H264; }
    if (wire == "hevc" || wire == "h265") { return ScreenCodec::Hevc; }
    if (wire == "av1") { return ScreenCodec::Av1; }
    if (wire == "pyrowave") { return ScreenCodec::PyroWave; }
    return ScreenCodec::Unknown;
}

inline constexpr std::string_view screenHdrProfileName(ScreenHdrProfile hdr) noexcept {
    switch (hdr) {
    case ScreenHdrProfile::Sdr:
        return "sdr";
    case ScreenHdrProfile::Hdr10:
        return "hdr10";
    case ScreenHdrProfile::Unknown:
        break;
    }
    return {};
}

inline constexpr ScreenHdrProfile parseScreenHdrProfile(std::string_view wire) noexcept {
    if (wire == "sdr") { return ScreenHdrProfile::Sdr; }
    if (wire == "hdr10") { return ScreenHdrProfile::Hdr10; }
    return ScreenHdrProfile::Unknown;
}

inline constexpr std::string_view hostDisplayStrategyName(HostDisplayStrategy strategy) noexcept {
    switch (strategy) {
    case HostDisplayStrategy::Auto:
        return "auto";
    case HostDisplayStrategy::VirtualDriverEncode:
        return "virtual_driver_encode";
    case HostDisplayStrategy::VirtualCapture:
        return "virtual_capture";
    case HostDisplayStrategy::PhysicalMirror:
        return "physical_mirror";
    case HostDisplayStrategy::Unknown:
        break;
    }
    return {};
}

inline constexpr HostDisplayStrategy parseHostDisplayStrategy(std::string_view wire) noexcept {
    if (wire == "auto") { return HostDisplayStrategy::Auto; }
    if (wire == "virtual_driver_encode") { return HostDisplayStrategy::VirtualDriverEncode; }
    if (wire == "virtual_capture") { return HostDisplayStrategy::VirtualCapture; }
    if (wire == "physical_mirror") { return HostDisplayStrategy::PhysicalMirror; }
    return HostDisplayStrategy::Unknown;
}

inline constexpr std::string_view hostSoundStrategyName(HostSoundStrategy strategy) noexcept {
    switch (strategy) {
    case HostSoundStrategy::Auto:
        return "auto";
    case HostSoundStrategy::VirtualSink:
        return "virtual_sink";
    case HostSoundStrategy::LoopbackShared:
        return "loopback_shared";
    case HostSoundStrategy::Unknown:
        break;
    }
    return {};
}

inline constexpr HostSoundStrategy parseHostSoundStrategy(std::string_view wire) noexcept {
    if (wire == "auto") { return HostSoundStrategy::Auto; }
    if (wire == "virtual_sink") { return HostSoundStrategy::VirtualSink; }
    if (wire == "loopback_shared") { return HostSoundStrategy::LoopbackShared; }
    return HostSoundStrategy::Unknown;
}

// Computes hostQueueUs = max(0, captureAgeUs - captureUs - encodeUs) when the
// host measured at least one of captureUs or encodeUs; returns 0 (unmeasured)
// for pre-D-95 hosts that leave both 10-us stage fields at zero.
inline constexpr std::uint32_t computeHostQueueUs(std::uint32_t captureAgeUs,
                                                  std::uint32_t captureUs,
                                                  std::uint32_t encodeUs) noexcept {
    if (captureUs == 0U && encodeUs == 0U) { return 0U; }
    const std::uint64_t stages =
        static_cast<std::uint64_t>(captureUs) + static_cast<std::uint64_t>(encodeUs);
    if (static_cast<std::uint64_t>(captureAgeUs) <= stages) { return 0U; }
    return static_cast<std::uint32_t>(static_cast<std::uint64_t>(captureAgeUs) - stages);
}

inline constexpr std::int32_t kLossUnmeasured = -1;
inline constexpr std::size_t kEncoderNameCapacity = 96U;

// Trivially copyable lock-free payload carried inside ScreenTelemetryMailbox.
struct ScreenTelemetryPod {
    // Canonical 14 fields (contracts/screen-telemetry.json).
    std::uint32_t captureUs = 0U;
    std::uint32_t encodeUs = 0U;
    std::uint32_t hostQueueUs = 0U;
    std::uint32_t networkRttUs = 0U;
    std::uint32_t clientDecodeUs = 0U;
    std::uint32_t clientPipelineUs = 0U;
    std::uint32_t fps = 0U;
    std::uint64_t bitrateBps = 0ULL;
    std::int32_t lossPerMillionRaw = kLossUnmeasured;
    ScreenCodec codec = ScreenCodec::Unknown;
    ScreenHdrProfile hdr = ScreenHdrProfile::Unknown;
    HostDisplayStrategy displayMode = HostDisplayStrategy::Unknown;
    HostDisplayStrategy strategyActive = HostDisplayStrategy::Unknown;
    HostSoundStrategy soundStrategyActive = HostSoundStrategy::Unknown;

    // Client-side presentation and descriptor extras.
    std::uint32_t renderUs = 0U;
    std::uint32_t jitterUs = 0U;
    std::uint64_t framesDropped = 0ULL;
    std::uint32_t virtualRefreshHz = 0U;
    std::uint32_t videoWidth = 0U;
    std::uint32_t videoHeight = 0U;
    std::uint8_t hdrActive = 0U;
    std::uint8_t softwareEncoder = 0U;
    std::uint8_t encoderNameLen = 0U;
    std::array<char, kEncoderNameCapacity> encoderName{};

    void setEncoderName(std::string_view name) noexcept {
        const std::size_t n = std::min(name.size(), kEncoderNameCapacity);
        encoderName.fill('\0');
        if (n > 0U) { std::memcpy(encoderName.data(), name.data(), n); }
        encoderNameLen = static_cast<std::uint8_t>(n);
    }

    std::string_view encoderNameView() const noexcept {
        const std::size_t n =
            std::min<std::size_t>(encoderNameLen, static_cast<std::size_t>(kEncoderNameCapacity));
        return {encoderName.data(), n};
    }
};

static_assert(std::is_trivially_copyable_v<ScreenTelemetryPod>,
              "ScreenTelemetryPod must stay trivially copyable for lock-free AtomicWords");

// Public value snapshot returned to UI, Diagnostics, and Thread B's Play HUD.
struct ScreenTelemetrySnapshot {
    // Canonical 14 fields from contracts/screen-telemetry.json.
    std::uint32_t captureUs = 0U;
    std::uint32_t encodeUs = 0U;
    std::uint32_t hostQueueUs = 0U;
    std::uint32_t networkRttUs = 0U;
    std::uint32_t clientDecodeUs = 0U;
    std::uint32_t clientPipelineUs = 0U;
    std::uint32_t fps = 0U;
    std::uint64_t bitrateBps = 0ULL;
    std::optional<std::uint32_t> lossPerMillion;
    ScreenCodec codec = ScreenCodec::Unknown;
    ScreenHdrProfile hdr = ScreenHdrProfile::Unknown;
    HostDisplayStrategy displayMode = HostDisplayStrategy::Unknown;
    HostDisplayStrategy strategyActive = HostDisplayStrategy::Unknown;
    HostSoundStrategy soundStrategyActive = HostSoundStrategy::Unknown;

    // Client-side extensions.
    std::uint32_t decodeUs = 0U; // alias of clientDecodeUs
    std::uint32_t renderUs = 0U; // clientPipelineUs - clientDecodeUs (clamped >= 0)
    std::uint32_t jitterUs = 0U;
    std::uint64_t framesDropped = 0ULL;
    std::uint32_t virtualRefreshHz = 0U;
    std::uint32_t videoWidth = 0U;
    std::uint32_t videoHeight = 0U;
    bool hdrActive = false;
    bool softwareEncoder = false;
    std::string encoderBackend;

    static ScreenTelemetrySnapshot fromPod(const ScreenTelemetryPod& pod) {
        ScreenTelemetrySnapshot snap;
        snap.captureUs = pod.captureUs;
        snap.encodeUs = pod.encodeUs;
        snap.hostQueueUs = pod.hostQueueUs;
        snap.networkRttUs = pod.networkRttUs;
        snap.clientDecodeUs = pod.clientDecodeUs;
        snap.clientPipelineUs = pod.clientPipelineUs;
        snap.fps = pod.fps;
        snap.bitrateBps = pod.bitrateBps;
        if (pod.lossPerMillionRaw >= 0) {
            snap.lossPerMillion = static_cast<std::uint32_t>(pod.lossPerMillionRaw);
        }
        snap.codec = pod.codec;
        snap.hdr = pod.hdr;
        snap.displayMode = pod.displayMode;
        snap.strategyActive = pod.strategyActive;
        snap.soundStrategyActive = pod.soundStrategyActive;
        snap.decodeUs = pod.clientDecodeUs;
        snap.renderUs = pod.renderUs;
        snap.jitterUs = pod.jitterUs;
        snap.framesDropped = pod.framesDropped;
        snap.virtualRefreshHz = pod.virtualRefreshHz;
        snap.videoWidth = pod.videoWidth;
        snap.videoHeight = pod.videoHeight;
        snap.hdrActive = pod.hdrActive != 0U || pod.hdr == ScreenHdrProfile::Hdr10;
        snap.softwareEncoder = pod.softwareEncoder != 0U;
        const std::string_view enc = pod.encoderNameView();
        snap.encoderBackend.assign(enc.data(), enc.size());
        return snap;
    }

    double rttMs() const noexcept { return static_cast<double>(networkRttUs) / 1000.0; }
    double jitterMs() const noexcept { return static_cast<double>(jitterUs) / 1000.0; }
    double lossPct() const noexcept {
        return lossPerMillion.has_value() ? (static_cast<double>(*lossPerMillion) / 10'000.0) : 0.0;
    }
    double bitrateKbps() const noexcept { return static_cast<double>(bitrateBps) / 1000.0; }
    std::string_view codecName() const noexcept { return screenCodecName(codec); }
    std::string_view hdrName() const noexcept { return screenHdrProfileName(hdr); }
    std::string_view displayModeName() const noexcept {
        return hostDisplayStrategyName(displayMode);
    }
    std::string_view strategyActiveName() const noexcept {
        return hostDisplayStrategyName(strategyActive);
    }
    std::string_view soundStrategyActiveName() const noexcept {
        return hostSoundStrategyName(soundStrategyActive);
    }
};

// Lock-free seqlock mailbox for publishing and reading ScreenTelemetryPod
// without taking any mutex or allocating memory on either writer or reader.
class ScreenTelemetryMailbox {
  public:
    ScreenTelemetryMailbox() noexcept { words_.store(ScreenTelemetryPod{}); }
    ScreenTelemetryMailbox(const ScreenTelemetryMailbox&) = delete;
    ScreenTelemetryMailbox& operator=(const ScreenTelemetryMailbox&) = delete;

    void publish(const ScreenTelemetryPod& pod) noexcept {
        lock_.beginWrite();
        words_.store(pod);
        lock_.endWrite();
    }

    void reset() noexcept { publish(ScreenTelemetryPod{}); }

    // Non-blocking single-shot consistent read attempt.
    bool tryReadPod(ScreenTelemetryPod& out) const noexcept {
        return lock_.read([&] { out = words_.load(); });
    }

    // Consistent seqlock read: retries with yield if a writer is mid-update so a
    // torn snapshot is never returned.
    ScreenTelemetryPod readPod() const noexcept {
        ScreenTelemetryPod out{};
        for (int attempt = 0;; ++attempt) {
            if (tryReadPod(out)) { return out; }
            if (attempt >= 8) { std::this_thread::yield(); }
        }
    }

    ScreenTelemetrySnapshot read() const { return ScreenTelemetrySnapshot::fromPod(readPod()); }

  private:
    thread::Seqlock lock_;
    thread::AtomicWords<ScreenTelemetryPod> words_;
};

} // namespace dish::screen
