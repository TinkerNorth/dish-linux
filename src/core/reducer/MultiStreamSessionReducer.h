// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free C++20 FSM and CTA derivation for Protocol v6/v8 Multi-Stream
// sessions, privacy-safe other-viewer detection, HTTP 201 grace immunity,
// least-privilege callerRole, snake_case separateScreenReason, and UPPER_SNAKE
// error code handling (D-112, ERR-WIRE-05..13).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

inline constexpr std::int64_t kV8GetGraceMs = 4000;

enum class MultiStreamPhase : std::uint8_t {
    Idle,
    PendingStart,
    LiveElsewhere,
    LiveHere,
    SoundAlone,
    Casting,
    AwaitingRestart,
    Stopping,
};

// Least-privilege default: absent or unrecognized callerRole is ALWAYS Guest.
enum class CallerRole : std::uint8_t {
    Guest = 0,
    Admin = 1,
};

enum class StreamCtaKind : std::uint8_t {
    Play,
    JoinStream,
    StartNewScreen,
    ReturnToStream,
    LeaveStream,
    OpenRemote,
    PullHere,
    StopCasting,
    None,
};

enum class SeparateScreenReason : std::uint8_t {
    None = 0,
    DriverNotInstalled,
    DriverOutdated,
    DriverUnhealthy,
    LimitReached,
    OsUnsupported,
    SingleDisplayOnly,
};

enum class VirtualDisplayVersionState : std::uint8_t {
    Unknown = 0,
    Current,
    Newer,
    Outdated,
    NotInstalled,
    Unhealthy,
};

enum class MultiStreamErrorKind : std::uint8_t {
    None = 0,
    ScreenNotGranted,
    TakeoverRequiresAdmin,
    Forbidden,
    VirtualDisplayLimitReached,
    SessionStartedByOther,
    VirtualDisplayDriverOutdated,
    VirtualDisplayDriverUnavailable,
    EncoderCapacityExhausted,
    StreamLimitReached,
    CastLimitReached,
    Unknown,
};

enum class ViewerReconcileAction : std::uint8_t {
    Keep,
    Start,
    Stop,
};

struct ActiveV8Stream {
    std::string streamId;
    std::uint32_t mediaStreamId = 0U;
    std::string displayId;
    bool hasVideo = false;
    bool hasAudio = false;
    std::string audioRoute;  // "with_stream"|"device_only"|"pc_only"|"both"|"off"
    std::string inputPolicy; // "interactive"|"gamepad_only"|"view_only"
    std::int64_t createdAtMs = 0;

    bool operator==(const ActiveV8Stream&) const = default;
};

struct VirtualDisplayDriverState {
    std::string id;
    bool installed = false;
    std::string version;
    std::string bundledVersion;
    VirtualDisplayVersionState versionState = VirtualDisplayVersionState::Unknown;
    bool inDriverEncode = false;
    int maxRefreshHz = 0;
    int maxDisplays = 0;

    bool operator==(const VirtualDisplayDriverState&) const = default;
};

struct DisplaySessionSummary {
    std::string displayId;
    std::string displayLabel;
    std::string displayKind; // "physical" | "virtual"
    std::string activeAppId;
    std::string activeAppName;
    std::string activeAppState;
    std::uint32_t viewerCount = 0U;
    bool joinable = false;
    bool isOwn = false;
    bool hasAudio = false;
    bool includesCast = false;
    std::string castTargetName;

    bool operator==(const DisplaySessionSummary&) const = default;
};

struct DisplayInventoryEntry {
    std::string id;
    std::string label;
    std::string kind; // "physical" | "virtual"
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    bool primary = false;
    int attachCount = 0;

    bool operator==(const DisplayInventoryEntry&) const = default;
};

struct RosterEntry {
    std::string streamId;
    std::string deviceId;
    std::string deviceName;
    std::string displayId;
    std::string inputPolicy; // "interactive"|"gamepad_only"|"view_only"
    bool isOwn = false;
    bool hasVideo = false;
    bool hasAudio = false;
    bool isAdmin = false;

    bool operator==(const RosterEntry&) const = default;
};

