// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns D-103/D-110 4-tier Video & Audio settings cascade, display topology
// probing, bounded async off-GUI PipeWire default-sink probing, domain-isolated
// Video vs Audio Save/Reset, and wire serialization (ZERO tr(), ZERO QVariantMap).

#pragma once

#include "Models/ScreenModels.h"
#include "composer/MultiStreamTypes.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/reducer/AudioVideoSettingsReducer.h"
#include "core/screen/StreamQuickSettings.h"
#include "source/net/PeerLinkProbe.h"
#include "source/screen/AudioOutputProbeSource.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/system/DisplayTopologySource.h"

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <cstdint>
#include <memory>
#include <optional>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source {
class StreamQuickSettingsStore;
} // namespace dish::source

namespace dish::composer {

struct HostStreamCapabilitiesView {
    bool known = false;
    bool liveReconfigureSupported = true;
    QStringList codecs;
    bool chroma444 = false;
    bool pyrowave = false;
    bool hdr10Supported = true;
    int virtualDisplayMaxWidth = 0;
    int virtualDisplayMaxHeight = 0;
    int virtualDisplayMaxRefreshHz = 0;
    int physicalMaxRefreshHz = 0;
    int maxEncoderWidth = 0;
    int maxEncoderHeight = 0;
    QStringList pacingModes;
};

class AudioVideoSettingsController : public QObject {
    Q_OBJECT

  public:
    AudioVideoSettingsController(net::WifiConnectionManager* wifi,
                                 source::StreamQuickSettingsStore* store,
                                 const source::screen::VideoCapabilities* videoCaps,
                                 QObject* parent = nullptr,
                                 source::system::IDisplayTopologyPort* displayTopology = nullptr,
                                 source::network::LinkTypeProbeFn linkProbe = {},
                                 source::screen::AudioOutputProbeSource::ProbeFn audioProbeFn = {});
    ~AudioVideoSettingsController() override;

    AudioVideoSettingsController(const AudioVideoSettingsController&) = delete;
    AudioVideoSettingsController& operator=(const AudioVideoSettingsController&) = delete;

    // Tracks the Play window's active display object (QScreen* from GUI callers).
    void setActivePlayScreen(QObject* screenObj);
    QObject* activePlayScreen() const noexcept;
    dish::screen::DisplayProbeSnapshot currentDisplayProbe() const;

    // Async bounded (<= 250 ms) off-GUI PipeWire default-sink probe results.
    void refreshAudioOutputProbeAsync();
    QString probedAudioOutputName() const { return audioProbe_.name(); }
    int probedAudioOutputChannels() const noexcept { return audioProbe_.channels(); }

    std::optional<models::HostScreenCapabilitiesDto> hostScreenCapsFor(const QString& pcId) const;
    HostStreamCapabilitiesView hostStreamCapabilitiesFor(const QString& pcId) const;

    // 4-tier cascade accessors & mutators.
    dish::screen::StreamQuickSettings quickSettings() const;
    void setQuickSettings(const dish::screen::StreamQuickSettings& settings,
                          const QString& activePcId, const QString& activeAppId);
    dish::screen::ResolvedStreamSettings resolvedStreamSettingsFor(const QString& pcId = QString(),
                                                                   const QString& appId = QString(),
                                                                   bool includeLive = false) const;

    std::optional<dish::screen::StreamSettingsOverride> pcStreamOverride(const QString& pcId) const;
    void setPcStreamOverride(const QString& pcId,
                             const dish::screen::StreamSettingsOverride& overrideVal);
    void resetPcStreamOverride(const QString& pcId);
    bool hasPcStreamOverride(const QString& pcId) const;

    std::optional<dish::screen::StreamSettingsOverride>
    gameStreamOverride(const QString& pcId, const QString& appId) const;
    void setGameStreamOverride(const QString& pcId, const QString& appId,
                               const dish::screen::StreamSettingsOverride& overrideVal);
    void resetGameStreamOverride(const QString& pcId, const QString& appId);
    bool hasGameStreamOverride(const QString& pcId, const QString& appId) const;

