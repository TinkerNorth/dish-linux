// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns lock-free 14-field ScreenTelemetryMailbox publication, host/stream
// telemetry metadata merging, and the 2 Hz 5-sample rolling packet-loss window.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/VideoFrameSurface.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace dish::composer {

struct StreamDescriptorMetadata {
    dish::screen::ScreenCodec codec = dish::screen::ScreenCodec::Unknown;
    dish::screen::ScreenHdrProfile hdr = dish::screen::ScreenHdrProfile::Unknown;
    dish::screen::HostDisplayStrategy displayMode = dish::screen::HostDisplayStrategy::Unknown;
    dish::screen::HostDisplayStrategy strategyActive = dish::screen::HostDisplayStrategy::Unknown;
    dish::screen::HostSoundStrategy soundStrategyActive = dish::screen::HostSoundStrategy::Unknown;
    std::uint32_t virtualRefreshHz = 0U;
    std::uint32_t videoWidth = 0U;
    std::uint32_t videoHeight = 0U;
    bool softwareEncoder = false;
    std::string encoderBackend;
};

class StreamTelemetryCollector {
  public:
    StreamTelemetryCollector() = default;

    const dish::screen::ScreenTelemetryMailbox& mailbox() const noexcept { return mailbox_; }
    dish::screen::ScreenTelemetrySnapshot snapshot() const { return mailbox_.read(); }

    const StreamDescriptorMetadata& metadata() const noexcept { return metadata_; }
    bool hasLossSample() const noexcept { return hasLossSample_; }
    double rollingLossPercent() const noexcept { return rollingLossPercent_; }

    void reset() noexcept;

    // Merges host capability metadata + stream descriptor + stream telemetry overrides.
    void updateMetadata(const std::optional<models::CapabilitiesDto>& hostCaps,
                        const models::ScreenStateDto& state);

    // Advances the 5-sample (2.5 s at 2 Hz) rolling packet-loss window.
    void recordLossSample(std::uint64_t shown, std::uint64_t lost) noexcept;

    // Publishes the current counters + picture stats + metadata to the mailbox.
    void publish(const dish::screen::ViewerCounters* counters,
                 const source::screen::PictureStats& pictureStats, bool videoHdr10) noexcept;

    // Copies the latest remote cursor shape from `counters` into `frameExchange`
    // whenever `version()` advances.
    static void syncCursorMailbox(const dish::screen::ViewerCounters* counters,
                                  source::screen::VideoFrameExchange& frameExchange,
                                  std::uint32_t& lastSyncedVer) noexcept;

  private:
    struct LossSample {
        std::uint64_t shown = 0ULL;
        std::uint64_t lost = 0ULL;
    };

    dish::screen::ScreenTelemetryMailbox mailbox_;
    StreamDescriptorMetadata metadata_;
    std::array<LossSample, 5> lossHistory_{};
    std::size_t lossHistoryCount_ = 0U;
    std::size_t lossHistoryHead_ = 0U;
    bool hasLossSample_ = false;
    double rollingLossPercent_ = 0.0;
};

} // namespace dish::composer
