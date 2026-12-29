// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless typed view projectors for Protocol 6/7/8 screen, Multi-Stream, and
// Moonlight Play state. Consumes pure const snapshots + DisplayProbeSnapshot
// (ZERO WaylandVideoHints.h, ZERO QtGui, ZERO QVariant*, ZERO tr()).

#pragma once

#include "composer/MediaPipelineSupervisor.h"
#include "composer/MultiStreamTypes.h"
#include "core/moonlight/MoonlightWire.h"

#include <QString>

#include <cstdint>
#include <optional>
#include <string>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::moon {
class MoonlightManager;
} // namespace dish::source::moon

namespace dish::composer {

class AudioVideoSettingsController;
class InputOwnershipCoordinator;
class PowerLifecycleBridge;

struct MoonlightPlayProjectionInput {
    bool open = false;
    QString hostUuid;
    QString appId;
    QString appName;
    QString pcName;
    bool hdrActive = false;
    moonwire::HdrMetadata hdrMeta{};
    bool reconfiguring = false;
    const dish::screen::ViewerCounters* counters = nullptr;
};

struct ActivePlayProjectionContext {
    const net::WifiConnectionManager* wifi = nullptr;
    const MediaPipelineSupervisor* media = nullptr;
    const AudioVideoSettingsController* settings = nullptr;
    const InputOwnershipCoordinator* input = nullptr;
    const PowerLifecycleBridge* power = nullptr;
    const ScreenPcRecord* satelliteRecord = nullptr;
    QString satellitePcName;
    QString sleepResumePcName;
    dish::screen::ScreenSnapshot satelliteSnapshot;
    bool satelliteSupportsMultiStream = false;
    MoonlightPlayProjectionInput moonlight;
    std::int64_t nowMs = 0;
};

dish::screen::ScreenSnapshot buildScreenSnapshot(const net::WifiConnectionManager* wifi,
                                                 const QString& connectionId,
                                                 const ScreenPcRecord* rec,
                                                 const std::string& viewerTagHex);

reducer::MultiStreamPcState
buildMultiStreamPcState(const QString& connectionId, const ScreenPcRecord* rec,
                        const dish::screen::ScreenSnapshot& snap, bool speaksV8,
                        const MediaPipelineSupervisor::ActiveStream* activeStream);

dish::screen::HostPipelineDecision
buildHostPipelineDecision(const net::WifiConnectionManager* wifi, const QString& connectionId,
                          const ScreenPcRecord* rec, const dish::screen::ScreenSnapshot& snap);

void fillSatellitePcRecordView(PcRecordView& out, const net::WifiConnectionManager* wifi,
                               const QString& id, const QString& name, const QString& address,
                               bool live, const ScreenPcRecord* rec,
                               const std::string& viewerTagHex,
                               const MediaPipelineSupervisor::ActiveStream* activeStream,
                               const PowerLifecycleBridge* power, std::int64_t nowMs);

ActivePlayView projectActivePlayView(const ActivePlayProjectionContext& ctx);

} // namespace dish::composer
