// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free decision table for Protocol 6 screen, sound and apps matching
// every row of dish-design/docs/states/play-states.md (A1..A34, "One status,
// now before then", "From the wire to the words", "From an act to the wire",
// and "When a sound ends").

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::screen {

enum class PlaceOn : std::uint8_t { None, Self, Other, Cast };
enum class AudioRoute : std::uint8_t { Unknown, Picture, Device, Off };
enum class AppRunState : std::uint8_t { Starting, Running };
enum class EndedWhat : std::uint8_t { Unknown, Picture, Sound };

enum class PlayEndKind : std::uint8_t {
    None,
    AppClosed,      // appExited, closed
    CouldNotStart,  // launchFailed, 404 unknownApp
    CouldNotShow,   // captureFailed, encoderFailed, viewerFailed, 422 nothingPlayable, local decode
                    // fail
    ConnectionLost, // viewerLost, sessionClosed, unreachable during viewing
    Stopped,        // stopped, disabledByHost, unknown reason
    AdminStopped,   // adminStopped (ERR-WIRE-13: terminal StayDown, zero auto-rejoin)
    TakenOver,      // takenOver (never shown as status of its own)
    Shutdown,       // shutdown (falls back to PC connection state)
    Restarted,      // restarted (stream replacement, not an ending)
};

enum class SoundEndNotice : std::uint8_t {
    None,
    TakenOver,      // "Another device took the sound"
    CouldNotPlay,   // "Couldn't play the sound"
    ConnectionLost, // "Sound connection lost"
    Stopped,        // "Sound stopped"
};

enum class ScreenGrantVerdict : std::uint8_t {
    Allowed,
    OffOnPc,      // disabledByHost
    NotSupported, // host.screen.supported == false or notSupported
    NotAvailable, // backendUnavailable or unknown deny reason
    NeedsUpdate,  // host.screen absent (older Satellite)
    NotConnected, // PC not connected / not paired
};

enum class PcConnectionIssue : std::uint8_t {
    Connected,
    Faltering,       // Stopped responding
    NotConnected,    // Paired and ready to connect
    Connecting,      // Connecting...
    Busy,            // PC is busy -> Try again
    ConnectionLost,  // Connection lost -> Reconnect now
    Offline,         // Offline (no fix)
    NeedsPairing,    // Needs pairing -> Pair again
    IdentityChanged, // Security identity changed -> Pair again
    UpdateSatellite, // Update needed -> How to update
    UpdateDish,      // Update needed -> Update Dish
};

enum class PlayStatusKind : std::uint8_t {
    StoppedResponding,
    NotConnected,
    Connecting,
    PcBusy,
    PcConnectionLost,
    Offline,
    NeedsPairing,
    IdentityChanged,
    UpdateSatellite,
    UpdateDish,
    ScreenOffOnPc,
    ScreenNotSupported,
    ScreenNotAvailable,
    NeedsSatelliteUpdate,
    Starting,
    ShowingHere,     // A34: desktop play surface showing picture here
    OnCastTv,        // A7: On <TV name>
    OnAnotherDevice, // A5: On another device
    CouldNotStart,
    CouldNotShow,
    StreamConnectionLost,
    Stopped,
    AdminStopped,
    AppClosed,
    Ready,
};

enum class PlayStatusMark : std::uint8_t { Ring, Dot, Spinner, Triangle, Cross };
enum class PlayStatusTone : std::uint8_t { Muted, Primary, OnSurface, Success, Warning, Error };

struct PlayStatus {
    PlayStatusKind kind = PlayStatusKind::Ready;
    PlayStatusMark mark = PlayStatusMark::Ring;
    PlayStatusTone markTone = PlayStatusTone::Primary;
    PlayStatusTone textTone = PlayStatusTone::Muted;
    bool tilesEnabled = true;
    std::string castName;
};

struct PlayCardActions {
    bool showStop = false;
    bool stopEnabled = false;
    bool showSoundHere = false;
    bool soundHereEnabled = false;
    bool soundHereActive = false;
    bool soundOffEverywhere = false; // struck speaker glyph on desktop
    bool soundNotSupported = false;
};

// Pure snapshot of one PC's screen state for decision functions.
struct ScreenSnapshot {
    PcConnectionIssue connection = PcConnectionIssue::NotConnected;
    bool screenGrantAsked = false;
    bool screenGranted = false;
    std::string screenDenyReason;
    bool capabilitiesKnown = false;
    bool hostScreenPresent = false;
    bool hostScreenSupported = false;
    bool hostSoundKnown = false;
    bool hostSoundSupported = true;
    bool hasPendingStart = false; // user pressed a tile while connecting / not connected

    bool hasState = false;
    bool hasCurrentApp = false;
    std::string currentAppId;
    AppRunState currentAppState = AppRunState::Running;

    PlaceOn videoOn = PlaceOn::None;
    std::string videoCastTarget;
    std::string videoCastName;
    bool videoCastSentBySelf = false;

    PlaceOn audioOn = PlaceOn::None;
    AudioRoute audioRoute = AudioRoute::Picture;

    bool hasStream = false;
    std::uint32_t streamId = 0U;
    bool streamBelongsToThisViewer = false;
    bool streamHasVideo = false;
    bool streamHasAudio = false;

    bool hasEnded = false;
    EndedWhat endedWhat = EndedWhat::Unknown;
    std::string endedReason;

    // Client-side local picture ending (e.g. 404 unknownApp, 422 nothingPlayable,
    // decoder failure) not reported by the host.
    PlayEndKind localPictureEnd = PlayEndKind::None;
};

// Sparse delta write for POST /api/screen ("From an act to the wire").
// Unset optionals are omitted from JSON.
struct SparseScreenWrite {
    std::optional<std::string> app;
    std::optional<std::string> video; // "self" | "none" | "cast:<id>"
    std::optional<std::string> audio; // "picture" | "self" | "none"
    bool needsViewer = false;
    bool keepStream = false;

    bool isEmpty() const noexcept {
        return !app.has_value() && !video.has_value() && !audio.has_value();
    }
    bool operator==(const SparseScreenWrite&) const = default;
};

enum class PlayAct : std::uint8_t {
    TapTileOrPlayApp,
    ShowHere,
    ShowOnCast,
    StopPicture,
    LeavePlaySurface, // Back / close play window / local decode failure
    SoundHereOn,
    SoundHereOff, // or Sound with the screen / With the screen
    SoundOff,
    SystemStoppedSound,        // unplug, MPRIS pause, tray stop, local audio fail
    OtherPcTookSoundOrPicture, // stop sound held alone on this PC
    ReleaseForeignViewer,      // state says self for a viewer tag we do not hold
};

enum class ViewerStep : std::uint8_t {
    Idle,
    StartOrKeep,          // open or keep media receiver for state.stream
    ReopenNewStream,      // stream id changed -> replace media receiver
    ReleaseForeignViewer, // state claims self with unknown viewerTag -> send release write
    Stop,                 // state has no stream for us -> close media receiver
};

inline PlaceOn parsePlaceOn(std::string_view value) noexcept {
    if (value == "self") { return PlaceOn::Self; }
    if (value == "other") { return PlaceOn::Other; }
    if (value == "cast") { return PlaceOn::Cast; }
    return PlaceOn::None;
}

inline AudioRoute parseAudioRoute(std::string_view value) noexcept {
    if (value == "picture") { return AudioRoute::Picture; }
    if (value == "device") { return AudioRoute::Device; }
    if (value == "none") { return AudioRoute::Off; }
    return AudioRoute::Unknown;
}

inline EndedWhat parseEndedWhat(std::string_view value) noexcept {
    if (value == "picture") { return EndedWhat::Picture; }
    if (value == "sound") { return EndedWhat::Sound; }
    return EndedWhat::Unknown;
}

inline PlayEndKind playEndKindOf(std::string_view reason) noexcept {
    if (reason.empty()) { return PlayEndKind::None; }
    if (reason == "appExited" || reason == "closed") { return PlayEndKind::AppClosed; }
    if (reason == "launchFailed" || reason == "unknownApp") { return PlayEndKind::CouldNotStart; }
    if (reason == "captureFailed" || reason == "encoderFailed" || reason == "viewerFailed" ||
        reason == "nothingPlayable") {
        return PlayEndKind::CouldNotShow;
    }
    if (reason == "viewerLost" || reason == "sessionClosed") { return PlayEndKind::ConnectionLost; }
    if (reason == "adminStopped") { return PlayEndKind::AdminStopped; }
    if (reason == "takenOver") { return PlayEndKind::TakenOver; }
    if (reason == "shutdown") { return PlayEndKind::Shutdown; }
    if (reason == "restarted") { return PlayEndKind::Restarted; }
    // stopped, disabledByHost, or any unknown reason read as Stopped.
    return PlayEndKind::Stopped;
}

inline SoundEndNotice soundEndNoticeFor(std::string_view reason) noexcept {
    if (reason.empty() || reason == "restarted") { return SoundEndNotice::None; }
    if (reason == "takenOver") { return SoundEndNotice::TakenOver; }
    if (reason == "captureFailed" || reason == "encoderFailed" || reason == "viewerFailed" ||
        reason == "nothingPlayable") {
        return SoundEndNotice::CouldNotPlay;
    }
    if (reason == "viewerLost" || reason == "sessionClosed") {
        return SoundEndNotice::ConnectionLost;
    }
    return SoundEndNotice::Stopped;
}

inline ScreenGrantVerdict screenGrantVerdictFor(const ScreenSnapshot& s) noexcept {
    if (s.connection != PcConnectionIssue::Connected &&
        s.connection != PcConnectionIssue::Faltering) {
        return ScreenGrantVerdict::NotConnected;
    }
    if (s.screenGranted) { return ScreenGrantVerdict::Allowed; }
    if (s.screenGrantAsked) {
        if (s.screenDenyReason == "disabledByHost") { return ScreenGrantVerdict::OffOnPc; }
        if (s.screenDenyReason == "notSupported") { return ScreenGrantVerdict::NotSupported; }
        return ScreenGrantVerdict::NotAvailable;
    }
    if (s.capabilitiesKnown) {
        if (!s.hostScreenPresent) { return ScreenGrantVerdict::NeedsUpdate; }
        if (!s.hostScreenSupported) { return ScreenGrantVerdict::NotSupported; }
    }
    return ScreenGrantVerdict::NotAvailable;
}

// Effective picture/audio placement treating a foreign viewer (e.g. after app
// restart with a stale viewerTag) as nowhere until released ("From the wire to
// the words").
inline PlaceOn effectiveVideoOn(const ScreenSnapshot& s) noexcept {
    if (s.videoOn == PlaceOn::Self && s.hasStream && !s.streamBelongsToThisViewer) {
        return PlaceOn::None;
    }
    return s.videoOn;
}

inline PlaceOn effectiveAudioOn(const ScreenSnapshot& s) noexcept {
    if (s.audioOn == PlaceOn::Self && s.hasStream && !s.streamBelongsToThisViewer) {
        return PlaceOn::None;
    }
    return s.audioOn;
}

// "One status, now before then" priority ladder (play-states.md).
inline PlayStatus playStatusFor(const ScreenSnapshot& s, bool isDesktop = true) {
    PlayStatus out;
    // 1. Session falters / PC connection issues.
    switch (s.connection) {
    case PcConnectionIssue::Faltering:
        return PlayStatus{PlayStatusKind::StoppedResponding,
                          PlayStatusMark::Triangle,
                          PlayStatusTone::Warning,
                          PlayStatusTone::Warning,
                          false,
                          {}};
    case PcConnectionIssue::NotConnected:
        if (s.hasPendingStart) {
            return PlayStatus{PlayStatusKind::Starting,
                              PlayStatusMark::Spinner,
                              PlayStatusTone::Primary,
                              PlayStatusTone::Muted,
                              true,
                              {}};
        }
        return PlayStatus{PlayStatusKind::NotConnected,
                          PlayStatusMark::Ring,
                          PlayStatusTone::Muted,
                          PlayStatusTone::Muted,
                          true,
                          {}};
    case PcConnectionIssue::Connecting:
        if (s.hasPendingStart) {
            return PlayStatus{PlayStatusKind::Starting,
                              PlayStatusMark::Spinner,
                              PlayStatusTone::Primary,
                              PlayStatusTone::Muted,
                              true,
                              {}};
        }
        return PlayStatus{PlayStatusKind::Connecting,
                          PlayStatusMark::Spinner,
                          PlayStatusTone::Primary,
                          PlayStatusTone::Muted,
                          true,
                          {}};
    case PcConnectionIssue::Busy:
        return PlayStatus{PlayStatusKind::PcBusy,
                          PlayStatusMark::Triangle,
                          PlayStatusTone::Warning,
                          PlayStatusTone::Warning,
                          false,
                          {}};
    case PcConnectionIssue::ConnectionLost:
        return PlayStatus{PlayStatusKind::PcConnectionLost,
                          PlayStatusMark::Cross,
                          PlayStatusTone::Error,
                          PlayStatusTone::Error,
                          false,
                          {}};
    case PcConnectionIssue::Offline:
        return PlayStatus{PlayStatusKind::Offline,
                          PlayStatusMark::Ring,
                          PlayStatusTone::Muted,
                          PlayStatusTone::Muted,
                          false,
                          {}};
    case PcConnectionIssue::NeedsPairing:
        return PlayStatus{PlayStatusKind::NeedsPairing,
                          PlayStatusMark::Triangle,
                          PlayStatusTone::Warning,
                          PlayStatusTone::Warning,
                          false,
                          {}};
    case PcConnectionIssue::IdentityChanged:
        return PlayStatus{PlayStatusKind::IdentityChanged,
                          PlayStatusMark::Cross,
                          PlayStatusTone::Error,
                          PlayStatusTone::Error,
                          false,
                          {}};
    case PcConnectionIssue::UpdateSatellite:
        return PlayStatus{PlayStatusKind::UpdateSatellite,
                          PlayStatusMark::Triangle,
                          PlayStatusTone::Warning,
                          PlayStatusTone::Warning,
                          false,
                          {}};
    case PcConnectionIssue::UpdateDish:
        return PlayStatus{PlayStatusKind::UpdateDish,
                          PlayStatusMark::Triangle,
                          PlayStatusTone::Warning,
                          PlayStatusTone::Warning,
                          false,
                          {}};
    case PcConnectionIssue::Connected:
        break;
    }

    // 2. Screen grant refusals.
    if (!s.screenGranted) {
        switch (screenGrantVerdictFor(s)) {
        case ScreenGrantVerdict::OffOnPc:
            return PlayStatus{PlayStatusKind::ScreenOffOnPc,
                              PlayStatusMark::Triangle,
                              PlayStatusTone::Warning,
                              PlayStatusTone::Warning,
                              false,
                              {}};
        case ScreenGrantVerdict::NotSupported:
            return PlayStatus{PlayStatusKind::ScreenNotSupported,
                              PlayStatusMark::Ring,
                              PlayStatusTone::Muted,
                              PlayStatusTone::Muted,
                              false,
                              {}};
        case ScreenGrantVerdict::NeedsUpdate:
            return PlayStatus{PlayStatusKind::NeedsSatelliteUpdate,
                              PlayStatusMark::Ring,
                              PlayStatusTone::Muted,
                              PlayStatusTone::Muted,
                              false,
                              {}};
        case ScreenGrantVerdict::NotAvailable:
        case ScreenGrantVerdict::NotConnected:
        case ScreenGrantVerdict::Allowed:
            return PlayStatus{PlayStatusKind::ScreenNotAvailable,
                              PlayStatusMark::Triangle,
                              PlayStatusTone::Warning,
                              PlayStatusTone::Warning,
                              false,
                              {}};
        }
    }

    // 3. What is true now: starting -> showing here (desktop A34) -> on TV -> on another device.
    if (s.hasPendingStart || (s.hasCurrentApp && s.currentAppState == AppRunState::Starting)) {
        return PlayStatus{PlayStatusKind::Starting,
                          PlayStatusMark::Spinner,
                          PlayStatusTone::Primary,
                          PlayStatusTone::Muted,
                          true,
                          {}};
    }

    const PlaceOn videoOn = effectiveVideoOn(s);
    if (isDesktop && videoOn == PlaceOn::Self) {
        return PlayStatus{PlayStatusKind::ShowingHere,
                          PlayStatusMark::Dot,
                          PlayStatusTone::Success,
                          PlayStatusTone::OnSurface,
                          true,
                          {}};
    }
    if (videoOn == PlaceOn::Cast) {
        return PlayStatus{PlayStatusKind::OnCastTv,
                          PlayStatusMark::Dot,
                          PlayStatusTone::Success,
                          PlayStatusTone::OnSurface,
                          true,
                          s.videoCastName};
    }
    if (videoOn == PlaceOn::Other) {
        return PlayStatus{PlayStatusKind::OnAnotherDevice,
                          PlayStatusMark::Dot,
                          PlayStatusTone::Success,
                          PlayStatusTone::OnSurface,
                          true,
                          {}};
    }

    // 4. Picture ending (only while picture is nowhere; sound endings never appear on the card).
    PlayEndKind endKind = s.localPictureEnd;
    if (endKind == PlayEndKind::None && s.hasEnded && s.endedWhat == EndedWhat::Picture) {
        endKind = playEndKindOf(s.endedReason);
    }
    switch (endKind) {
    case PlayEndKind::CouldNotStart:
        return PlayStatus{PlayStatusKind::CouldNotStart,
                          PlayStatusMark::Cross,
                          PlayStatusTone::Error,
                          PlayStatusTone::Error,
                          true,
                          {}};
    case PlayEndKind::CouldNotShow:
        return PlayStatus{PlayStatusKind::CouldNotShow,
                          PlayStatusMark::Cross,
                          PlayStatusTone::Error,
                          PlayStatusTone::Error,
                          true,
                          {}};
    case PlayEndKind::ConnectionLost:
        return PlayStatus{PlayStatusKind::StreamConnectionLost,
                          PlayStatusMark::Cross,
                          PlayStatusTone::Error,
                          PlayStatusTone::Error,
                          true,
                          {}};
    case PlayEndKind::Stopped:
        return PlayStatus{PlayStatusKind::Stopped,
                          PlayStatusMark::Ring,
                          PlayStatusTone::Muted,
                          PlayStatusTone::Muted,
                          true,
                          {}};
    case PlayEndKind::AdminStopped:
        return PlayStatus{PlayStatusKind::AdminStopped,
                          PlayStatusMark::Ring,
                          PlayStatusTone::Muted,
                          PlayStatusTone::Muted,
                          true,
                          {}};
    case PlayEndKind::AppClosed:
        return PlayStatus{PlayStatusKind::AppClosed,
                          PlayStatusMark::Ring,
                          PlayStatusTone::Muted,
                          PlayStatusTone::Muted,
                          true,
                          {}};
    case PlayEndKind::None:
    case PlayEndKind::TakenOver:
    case PlayEndKind::Shutdown:
    case PlayEndKind::Restarted:
        break;
    }

    // 5. Default ready.
    out.kind = PlayStatusKind::Ready;
    out.mark = PlayStatusMark::Ring;
    out.markTone = PlayStatusTone::Primary;
    out.textTone = PlayStatusTone::Muted;
    out.tilesEnabled = true;
    return out;
}

// "Where the picture and the sound are" table (play-states.md).
inline PlayCardActions playCardActionsFor(const ScreenSnapshot& s, bool isDesktop = true) noexcept {
    PlayCardActions out;
    const bool reachable = s.connection == PcConnectionIssue::Connected ||
                           s.connection == PcConnectionIssue::Faltering;
    if (!reachable || !s.screenGranted) { return out; }

    const bool interactive = s.connection == PcConnectionIssue::Connected;
    const bool soundSupported = !s.hostSoundKnown || s.hostSoundSupported;
    const PlaceOn videoOn = effectiveVideoOn(s);
    const PlaceOn audioOn = effectiveAudioOn(s);
    const bool soundHeldHereAlone = (audioOn == PlaceOn::Self) && (videoOn != PlaceOn::Self);
    const bool soundOffEverywhere = (videoOn != PlaceOn::None) && (s.audioRoute == AudioRoute::Off);

    out.soundOffEverywhere = soundOffEverywhere;
    out.soundNotSupported = !soundSupported;

    if (videoOn == PlaceOn::None) {
        if (soundHeldHereAlone) {
            out.showSoundHere = true;
            out.soundHereActive = true;
            out.soundHereEnabled = interactive && soundSupported;
        }
        return out;
    }

    if (videoOn == PlaceOn::Self) {
        if (!isDesktop) { return out; }
        out.showStop = true;
        out.stopEnabled = interactive;
        // A34: "Here (desktop Play window)" -> Stop alone when sound is with the
        // picture here; Sound here + Stop when sound is off everywhere or on
        // another device.
        const bool soundMissingFromHere =
            soundOffEverywhere || (audioOn == PlaceOn::Other) ||
            (s.audioRoute == AudioRoute::Device && audioOn != PlaceOn::Self);
        if (soundMissingFromHere) {
            out.showSoundHere = true;
            out.soundHereActive = false;
            out.soundHereEnabled = interactive && soundSupported;
        }
        return out;
    }

    // Picture on another device or on a Cast TV.
    out.showStop = true;
    out.stopEnabled = interactive;
    out.showSoundHere = true;
    out.soundHereActive = soundHeldHereAlone;
    out.soundHereEnabled = interactive && soundSupported;
    return out;
}

// "From an act to the wire" (play-states.md): builds the exact M1 sparse delta
// payload for POST /api/screen.
inline SparseScreenWrite screenWriteFor(PlayAct act, const ScreenSnapshot& s,
                                        std::string_view appOrTarget = {}, bool isTv = false) {
    SparseScreenWrite w;
    const PlaceOn videoOn = effectiveVideoOn(s);
    const bool routeOff = s.audioRoute == AudioRoute::Off;

    switch (act) {
    case PlayAct::TapTileOrPlayApp:
        if (!appOrTarget.empty()) { w.app = std::string(appOrTarget); }
        if (videoOn == PlaceOn::None || isTv) {
            w.video = "self";
            w.needsViewer = true;
            w.keepStream = s.hasStream && s.streamBelongsToThisViewer;
            if (routeOff) { w.audio = "picture"; }
        }
        return w;

    case PlayAct::ShowHere:
        if (!s.hasCurrentApp) { w.app = "desktop"; }
        w.video = "self";
        w.needsViewer = true;
        w.keepStream = s.hasStream && s.streamBelongsToThisViewer;
        if (routeOff) { w.audio = "picture"; }
        return w;

    case PlayAct::ShowOnCast:
        if (!s.hasCurrentApp) { w.app = "desktop"; }
        if (!appOrTarget.empty()) { w.video = std::string(appOrTarget); }
        return w;

    case PlayAct::StopPicture:
    case PlayAct::LeavePlaySurface:
        w.video = "none";
        return w;

    case PlayAct::SoundHereOn:
        if (!s.hasCurrentApp) { w.app = "desktop"; }
        w.audio = "self";
        w.needsViewer = true;
        w.keepStream = s.hasStream && s.streamBelongsToThisViewer;
        return w;

    case PlayAct::SoundHereOff:
        w.audio = "picture";
        return w;

    case PlayAct::SoundOff:
    case PlayAct::SystemStoppedSound:
        w.audio = "none";
        return w;

    case PlayAct::OtherPcTookSoundOrPicture:
        w.video = "none";
        w.audio = "none";
        return w;

    case PlayAct::ReleaseForeignViewer:
        if (s.videoOn == PlaceOn::Self) { w.video = "none"; }
        if (s.audioOn == PlaceOn::Self && s.videoOn != PlaceOn::Self) { w.audio = "none"; }
        return w;
    }
    return w;
}

// Decides what the local media receiver should do given the latest ScreenState
// and the stream id currently open (0 if none).
inline ViewerStep viewerStepFor(const ScreenSnapshot& s, std::uint32_t activeStreamId) noexcept {
    if (!s.screenGranted || !s.hasState) {
        return activeStreamId != 0U ? ViewerStep::Stop : ViewerStep::Idle;
    }
    const bool claimsSelf = (s.videoOn == PlaceOn::Self) || (s.audioOn == PlaceOn::Self);
    if (!claimsSelf || !s.hasStream) {
        return activeStreamId != 0U ? ViewerStep::Stop : ViewerStep::Idle;
    }
    if (!s.streamBelongsToThisViewer) { return ViewerStep::ReleaseForeignViewer; }
    if (activeStreamId == 0U) { return ViewerStep::StartOrKeep; }
    if (activeStreamId != s.streamId) { return ViewerStep::ReopenNewStream; }
    return ViewerStep::StartOrKeep;
}

// Whether a PC shows a Play card on Home (D-91 / play-states.md):
// A PC has a play card when its last answer to this device was that it grants
// its screen, or it granted its screen earlier in this run.
inline bool shouldShowPlayCard(bool grantedNow, bool grantedEarlierThisRun,
                               bool rememberedGranted) noexcept {
    return grantedNow || grantedEarlierThisRun || rememberedGranted;
}

struct PlayAppRowItem {
    std::string id;
    std::string kind;
    std::string name;
    bool running = false;
    bool closing = false;
    bool selected = false;
    bool isAllApps = false;
};

// App row slicing (app-tile.md / D-91): up to 3 tiles on desktop (4 on TV).
// When more apps exist than slots, the last slot becomes "All apps" carrying
// the running dot and selected bar of any app hidden behind it.
inline std::vector<PlayAppRowItem> buildPlayAppRow(const std::vector<PlayAppRowItem>& allApps,
                                                   std::size_t maxSlots = 3) {
    if (maxSlots == 0U || allApps.empty()) { return {}; }
    if (allApps.size() <= maxSlots) { return allApps; }
    std::vector<PlayAppRowItem> out;
    out.reserve(maxSlots);
    const std::size_t visible = maxSlots - 1U;
    for (std::size_t i = 0; i < visible; ++i) { out.push_back(allApps[i]); }
    PlayAppRowItem overflow;
    overflow.id = "allApps";
    overflow.kind = "allApps";
    overflow.isAllApps = true;
    for (std::size_t i = visible; i < allApps.size(); ++i) {
        if (allApps[i].running) { overflow.running = true; }
        if (allApps[i].closing) { overflow.closing = true; }
        if (allApps[i].selected) { overflow.selected = true; }
    }
    out.push_back(std::move(overflow));
    return out;
}

// ---------------------------------------------------------------------------
// D-96 Desktop Play command overlay, status banner, telemetry HUD & Escape
// ---------------------------------------------------------------------------

inline constexpr std::int64_t kPlayOverlayAutoHideMs = 4'000;
inline constexpr std::int64_t kPlayBannerTransientMs = 3'000;
inline constexpr std::int64_t kCloseAppStillRunningTimeoutMs = 8'000;
inline constexpr std::uint64_t kTelemetryUnknownUs = std::numeric_limits<std::uint64_t>::max();

enum class PlayPillStatus : std::uint8_t {
    Idle,               // Healthy live picture -> zero chrome at rest
    Starting,           // Starting... (progress)
    StoppedResponding,  // Stopped responding (warning)
    ScreenNotAvailable, // Screen not available (warning)
    Closing,            // Closing... (progress)
    StillRunning,       // {App} is still running. (warning + Force close)
    CouldNotPlaySound,  // Couldn't play the sound (muted, 3 s transient)
    SoundOff,           // Sound off (muted, 3 s transient)
};

enum class PlayPillSoundAction : std::uint8_t {
    None,
    Mute,              // Sound currently plays here -> sends audio:"none"
    Unmute,            // Sound muted locally -> sends audio:"picture"
    SoundWithScreen,   // Sound is off everywhere -> sends audio:"picture"
    SoundHere,         // Another device holds sound -> sends audio:"picture"
    SoundNotSupported, // PC cannot give sound -> disabled "Sound not supported"
};

struct PlayPillInputs {
    bool appStarting = false;
    bool hasFirstFrame = false;
    bool viewerStalled = false;
    bool cannotCapture = false;
    bool closingApp = false;
    bool stillRunningTransient = false;
    bool soundFailedTransient = false;
    bool soundOffTransient = false;
    bool overlayOpen = false;
    bool menuOpen = false;
    bool confirmOpen = false;
    bool hovered = false;
    bool focused = false;
    bool screenReaderActive = false;
    bool recentActivity = false;
};

struct PlayPillState {
    PlayPillStatus status = PlayPillStatus::Idle;
    bool hasStatus = false;
    bool visible = false;
};

// D-96 status banner priority table (never reports slow decoder `behind`):
//   Starting -> Stopped responding -> Screen not available -> Closing ->
//   Still running -> Couldn't play the sound -> Sound off -> Idle.
inline constexpr PlayPillStatus playPillStatusFor(const PlayPillInputs& in) noexcept {
    if (in.appStarting || !in.hasFirstFrame) { return PlayPillStatus::Starting; }
    if (in.viewerStalled) { return PlayPillStatus::StoppedResponding; }
    if (in.cannotCapture) { return PlayPillStatus::ScreenNotAvailable; }
    if (in.closingApp) { return PlayPillStatus::Closing; }
    if (in.stillRunningTransient) { return PlayPillStatus::StillRunning; }
    if (in.soundFailedTransient) { return PlayPillStatus::CouldNotPlaySound; }
    if (in.soundOffTransient) { return PlayPillStatus::SoundOff; }
    return PlayPillStatus::Idle;
}

// D-96 zero-chrome-at-rest rule: passive pointer movement (`recentActivity`)
// NEVER reveals overlay chrome on its own; only an abnormal status or an
// explicitly summoned overlay makes chrome visible.
inline constexpr PlayPillState derivePlayPillState(const PlayPillInputs& in) noexcept {
    const PlayPillStatus status = playPillStatusFor(in);
    const bool hasStatus = status != PlayPillStatus::Idle;
    if (hasStatus) { return PlayPillState{status, true, true}; }
    const bool overlayActive = in.overlayOpen || in.menuOpen;
    if (!overlayActive) { return PlayPillState{status, false, false}; }
    const bool visible =
        in.hovered || in.focused || in.confirmOpen || in.screenReaderActive || in.recentActivity;
    return PlayPillState{status, false, visible};
}

// D-96 desktop Play command overlay sound button state.
inline constexpr PlayPillSoundAction playPillSoundActionFor(const ScreenSnapshot& s,
                                                            bool mutedLocally = false) noexcept {
    const bool soundSupported = !s.hostSoundKnown || s.hostSoundSupported;
    if (!soundSupported) { return PlayPillSoundAction::SoundNotSupported; }
    const PlaceOn audioOn = effectiveAudioOn(s);
    if (audioOn == PlaceOn::Self && s.audioRoute != AudioRoute::Off) {
        return PlayPillSoundAction::Mute;
    }
    if (s.audioRoute == AudioRoute::Off) {
        return mutedLocally ? PlayPillSoundAction::Unmute : PlayPillSoundAction::SoundWithScreen;
    }
    return PlayPillSoundAction::SoundHere;
}

enum class PlayEscapeAction : std::uint8_t {
    CloseDialog,
    DismissOverlay,
    ExitFullScreen,
    SummonOverlay,
};

// D-96 exact desktop Escape precedence:
//   closeDialog -> dismissOverlay -> exitFullScreen -> summonOverlay.
// Escape NEVER stops the stream or closes the Play window.
inline constexpr PlayEscapeAction resolvePlayEscape(bool confirmOpen, bool overlayOpen,
                                                    bool isFullScreen) noexcept {
    if (confirmOpen) { return PlayEscapeAction::CloseDialog; }
    if (overlayOpen) { return PlayEscapeAction::DismissOverlay; }
    if (isFullScreen) { return PlayEscapeAction::ExitFullScreen; }
    return PlayEscapeAction::SummonOverlay;
}

enum class TelemetryAudioState : std::uint8_t {
    On,
    Off,
    Elsewhere,
    NoSound,
};

struct TelemetryHudInput {
    int width = 0;
    int height = 0;
    int fps = 0;
    std::string codec;
    std::string captureStrategy;
    std::uint64_t latencyUs = kTelemetryUnknownUs;
    std::uint64_t roundTripUs = kTelemetryUnknownUs;
    std::uint64_t decodeUs = kTelemetryUnknownUs;
    std::uint64_t bitsPerSecond = 0U;
    bool hasLossSample = false;
    double lossPercent = 0.0;
    TelemetryAudioState audio = TelemetryAudioState::NoSound;
};

struct TelemetryHudLines {
    std::string resolutionFps;
    std::string codecStrategy;
    std::string latency;
    std::string bitrateLossAudio;
};

inline TelemetryHudLines formatTelemetryHud(const TelemetryHudInput& input) {
    auto appendDot = [](std::string& dst, std::string_view part) {
        if (part.empty()) { return; }
        if (!dst.empty()) { dst += " \xC2\xB7 "; }
        dst.append(part.data(), part.size());
    };
    auto formatCodec = [](std::string_view codec) -> std::string {
        if (codec == "hevc" || codec == "h265" || codec == "HEVC" || codec == "H265") {
            return "HEVC";
        }
        if (codec == "h264" || codec == "avc" || codec == "H264" || codec == "H.264") {
            return "H.264";
        }
        if (codec == "av1" || codec == "AV1") { return "AV1"; }
        return std::string(codec);
    };
    auto formatStrategy = [](std::string_view strategy) -> std::string {
        if (strategy == "virtual" || strategy == "Virtual") { return "Virtual"; }
        if (strategy == "mirror" || strategy == "Mirror") { return "Mirror"; }
        return std::string(strategy);
    };
    auto formatOneDecimal = [](double value) -> std::string {
        std::array<char, 32> buf{};
        const int n = std::snprintf(buf.data(), buf.size(), "%.1f", value);
        return n > 0 ? std::string(buf.data(), static_cast<std::size_t>(n)) : std::string("0.0");
    };

    TelemetryHudLines lines;
    if (input.width > 0 && input.height > 0) {
        lines.resolutionFps = std::to_string(input.width) + "x" + std::to_string(input.height);
        if (input.fps > 0) { appendDot(lines.resolutionFps, std::to_string(input.fps) + " fps"); }
    } else if (input.fps > 0) {
        lines.resolutionFps = std::to_string(input.fps) + " fps";
    }

    appendDot(lines.codecStrategy, formatCodec(input.codec));
    appendDot(lines.codecStrategy, formatStrategy(input.captureStrategy));

    if (input.latencyUs != kTelemetryUnknownUs) {
        const auto ms =
            static_cast<std::uint64_t>(std::llround(static_cast<double>(input.latencyUs) / 1000.0));
        appendDot(lines.latency, std::to_string(ms) + " ms");
    }
    if (input.roundTripUs != kTelemetryUnknownUs) {
        const auto ms = static_cast<std::uint64_t>(
            std::llround(static_cast<double>(input.roundTripUs) / 1000.0));
        appendDot(lines.latency, "RTT " + std::to_string(ms) + " ms");
    }
    if (input.decodeUs != kTelemetryUnknownUs) {
        const auto ms =
            static_cast<std::uint64_t>(std::llround(static_cast<double>(input.decodeUs) / 1000.0));
        appendDot(lines.latency, "dec " + std::to_string(ms) + " ms");
    }

    if (input.bitsPerSecond > 0U) {
        const double mbps = static_cast<double>(input.bitsPerSecond) / 1'000'000.0;
        appendDot(lines.bitrateLossAudio, formatOneDecimal(mbps) + " Mbps");
    }
    if (input.hasLossSample) {
        const double clamped = std::clamp(input.lossPercent, 0.0, 100.0);
        appendDot(lines.bitrateLossAudio, formatOneDecimal(clamped) + "% loss");
    }
    switch (input.audio) {
    case TelemetryAudioState::On:
        appendDot(lines.bitrateLossAudio, "Sound on");
        break;
    case TelemetryAudioState::Off:
        appendDot(lines.bitrateLossAudio, "Sound off");
        break;
    case TelemetryAudioState::Elsewhere:
        appendDot(lines.bitrateLossAudio, "Sound elsewhere");
        break;
    case TelemetryAudioState::NoSound:
        appendDot(lines.bitrateLossAudio, "No sound");
        break;
    }
    return lines;
}

// ---------------------------------------------------------------------------
// D-95 Read-only Host pipeline derivation (Connection Detail > Screen and sound)
// ---------------------------------------------------------------------------

enum class PipelineDisplayKind : std::uint8_t {
    Unknown,
    VirtualDisplay,
    PhysicalMonitor,
};

enum class PipelineDynamicRange : std::uint8_t {
    Unknown,
    Sdr,
    Hdr10,
};

enum class PipelineSoundKind : std::uint8_t {
    Unknown,
    VirtualSound,
    SharedSpeakers,
};

struct HostPipelineInput {
    // Live stream descriptors / telemetry (highest priority when streaming).
    std::string streamDisplayMode;
    std::string streamStrategyActive;
    std::string streamHdr;
    std::string streamSoundStrategy;
    std::optional<bool> streamSoftwareEncoder;

    // Host capabilities metadata from GET /api/server/capabilities.
    std::string capsDisplayStrategyActive;
    std::string capsDisplayStrategyConfigured;
    std::string capsHdrMode;
    bool capsHdr10Supported = false;
    std::optional<bool> capsHdrActive;
    std::string capsSoundStrategyActive;
    std::string capsSoundStrategyConfigured;
    bool capsHostSoundSupported = true;
    bool capsSoftwareEncoder = false;
    bool hasHostMetadata = false;
};

struct HostPipelineDecision {
    bool visible = false;
    PipelineDisplayKind displayKind = PipelineDisplayKind::Unknown;
    PipelineDynamicRange dynamicRange = PipelineDynamicRange::Unknown;
    PipelineSoundKind soundKind = PipelineSoundKind::Unknown;
    bool softwareEncoder = false;

    bool operator==(const HostPipelineDecision&) const = default;
};

struct HostPipelineLabels {
    std::string_view virtualDisplay = "Virtual display";
    std::string_view physicalMonitor = "Physical monitor";
    std::string_view hdr10 = "HDR10";
    std::string_view sdr = "SDR";
    std::string_view virtualSound = "Virtual sound";
    std::string_view sharedSpeakers = "Shared speakers";
};

inline constexpr PipelineDisplayKind classifyPipelineDisplay(std::string_view wire) noexcept {
    if (wire == "virtual_driver_encode" || wire == "virtual_capture") {
        return PipelineDisplayKind::VirtualDisplay;
    }
    if (wire == "physical_mirror") { return PipelineDisplayKind::PhysicalMonitor; }
    return PipelineDisplayKind::Unknown;
}

inline constexpr PipelineDynamicRange classifyPipelineDynamicRange(std::string_view wire) noexcept {
    if (wire == "hdr10") { return PipelineDynamicRange::Hdr10; }
    if (wire == "sdr") { return PipelineDynamicRange::Sdr; }
    return PipelineDynamicRange::Unknown;
}

inline constexpr PipelineSoundKind classifyPipelineSound(std::string_view wire) noexcept {
    if (wire == "virtual_sink") { return PipelineSoundKind::VirtualSound; }
    if (wire == "loopback_shared") { return PipelineSoundKind::SharedSpeakers; }
    return PipelineSoundKind::Unknown;
}

inline HostPipelineDecision deriveHostPipeline(const HostPipelineInput& input) noexcept {
    HostPipelineDecision out{};

    out.displayKind = classifyPipelineDisplay(input.streamDisplayMode);
    if (out.displayKind == PipelineDisplayKind::Unknown) {
        out.displayKind = classifyPipelineDisplay(input.streamStrategyActive);
    }
    if (out.displayKind == PipelineDisplayKind::Unknown) {
        out.displayKind = classifyPipelineDisplay(input.capsDisplayStrategyActive);
    }
    if (out.displayKind == PipelineDisplayKind::Unknown) {
        out.displayKind = classifyPipelineDisplay(input.capsDisplayStrategyConfigured);
    }

    out.dynamicRange = classifyPipelineDynamicRange(input.streamHdr);
    if (out.dynamicRange == PipelineDynamicRange::Unknown) {
        if (input.capsHdrActive.has_value()) {
            out.dynamicRange =
                *input.capsHdrActive ? PipelineDynamicRange::Hdr10 : PipelineDynamicRange::Sdr;
        } else if (input.capsHdrMode == "sdr") {
            out.dynamicRange = PipelineDynamicRange::Sdr;
        } else if (input.capsHdrMode == "hdr10" || input.capsHdrMode == "auto") {
            out.dynamicRange =
                input.capsHdr10Supported ? PipelineDynamicRange::Hdr10 : PipelineDynamicRange::Sdr;
        }
    }

    if (input.capsHostSoundSupported) {
        out.soundKind = classifyPipelineSound(input.streamSoundStrategy);
        if (out.soundKind == PipelineSoundKind::Unknown) {
            out.soundKind = classifyPipelineSound(input.capsSoundStrategyActive);
        }
        if (out.soundKind == PipelineSoundKind::Unknown) {
            out.soundKind = classifyPipelineSound(input.capsSoundStrategyConfigured);
        }
    }

    out.softwareEncoder = input.streamSoftwareEncoder.value_or(input.capsSoftwareEncoder);
    const bool hasAnyPart = out.displayKind != PipelineDisplayKind::Unknown ||
                            out.dynamicRange != PipelineDynamicRange::Unknown ||
                            out.soundKind != PipelineSoundKind::Unknown;
    out.visible = hasAnyPart && (input.hasHostMetadata || !input.streamDisplayMode.empty() ||
                                 !input.streamStrategyActive.empty() || !input.streamHdr.empty() ||
                                 !input.streamSoundStrategy.empty());
    return out;
}

inline std::string formatHostPipelineSummary(const HostPipelineDecision& decision,
                                             const HostPipelineLabels& labels = {}) {
    if (!decision.visible) { return {}; }
    std::string out;
    const auto appendPart = [&out](std::string_view part) {
        if (part.empty()) { return; }
        if (!out.empty()) { out += " \xC2\xB7 "; }
        out.append(part.data(), part.size());
    };

    if (decision.displayKind == PipelineDisplayKind::VirtualDisplay) {
        appendPart(labels.virtualDisplay);
    } else if (decision.displayKind == PipelineDisplayKind::PhysicalMonitor) {
        appendPart(labels.physicalMonitor);
    }

    if (decision.dynamicRange == PipelineDynamicRange::Hdr10) {
        appendPart(labels.hdr10);
    } else if (decision.dynamicRange == PipelineDynamicRange::Sdr) {
        appendPart(labels.sdr);
    }

    if (decision.soundKind == PipelineSoundKind::VirtualSound) {
        appendPart(labels.virtualSound);
    } else if (decision.soundKind == PipelineSoundKind::SharedSpeakers) {
        appendPart(labels.sharedSpeakers);
    }

    return out;
}

inline constexpr std::string_view v8AudioRouteFromLegacy(std::string_view legacy) noexcept {
    if (legacy == "picture") { return "with_stream"; }
    if (legacy == "self" || legacy == "device") { return "device_only"; }
    if (legacy == "none" || legacy == "off") { return "off"; }
    if (legacy == "pc_only" || legacy == "both" || legacy == "with_stream" ||
        legacy == "device_only") {
        return legacy;
    }
    return "with_stream";
}

inline constexpr std::string_view legacyAudioRouteFromV8(std::string_view v8Route) noexcept {
    if (v8Route == "with_stream" || v8Route == "picture") { return "picture"; }
    if (v8Route == "device_only" || v8Route == "self" || v8Route == "device" || v8Route == "both") {
        return "self";
    }
    if (v8Route == "off" || v8Route == "pc_only" || v8Route == "none") { return "none"; }
    return "picture";
}

enum class MultiStreamInputPolicy : std::uint8_t {
    Interactive = 0,
    GamepadOnly = 1,
    ViewOnly = 2,
};

inline constexpr std::string_view inputPolicyWireToken(MultiStreamInputPolicy policy) noexcept {
    switch (policy) {
    case MultiStreamInputPolicy::GamepadOnly:
        return "gamepad_only";
    case MultiStreamInputPolicy::ViewOnly:
        return "view_only";
    case MultiStreamInputPolicy::Interactive:
    default:
        return "interactive";
    }
}

inline constexpr MultiStreamInputPolicy parseInputPolicy(std::string_view token) noexcept {
    if (token == "gamepad_only") { return MultiStreamInputPolicy::GamepadOnly; }
    if (token == "view_only") { return MultiStreamInputPolicy::ViewOnly; }
    return MultiStreamInputPolicy::Interactive;
}

inline constexpr std::string_view castOverlayWireToken(std::string_view token) noexcept {
    if (token == "intro") { return "intro"; }
    if (token == "pinned" || token == "always") { return "pinned"; }
    return "off";
}

} // namespace dish::screen