    std::optional<dish::screen::StreamSettingsOverride> liveSessionOverride() const {
        return liveSessionOverride_;
    }
    void clearLiveSessionOverride();

    // Domain-isolated D-110 Live Video & Live Audio mutations.
    void applyLiveStreamSettings(const dish::screen::StreamSettingsOverride& patch,
                                 const QString& activePcId, const QString& activeAppId);
    void applyLiveVideoSettings(const dish::screen::StreamSettingsOverride& videoPatch,
                                const QString& activePcId, const QString& activeAppId);
    void applyLiveAudioSettings(const dish::screen::StreamSettingsOverride& audioPatch,
                                const QString& activePcId, const QString& activeAppId);
    void resetLiveStreamSettings(const QString& activePcId, const QString& activeAppId);
    void resetLiveVideoSettings(const QString& activePcId, const QString& activeAppId);
    void resetLiveAudioSettings(const QString& activePcId, const QString& activeAppId);

    bool saveLiveSettingsForGame(const QString& pcId, const QString& appId);
    bool saveLiveSettingsForPc(const QString& pcId);
    bool saveLiveVideoForGame(const QString& pcId, const QString& appId);
    bool saveLiveVideoForPc(const QString& pcId);
    bool saveLiveAudioForGame(const QString& pcId, const QString& appId);
    bool saveLiveAudioForPc(const QString& pcId);

    void removePc(const QString& pcId);
    void migratePcId(const QString& oldId, const QString& newId);

    // Reconfigure status/notice pill state (enum-typed; PlayUiController formats strings).
    QString reconfigureStatus() const { return reconfigureStatus_; }
    ReconfigureNoticeKind reconfigureNoticeKind() const noexcept { return reconfigureNoticeKind_; }
    void beginReconfigure(const QString& status);
    void finishReconfigure(ReconfigureNoticeKind notice = ReconfigureNoticeKind::None);
    bool tickReconfigureTimeouts();

    // Wire builders (pure / stateless where possible).
    models::ViewerOfferDto buildViewerOffer(const QString& connectionId, int mediaPort,
                                            const std::string& saltHex) const;
    static QJsonObject
    serializeQuickSettingsJson(const dish::screen::ResolvedStreamSettings& resolved,
                               bool clientChroma444Supported);
    static models::ScreenWriteRequest
    buildLiveQuickSettingsWrite(const dish::screen::ResolvedStreamSettings& resolved,
                                bool clientChroma444Supported, bool streamHasVideo = true);
    static moonrtsp::StreamConfig
    buildMoonlightStreamConfig(const dish::screen::ResolvedStreamSettings& resolved,
                               const source::screen::VideoCapabilities& videoCaps);

  Q_SIGNALS:
    void displayCapabilitiesChanged();
    void streamSettingsChanged();
    void liveSettingsChanged(const dish::screen::ResolvedStreamSettings& before,
                             const dish::screen::ResolvedStreamSettings& after);

  private:
    void onDisplayTopologyChanged();

    net::WifiConnectionManager* wifi_ = nullptr;
    source::StreamQuickSettingsStore* store_ = nullptr;
    const source::screen::VideoCapabilities* videoCaps_ = nullptr;
    std::unique_ptr<source::system::IDisplayTopologyPort> ownedDisplayTopology_;
    source::system::IDisplayTopologyPort* displayTopology_ = nullptr;
    source::network::LinkTypeProbeFn linkProbe_;

    std::optional<dish::screen::StreamSettingsOverride> liveSessionOverride_;
    QString reconfigureStatus_;
    ReconfigureNoticeKind reconfigureNoticeKind_ = ReconfigureNoticeKind::None;
    std::int64_t reconfigureStartedMs_ = 0;
    std::int64_t reconfigureNoticeUntilMs_ = 0;

    source::screen::AudioOutputProbeSource audioProbe_;
};

} // namespace dish::composer
