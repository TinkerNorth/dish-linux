// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure typed C++20 DTOs shared across the streaming composer cluster
// (ScreenSessionRegistry, CastSessionCoordinator, MoonlightPlayCoordinator,
// PlayStateProjector, MultiStreamController, InputOwnershipCoordinator).
// ZERO QVariant*, ZERO tr(), ZERO QtGui/QtQuick/qml/ includes!

#pragma once

#include "Models/ScreenModels.h"
#include "core/reducer/MultiStreamSessionReducer.h"
#include "core/screen/ScreenDecisions.h"

#include <QList>
#include <QString>

#include <cstdint>
#include <optional>
#include <vector>

namespace dish::composer {

enum class ReconfigureNoticeKind : std::uint8_t {
    None = 0,
    AppliesOnNextLaunch,
    RestartStreamToApply,
};

struct BoundPadRecord {
    QString slotId;
    QString name;
};

struct ActivePlayTarget {
    QString satelliteConnId;
    QString moonlightHostUuid;
    std::uint32_t satelliteStreamId = 0U;
    bool satelliteHasVideo = false;
    bool isMoonlight = false;
    bool isSatellite = false;

    bool operator==(const ActivePlayTarget&) const = default;
};

struct ScreenPcRecord {
    models::ScreenStateDto lastState;
    bool hasScreenState = false;
    QList<models::ScreenAppDto> rememberedApps;
    // Protocol v8 Multi-Stream & Cast state
    QList<models::ScreenDisplayDto> displays;
    models::VirtualDisplayDriverDto vdd;
    bool virtualDisplayAvailable = false;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    int activeViewerCount = 0;
    int activeVideoStreams = 0;
    int otherActiveVideoStreams = 0;
    bool canJoinActiveStream = false;
    bool canStartSeparateScreen = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    QString separateScreenReason;
    QString virtualDisplayUnavailableReason;
    QString callerRole = QStringLiteral("guest");
    QList<models::MultiStreamInfoDto> multiStreams;
    QList<models::MultiStreamSessionSummaryDto> sessions;
    QList<models::StreamRosterEntryDto> roster;
    bool isAdmin = false;
    bool panicMuteGuests = false;
    QString activeMultiStreamId;
    std::int64_t activeMultiStreamCreatedAtMs = 0;
    QString activeMultiStreamDisplayId;
    bool activeMultiStreamHasVideo = false;
    bool activeMultiStreamHasAudio = false;
    QString activeMultiStreamAudioRoute;
    QString activeMultiStreamInputPolicy;
    QString castOverlayMode = QStringLiteral("intro");
    QString lastRequestedCastTargetId;
    QString lastRequestedCastTargetName;
    std::optional<QString> pendingPlayAppId;
    std::optional<QString> closingAppId;
    std::int64_t closingStartedMs = 0;
    std::optional<QString> stillRunningAppId;
    QString stillRunningAppName;
    std::int64_t stillRunningUntilMs = 0;
    std::int64_t soundFailedUntilMs = 0;
    std::int64_t soundOffUntilMs = 0;
    bool mutedLocally = false;
    models::CastTargetsDto castTargets;
    bool hasCastTargets = false;
    bool scanningTargets = false;
    bool targetFetchInFlight = false;
    dish::screen::PlayEndKind localPictureEnd = dish::screen::PlayEndKind::None;
    std::int64_t localEndingSinceMs = 0;
    bool grantedThisRun = false;
    bool grantWithdrawn = false;
    std::uint64_t lastSoundEndingEpoch = 0ULL;
    std::optional<std::uint32_t> lastRequestedEpoch;
    std::uint32_t writesInFlight = 0U;
};

struct PcRecordView {
    QString connectionId;
    QString name;
    QString address;
    bool live = false;
    bool isMoonlight = false;
    QString moonlightVendor;
    bool moonlightDiscovered = false;
    QString moonlightMacAddress;
    QString moonlightLastAppId;
    QString moonlightLastAppName;
    bool screenGrantedNow = false;
    bool grantedThisRun = false;
    bool rememberedGranted = false;
    bool hasScreenState = false;
    models::ScreenStateDto lastState;
    QList<models::ScreenAppDto> rememberedApps;
    std::optional<QString> closingAppId;
    std::optional<QString> stillRunningAppId;
    QString stillRunningAppName;
    bool stillRunningTransient = false;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool mutedLocally = false;
    models::CastTargetsDto castTargets;
    bool hasCastTargets = false;
    bool scanningTargets = false;
    QString castOverlayMode;
    bool supportsMultiStream = false;
    reducer::MultiStreamPcState msState;
    reducer::DerivedPlayCta cta;
    QList<models::ScreenDisplayDto> displays;
    models::VirtualDisplayDriverDto vdd;
    QList<models::MultiStreamInfoDto> multiStreams;
    QList<models::MultiStreamSessionSummaryDto> sessions;
    QList<models::StreamRosterEntryDto> roster;
    QString activeMultiStreamId;
    bool isAdmin = false;
    bool panicMuteGuests = false;
    bool hasOtherViewer = false;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    int activeViewerCount = 0;
    bool canJoinActiveStream = false;
    bool canStartSeparateScreen = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    QString separateScreenReason;
    QString virtualDisplayUnavailableReason;
    bool canWake = false;
    bool waking = false;
    bool wakeStillWaiting = false;
    bool wakeTimedOut = false;
    dish::screen::ScreenSnapshot snapshot;
    dish::screen::PlayStatus playStatus;
    dish::screen::PlayCardActions playActions;
    dish::screen::ScreenGrantVerdict grantVerdict = dish::screen::ScreenGrantVerdict::NotConnected;
};

struct ActivePlayView {
    bool open = false;
    bool isMoonlight = false;
    bool isSatellite = false;
    bool reconnecting = false;
    QString connectionId;
    QString pcName;
    QString appId;
    QString appKind;
    QString appName;
    bool appIsDesktop = true;
    bool appStarting = false;
    bool hasFirstFrame = false;
    bool viewerStalled = false;
    bool cannotCapture = false;
    bool closingApp = false;
    bool appStillRunning = false;
    QString stillRunningAppId;
    QString stillRunningAppName;
    bool stillRunningTransient = false;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool mutedLocally = false;
    bool userLocalSoundMuted = false;
    bool hostSoundSupported = true;
    bool audioReceiving = false;
    bool soundPlaying = false;
    QString soundBackend;
    int soundChannels = 0;
    int soundCapturedChannels = 0;
    int soundBitrateKbps = 0;
    QString soundStrategyActive;
    bool soundStrategyLockedByHost = false;
    bool soundRecovering = false;
    double hostSoundPeriodMs = 0.0;
    QString soundOutputName;
    int soundMaxChannels = 2;
    int soundWaitingFrames = 0;
    int soundWantedFrames = 0;
    int soundUnderruns = 0;
    QString audioPlace;
    QString audioCastName;
    QString audioRoute;
    dish::screen::PlayPillSoundAction pillSoundAction = dish::screen::PlayPillSoundAction::None;
    bool hdrActive = false;
    int hdrMaxLuminanceNits = 1000;
    int hdrMinLuminanceTenThousandths = 0;
    int hdrMaxCll = 0;
    int hdrMaxFall = 0;
    QString codec;
    QString captureStrategy;
    QString inputMode;
    bool cursorSeparate = false;
    bool supportsMultiStream = false;
    QString activeMultiStreamId;
    int viewerCount = 0;
    bool isAdmin = false;
    bool panicMuteGuests = false;
    QString reconfigureStatus;
    ReconfigureNoticeKind reconfigureNoticeKind = ReconfigureNoticeKind::None;
    QString diagnosticKind;
    dish::screen::TelemetryHudInput telemetryInput;
};

} // namespace dish::composer