struct MultiStreamPcState {
    bool speaksV8 = false;
    bool screenGranted = false;
    MultiStreamPhase phase = MultiStreamPhase::Idle;
    CallerRole callerRole = CallerRole::Guest;
    std::optional<ActiveV8Stream> ownStream;
    std::uint32_t maxStreams = 0U;
    std::uint32_t maxCastLanes = 0U;
    std::uint32_t maxVirtualDisplays = 0U;
    std::uint32_t activeVirtualDisplays = 0U;
    std::uint32_t activeStreamCount = 0U;
    std::uint32_t activeViewerCount = 0U;
    std::uint32_t activeVideoStreams = 0U;
    std::uint32_t otherActiveVideoStreams = 0U;
    bool canJoinActiveStream = false;
    bool canStartSeparateScreen = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    SeparateScreenReason separateScreenReason = SeparateScreenReason::None;
    SeparateScreenReason virtualDisplayUnavailableReason = SeparateScreenReason::None;
    bool panicMutedGuests = false;
    bool legacyVideoOnOther = false;
    bool legacyVideoOnSelf = false;
    bool castingActive = false;
    std::string castTargetName;
    VirtualDisplayDriverState vdd;
    std::vector<DisplaySessionSummary> sessions;
    std::vector<DisplayInventoryEntry> displays;
    std::vector<RosterEntry> roster;

    bool operator==(const MultiStreamPcState&) const = default;
};

struct DerivedPlayCta {
    StreamCtaKind primary = StreamCtaKind::Play;
    StreamCtaKind secondary = StreamCtaKind::None;
    bool allowBareStop = false;
    bool closeAppConfirmsViewerCount = false;
    std::uint32_t viewerCount = 0U;

    bool operator==(const DerivedPlayCta&) const = default;
};

inline CallerRole parseCallerRole(std::string_view token) noexcept {
    if (token == "admin") { return CallerRole::Admin; }
    return CallerRole::Guest;
}

inline std::string_view callerRoleWireToken(CallerRole role) noexcept {
    return role == CallerRole::Admin ? "admin" : "guest";
}

inline SeparateScreenReason parseSeparateScreenReason(std::string_view token) noexcept {
    if (token == "driver_not_installed") { return SeparateScreenReason::DriverNotInstalled; }
    if (token == "driver_outdated") { return SeparateScreenReason::DriverOutdated; }
    if (token == "driver_unhealthy") { return SeparateScreenReason::DriverUnhealthy; }
    if (token == "limit_reached") { return SeparateScreenReason::LimitReached; }
    if (token == "os_unsupported") { return SeparateScreenReason::OsUnsupported; }
    if (token == "single_display_only") { return SeparateScreenReason::SingleDisplayOnly; }
    return SeparateScreenReason::None;
}

inline std::string_view separateScreenReasonToken(SeparateScreenReason reason) noexcept {
    switch (reason) {
    case SeparateScreenReason::DriverNotInstalled:
        return "driver_not_installed";
    case SeparateScreenReason::DriverOutdated:
        return "driver_outdated";
    case SeparateScreenReason::DriverUnhealthy:
        return "driver_unhealthy";
    case SeparateScreenReason::LimitReached:
        return "limit_reached";
    case SeparateScreenReason::OsUnsupported:
        return "os_unsupported";
    case SeparateScreenReason::SingleDisplayOnly:
        return "single_display_only";
    case SeparateScreenReason::None:
        break;
    }
    return "";
}

inline VirtualDisplayVersionState parseVirtualDisplayVersionState(std::string_view token) noexcept {
    if (token == "current") { return VirtualDisplayVersionState::Current; }
    if (token == "newer") { return VirtualDisplayVersionState::Newer; }
    if (token == "outdated") { return VirtualDisplayVersionState::Outdated; }
    if (token == "notInstalled") { return VirtualDisplayVersionState::NotInstalled; }
    if (token == "unhealthy") { return VirtualDisplayVersionState::Unhealthy; }
    return VirtualDisplayVersionState::Unknown;
}

inline std::string_view virtualDisplayVersionStateToken(VirtualDisplayVersionState s) noexcept {
    switch (s) {
    case VirtualDisplayVersionState::Current:
        return "current";
    case VirtualDisplayVersionState::Newer:
        return "newer";
    case VirtualDisplayVersionState::Outdated:
        return "outdated";
    case VirtualDisplayVersionState::NotInstalled:
        return "notInstalled";
    case VirtualDisplayVersionState::Unhealthy:
        return "unhealthy";
    case VirtualDisplayVersionState::Unknown:
        break;
    }
    return "unknown";
}

// ERR-WIRE-10: BOTH "current" and "newer" treat the virtual display driver as ready.
inline bool isVirtualDisplayDriverReady(const VirtualDisplayDriverState& vdd) noexcept {
    if (!vdd.installed) { return false; }
    return vdd.versionState == VirtualDisplayVersionState::Current ||
           vdd.versionState == VirtualDisplayVersionState::Newer ||
           vdd.versionState == VirtualDisplayVersionState::Unknown;
}

// ERR-WIRE-08: Exact UPPER_SNAKE error codes; ONLY SCREEN_NOT_GRANTED revokes screenGranted.
inline MultiStreamErrorKind parseMultiStreamErrorCode(std::string_view code,
                                                      int httpStatus) noexcept {
    if (code == "SCREEN_NOT_GRANTED") { return MultiStreamErrorKind::ScreenNotGranted; }
    if (code == "TAKEOVER_REQUIRES_ADMIN") { return MultiStreamErrorKind::TakeoverRequiresAdmin; }
    if (code == "FORBIDDEN") { return MultiStreamErrorKind::Forbidden; }
    if (code == "VIRTUAL_DISPLAY_LIMIT_REACHED") {
        return MultiStreamErrorKind::VirtualDisplayLimitReached;
    }
    if (code == "SESSION_STARTED_BY_OTHER") { return MultiStreamErrorKind::SessionStartedByOther; }
    if (code == "VIRTUAL_DISPLAY_DRIVER_OUTDATED") {
        return MultiStreamErrorKind::VirtualDisplayDriverOutdated;
    }
    if (code == "VIRTUAL_DISPLAY_DRIVER_UNAVAILABLE") {
        return MultiStreamErrorKind::VirtualDisplayDriverUnavailable;
    }
    if (code == "ENCODER_CAPACITY_EXHAUSTED") {
        return MultiStreamErrorKind::EncoderCapacityExhausted;
    }
    if (code == "STREAM_LIMIT_REACHED") { return MultiStreamErrorKind::StreamLimitReached; }
    if (code == "CAST_LIMIT_REACHED") { return MultiStreamErrorKind::CastLimitReached; }
    if (httpStatus == 403) { return MultiStreamErrorKind::Forbidden; }
    return MultiStreamErrorKind::Unknown;
}

inline bool shouldRevokeScreenGrant(int httpStatus, std::string_view errorCode) noexcept {
    return httpStatus == 403 && errorCode == "SCREEN_NOT_GRANTED";
}

// Law MS-3 (Privacy-safe other-viewer discovery, D-66): works even when streams[] is empty!
inline bool hasOtherActiveViewer(const MultiStreamPcState& s) noexcept {
    if (s.otherActiveVideoStreams > 0U || s.legacyVideoOnOther) { return true; }
    const bool ownHasVideo = s.ownStream.has_value() && s.ownStream->hasVideo;
    int totalAttached = 0;
    for (const auto& d : s.displays) {
        if (d.attachCount > 0) { totalAttached += d.attachCount; }
    }
    if (totalAttached > (ownHasVideo ? 1 : 0)) { return true; }
    for (const auto& sess : s.sessions) {
        if (sess.viewerCount > (sess.isOwn ? 1U : 0U)) { return true; }
    }
    return false;
}

// Law MS-1 (HTTP 201 Grace Immunity — eliminates MS-LIN-01 immediate self-destruction):
// A follow-up GET /api/screen returning legacy video.on == "none" MUST NOT tear down an
// active v8 stream while its id is still reported in multiStream OR inside the grace window.
inline ViewerReconcileAction
reconcileOwnV8Stream(const std::optional<ActiveV8Stream>& ownStream,
                     const std::vector<std::string>& reportedOwnStreamIds,
                     bool serverReportedMultiStreamBlock, std::int64_t nowMs) noexcept {
    if (!ownStream.has_value() || ownStream->streamId.empty()) {
        return ViewerReconcileAction::Keep;
    }
    for (const auto& id : reportedOwnStreamIds) {
        if (id == ownStream->streamId) { return ViewerReconcileAction::Keep; }
    }
    if (ownStream->createdAtMs > 0 && nowMs >= ownStream->createdAtMs &&
        (nowMs - ownStream->createdAtMs) < kV8GetGraceMs) {
        return ViewerReconcileAction::Keep;
    }
    if (!serverReportedMultiStreamBlock) { return ViewerReconcileAction::Keep; }
    return ViewerReconcileAction::Stop;
}

inline bool canStartSeparateScreenFor(const MultiStreamPcState& s) noexcept {
    if (s.canStartSeparateScreen) { return true; }
    const bool vddReady =
        s.canCreateVirtualDisplay && isVirtualDisplayDriverReady(s.vdd) &&
        (s.maxVirtualDisplays == 0U || s.activeVirtualDisplays < s.maxVirtualDisplays);
    return vddReady || s.hasUnusedPhysicalDisplay;
}

inline std::string findPrimaryActiveDisplayId(const MultiStreamPcState& s) {
    for (const auto& sess : s.sessions) {
        if (sess.joinable && !sess.displayId.empty()) { return sess.displayId; }
    }
    for (const auto& d : s.displays) {
        if (d.attachCount > 0 && !d.id.empty()) { return d.id; }
    }
    for (const auto& d : s.displays) {
        if (d.primary && !d.id.empty()) { return d.id; }
    }
    return {};
}

// Law MS-5: Unified D-112 CTA derivation across Home, PC Detail, App Library & Game Inspector.
inline DerivedPlayCta derivePlayCta(const MultiStreamPcState& s,
                                    bool isMoonlight = false) noexcept {
    DerivedPlayCta out;
    out.viewerCount = s.activeViewerCount;
    out.closeAppConfirmsViewerCount = s.activeViewerCount > 1U;
    if (isMoonlight) {
        out.primary = (s.phase == MultiStreamPhase::LiveHere) ? StreamCtaKind::ReturnToStream
                                                              : StreamCtaKind::Play;
        out.secondary = (s.phase == MultiStreamPhase::LiveHere) ? StreamCtaKind::LeaveStream
                                                                : StreamCtaKind::None;
        return out;
    }
    if (s.phase == MultiStreamPhase::LiveHere ||
        (s.ownStream.has_value() && s.ownStream->hasVideo) || s.legacyVideoOnSelf) {
        out.primary = StreamCtaKind::ReturnToStream;
        out.secondary = StreamCtaKind::LeaveStream;
        out.allowBareStop = false;
        return out;
    }
    if (s.castingActive || s.phase == MultiStreamPhase::Casting) {
        out.primary = StreamCtaKind::OpenRemote;
        out.secondary = s.speaksV8 ? StreamCtaKind::JoinStream : StreamCtaKind::PullHere;
        out.allowBareStop = false;
        return out;
    }
    if (hasOtherActiveViewer(s)) {
        out.primary = StreamCtaKind::JoinStream;
        out.secondary =
            canStartSeparateScreenFor(s) ? StreamCtaKind::StartNewScreen : StreamCtaKind::None;
        // Never show bare "Stop" on Home PlayCard when another viewer is watching.
        out.allowBareStop = false;
        return out;
    }
    out.primary = StreamCtaKind::Play;
    out.secondary = StreamCtaKind::None;
    out.allowBareStop = false;
    return out;
}

// Sound-Alone Integrity Law (AUD-11 / DESK-EDGE-13): live settings writes MUST NOT inject
// video: "self" when the active stream has no local video.
inline bool liveSettingsWriteNeedsVideoField(bool activeStreamHasVideo) noexcept {
    return activeStreamHasVideo;
}

} // namespace dish::reducer
