// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wire-protocol DTOs and client-side grant records for Protocol 6 screen, sound
// and apps (satellite/docs/contract.md, "Screen, sound and apps (protocol 6)").

#pragma once

#include "Models/Models.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

namespace dish::models {

// A session's settled screen grant: whether the session PUT asked for `screen`,
// whether the PC granted it, and the structured deny reason when denied.
struct ScreenGrant {
    bool asked = false;
    bool granted = false;
    std::optional<QString> denyReason; // disabledByHost | notSupported | backendUnavailable

    bool operator==(const ScreenGrant&) const = default;

    static ScreenGrant notAsked() { return {}; }
    static ScreenGrant fromAnswer(bool askedForScreen, const HostFeatureGrant& answer,
                                  bool present);
};

// Persisted per-PC screen grant so offline Play cards and PC detail rows know
// whether this PC previously allowed screen and sound (and remember its apps
// separately in the session coordinator).
struct RememberedScreenGrant {
    QString id;
    bool granted = false;
    std::optional<QString> denyReason;

    bool operator==(const RememberedScreenGrant&) const = default;

    QJsonObject toJson() const;
    static RememberedScreenGrant fromJson(const QJsonObject& obj);
};

struct ScreenAppArtVariantDto {
    bool available = false;
    QString etag;
    QString aspect; // e.g. "2:3", "16:9", "1:1"

    bool operator==(const ScreenAppArtVariantDto&) const = default;

    QJsonObject toJson() const;
    static ScreenAppArtVariantDto fromJson(const QJsonObject& obj);
};

struct ScreenAppArtDto {
    ScreenAppArtVariantDto cover;
    ScreenAppArtVariantDto hero;
    ScreenAppArtVariantDto logo;
    ScreenAppArtVariantDto icon;

    bool operator==(const ScreenAppArtDto&) const = default;

    bool hasAny() const noexcept {
        return cover.available || hero.available || logo.available || icon.available;
    }

    QJsonObject toJson() const;
    static ScreenAppArtDto fromJson(const QJsonObject& obj);
};

// One app offered by GET /api/screen or GET /api/screen/library.
struct ScreenAppDto {
    QString id;
    QString kind; // desktop | steamBigPicture | playnite | game | unknown
    QString name;
    QString sortTitle;
    QString source;   // system | steam | playnite | heroic | lutris | epic | gog | xbox | custom
    QString category; // desktop | launcher | game
    int steamAppId = 0;
    bool installed = true;
    std::int64_t lastPlayed = 0; // Unix epoch seconds (0 = never/unknown)
    int playtimeMinutes = 0;
    std::uint64_t sizeOnDiskBytes = 0;
    int releaseYear = 0;
    QStringList genres;
    bool favorite = false;
    bool hidden = false;
    bool hdrSupported = false;
    bool hasArt = false;
    QString artEtag;
    ScreenAppArtDto art;
    bool running = false;
    bool closing = false;
    bool stillRunning = false;
    bool closable = true;
    QString sessionModeHint; // game | desktop | empty
    // D-96 graceful close progression: "none" | "closing" | "stillRunning".
    QString closeState;

    bool operator==(const ScreenAppDto&) const = default;

    QJsonObject toJson() const;
    static ScreenAppDto fromJson(const QJsonObject& obj);
};

struct CurrentAppDto {
    QString id;
    QString state; // starting | running

    bool operator==(const CurrentAppDto&) const = default;

    static CurrentAppDto fromJson(const QJsonObject& obj);
};

// Where the PC's picture is (`video` in GET /api/screen).
// Unknown `on` values read as empty (treated as absent by contract).
struct ScreenPlaceDto {
    QString on; // none | self | other | cast
    QString target;
    QString name;
    // Only meaningful when on == "cast". Absent beside cast reads as "other".
    QString sentBy; // self | other

    bool operator==(const ScreenPlaceDto&) const = default;

    static ScreenPlaceDto fromJson(const QJsonObject& obj);
};

// Where the PC's sound is (`audio` in GET /api/screen).
struct ScreenSoundDto {
    QString on;    // none | self | other | cast
    QString route; // picture | device | none
    QString target;
    QString name;

    bool operator==(const ScreenSoundDto&) const = default;

    static ScreenSoundDto fromJson(const QJsonObject& obj);
};

struct StreamVideoDto {
    QString codec;  // av1 | hevc | h264 | pyrowave
    QString chroma; // 420 | 444
    int width = 0;
    int height = 0;
    int fps = 0;
    // Additive D-95/D-99 stream descriptor fields (empty/defaults on older Satellites).
    QString hdr;         // "sdr" | "hdr10"
    int bitDepth = 8;    // 8 | 10
    QString colorSpace;  // "bt709" | "bt2020pq"
    QString displayMode; // "virtual_driver_encode" | "virtual_capture" | "physical_mirror"
    int virtualRefreshHz = 0;
    bool cursorChannel = false;
    QString fecMode; // "gf8" | "gf16"

    bool isHdr10() const {
        return hdr.compare(QLatin1String("hdr10"), Qt::CaseInsensitive) == 0 || bitDepth == 10 ||
               colorSpace.compare(QLatin1String("bt2020pq"), Qt::CaseInsensitive) == 0;
    }

    bool operator==(const StreamVideoDto&) const = default;

    static StreamVideoDto fromJson(const QJsonObject& obj);
};

struct StreamAudioDto {
    QString codec; // opus
    int channels = 2;
    int capturedChannels = 0; // ERR-WIRE-12: host physical/virtual capture channels
    QString channelLayout;    // "2.0" | "5.1" | "7.1"
    int sampleRate = 48000;
    int frameUs = 5000;
    int bitrateKbps = 0; // optional: 80 | 128 | 256 | 320
    // Additive D-95/D-110 sound strategy & recovery state reported by Satellite.
    QString soundStrategy; // "virtual_sink" | "loopback_shared"
    bool recovering = false;
    bool soundStrategyLocked = false;

    bool operator==(const StreamAudioDto&) const = default;

    static StreamAudioDto fromJson(const QJsonObject& obj);
};

// Additive D-95 live per-stage telemetry snapshot under GET /api/screen `stream.telemetry`.
struct StreamTelemetryDto {
    std::uint32_t captureUs = 0U;
    std::uint32_t encodeUs = 0U;
    std::uint32_t hostQueueUs = 0U;
    std::uint32_t networkRttUs = 0U;
    std::uint32_t clientDecodeUs = 0U;
    std::uint32_t clientPipelineUs = 0U;
    int fps = 0;
    std::uint64_t bitrateBps = 0ULL;
    std::uint64_t targetBitrateBps = 0ULL;
    std::optional<std::uint32_t> lossPerMillion;
    QString codec;
    QString hdr;
    QString displayMode;
    QString strategyActive;
    QString soundStrategyActive;
    QString encoderName;
    bool softwareEncoder = false;
    bool hasSoftwareEncoder = false;

    bool operator==(const StreamTelemetryDto&) const = default;

    static StreamTelemetryDto fromJson(const QJsonObject& obj);
};

struct ScreenStreamDto {
    std::uint32_t id = 0;
    int port = proto::kDefaultScreenPort;
    QString salt;            // 32 hex (16 bytes)
    QString viewerTag;       // 16 hex (8 bytes)
    QString aead;            // aes256gcm | chacha20poly1305
    QString captureStrategy; // optional: virtual | mirror
    std::optional<StreamVideoDto> video;
    std::optional<StreamAudioDto> audio;
    int reportEveryFrames = 1;
    std::uint32_t maxFrameBytes = 4U * 1024U * 1024U;
    std::optional<StreamTelemetryDto> telemetry;

    bool operator==(const ScreenStreamDto&) const = default;

    static ScreenStreamDto fromJson(const QJsonObject& obj);
};

struct EndedViewingDto {
    QString reason; // END reason string; unknown reads as "stopped"
    QString what;   // picture | sound
    std::optional<QString> app;
    std::uint32_t epoch = 0;

    bool operator==(const EndedViewingDto&) const = default;

    static EndedViewingDto fromJson(const QJsonObject& obj);
};

// ── Protocol v8 Multi-Stream Summary DTOs (embedded under GET /api/screen
// "multiStream" and returned by GET /api/screen/displays) ────────────────────

struct ScreenDisplayDto {
    QString id;
    QString label;
    QString friendlyName;
    QString kind; // "physical" | "virtual"
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    bool hdr10 = false;
    bool primary = false;
    int attachCount = 0;
    bool inUse = false;
    QString ownerDeviceId;

    bool operator==(const ScreenDisplayDto&) const = default;
    static ScreenDisplayDto fromJson(const QJsonObject& obj);
};

struct VirtualDisplayDriverDto {
    QString id;
    bool installed = false;
    QString version;
    QString bundledVersion;
    // 6-state superset (ERR-WIRE-10): current | outdated | newer | notInstalled | unhealthy |
    // unknown
    QString versionState;
    bool inDriverEncode = false;
    int maxRefreshHz = 0;
    int maxDisplays = 0;

    bool isReady() const {
        return installed && (versionState == QLatin1String("current") ||
                             versionState == QLatin1String("newer") || versionState.isEmpty());
    }

    bool operator==(const VirtualDisplayDriverDto&) const = default;
    static VirtualDisplayDriverDto fromJson(const QJsonObject& obj);
};

struct ScreenDisplaysResponseDto {
    QList<ScreenDisplayDto> displays;
    VirtualDisplayDriverDto driver;
    bool virtualDisplayAvailable = false;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    QString separateScreenReason;
    QString virtualDisplayUnavailableReason;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool ok() const { return reachable && httpStatus >= 200 && httpStatus <= 299; }
    static ScreenDisplaysResponseDto fromJson(const QJsonObject& obj);
};

struct MultiStreamSessionSummaryDto {
    QString displayId;
    QString displayLabel;
    QString displayKind; // "physical" | "virtual"
    QString appId;
    QString appName;
    QString appState; // "starting" | "running" | ""
    int viewerCount = 0;
    bool joinable = true;
    bool isOwn = false;
    bool hasAudio = false;
    bool includesCast = false;
    QString castTargetName;

    bool operator==(const MultiStreamSessionSummaryDto&) const = default;
    static MultiStreamSessionSummaryDto fromJson(const QJsonObject& obj);
};

struct StreamRosterEntryDto {
    QString deviceId;
    QString deviceName;
    QString role;        // "admin" | "guest"
    QString inputPolicy; // "interactive" | "gamepad_only" | "view_only"
    bool isSelf = false;
    bool isOwner = false;
    QString streamId;
    QString displayId;
    QString platform; // "linux" | "windows" | "android" | "android-tv" | ...

    bool operator==(const StreamRosterEntryDto&) const = default;
    static StreamRosterEntryDto fromJson(const QJsonObject& obj);
};

struct MultiStreamInfoDto {
    QString streamId;
    std::uint32_t streamIdNum = 0U;
    QString transport;   // "native" | "cast_webrtc"
    QString state;       // "live" | "starting" | ...
    QString ownerRole;   // "admin" | "guest"
    QString displayId;   // wire: displaySourceId (fallback displayId)
    QString displayKind; // "physical" | "virtual"
    QString appId;
    QString appName;
    QString ownerDeviceId;   // wire: deviceId (admin view) or ownerDeviceId
    QString ownerDeviceName; // wire: deviceName (admin view) or ownerDeviceName
    QString inputPolicy;     // "interactive" | "gamepad_only" | "view_only"
    QString audioRoute;      // "with_stream" | "device_only" | "pc_only" | "both" | "off"
    QString soundStrategy;
    int audioChannels = 0;
    bool hasVideo = false;
    bool hasAudio = false;
    int viewerCount = 0;
    bool isOwnStream = false;
    bool canJoin = true;
    bool canTakeOver = false;
    std::optional<StreamVideoDto> video;
    QList<StreamRosterEntryDto> viewers;
    std::optional<ScreenStreamDto> media;

    bool operator==(const MultiStreamInfoDto&) const = default;
    static MultiStreamInfoDto fromJson(const QJsonObject& obj);
};

struct MultiStreamListResponseDto {
    bool supported = true;
    QString callerRole = QStringLiteral("guest"); // "admin" | "guest" (least-privilege default)
    QList<MultiStreamInfoDto> streams;
    QList<MultiStreamSessionSummaryDto> sessions;
    QList<ScreenDisplayDto> displays;
    QList<StreamRosterEntryDto> roster;
    bool panicMuteGuests = false;
    bool isAdmin = false;
    int maxStreams = 1;
    int maxCastLanes = 1;
    int maxVirtualDisplays = 0;
    int activeVirtualDisplays = 0;
    int activeStreamCount = 0;
    int activeViewerCount = 0;
    int activeVideoStreams = 0;
    int otherActiveVideoStreams = 0;
    bool canJoinActiveStream = false;
    bool canStartSeparateScreen = false;
    bool canCreateVirtualDisplay = false;
    bool hasUnusedPhysicalDisplay = false;
    QString separateScreenReason;
    QString virtualDisplayUnavailableReason;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool operator==(const MultiStreamListResponseDto&) const = default;
    bool ok() const { return reachable && httpStatus >= 200 && httpStatus <= 299; }
    static MultiStreamListResponseDto fromJson(const QJsonObject& obj);
};

// Complete state returned by GET /api/screen, POST /api/screen, and
// DELETE /api/screen/apps/{id}.
struct ScreenStateDto {
    std::uint32_t epoch = 0;
    QString sessionMode; // "game" | "desktop" | empty on v6
    QString onGameExit;  // "stop" | "desktop" | "launcher"
    bool cursorSeparate = false;
    QString captureStrategy; // "virtual" | "mirror"
    QList<ScreenAppDto> apps;
    std::optional<CurrentAppDto> app;
    ScreenPlaceDto video;
    ScreenSoundDto audio;
    std::optional<ScreenStreamDto> stream;
    std::optional<EndedViewingDto> ended;
    std::optional<MultiStreamListResponseDto> multiStream;

    bool operator==(const ScreenStateDto&) const = default;

    static ScreenStateDto fromJson(const QJsonObject& obj);
};

// GET /api/screen/library response (full local discovered game/app catalog).
struct ScreenLibraryResponse {
    std::uint32_t epoch = 0;
    QList<ScreenAppDto> apps;
    QString etag;
    bool notModified = false;
    int httpStatus = 0;
    bool reachable = false;

    bool ok() const {
        return reachable && (httpStatus == 304 || (httpStatus >= 200 && httpStatus <= 299));
    }

    static ScreenLibraryResponse fromJson(const QJsonObject& obj);
};

struct ScreenResponse {
    std::optional<ScreenStateDto> state;
    std::optional<QString> error; // unknownApp | unknownTarget | nothingPlayable | ...
    std::optional<QString> code;  // NOT_PAIRED | BAD_PROOF | SCREEN_NOT_GRANTED
    int httpStatus = 0;
    bool reachable = false;

    bool unauthorized() const { return code.has_value() && isAuthFailureCode(*code); }
    bool screenNotGranted() const;
    bool ok() const {
        return reachable && httpStatus >= 200 && httpStatus <= 299 && state.has_value();
    }

    static ScreenResponse fromJson(const QJsonObject& obj);
};

struct CastTargetNativeDishDto {
    QString deviceId;
    QString name;
    bool online = false;
    QString platform; // e.g. "android-tv"

    bool operator==(const CastTargetNativeDishDto&) const = default;
    static CastTargetNativeDishDto fromJson(const QJsonObject& obj);
};

struct CastTargetDto {
    QString id;
    QString kind;
    QString name;
    QString model;
    // Additive v8 Cast target metadata: deduplicates Dish on Android TV against
    // Chromecast receivers on the same LAN device and hides audio-only speakers.
    QString capabilityTier; // "android-tv" | "cast-os" | "audio-only" | ""
    std::optional<CastTargetNativeDishDto> nativeDish;

    bool isAudioOnly() const {
        return capabilityTier.compare(QLatin1String("audio-only"), Qt::CaseInsensitive) == 0;
    }

    bool operator==(const CastTargetDto&) const = default;

    static CastTargetDto fromJson(const QJsonObject& obj);
};

struct CastTargetsDto {
    bool searching = false;
    bool castBlocked = false;
    QList<CastTargetDto> targets;

    bool operator==(const CastTargetsDto&) const = default;

    static CastTargetsDto fromJson(const QJsonObject& obj);
};

struct CastTargetsResponse {
    std::optional<CastTargetsDto> data;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool unauthorized() const { return code.has_value() && isAuthFailureCode(*code); }
    bool ok() const {
        return reachable && httpStatus >= 200 && httpStatus <= 299 && data.has_value();
    }

    static CastTargetsResponse fromJson(const QJsonObject& obj);
};

struct ViewerVideoOfferDto {
    QString codec; // av1 | hevc | h264 | pyrowave
    int maxWidth = 1920;
    int maxHeight = 1080;
    int maxFps = 60;
    bool hdr10 = false;
    QStringList chroma; // ["420", "444"]

    QJsonObject toJson() const;
};

struct ViewerDisplayOfferDto {
    int width = 1920;
    int height = 1080;
    int refreshHz = 60;
    bool hdr10 = false;
    int maxLuminanceNits = 0;

    QJsonObject toJson() const;
};

struct ViewerAudioOfferDto {
    QStringList codecs{QStringLiteral("opus")};
    int maxChannels = 8;
    int preferredChannels = 2;

    QJsonObject toJson() const;
};

struct ViewerOfferDto {
    int port = 0;
    QString salt; // 32 hex (16 bytes)
    QList<ViewerVideoOfferDto> video;
    ViewerDisplayOfferDto display;
    ViewerAudioOfferDto audio;
    QStringList aead;
    QString link = QStringLiteral("wifi"); // wifi | ethernet | usb
    bool cursor = false;
    bool liveCodecSwitch = false;
    bool liveAudioSwitch = true;

    QJsonObject toJson() const;
};

// Sparse delta write for POST /api/screen (M1 / contract "Write: POST /api/screen").
// Only fields populated here are serialized; omitted fields stay untouched on the host.
struct ScreenWriteRequest {
    std::optional<QString> app;
    std::optional<QString> video;       // self | none | cast:<id>
    std::optional<QString> audio;       // picture | self | none
    std::optional<QString> sessionMode; // auto | game | desktop
    std::optional<QString> onGameExit;  // stop | desktop | launcher
    std::optional<QJsonObject> quickSettings;
    std::optional<std::uint32_t> keep;
    std::optional<ViewerOfferDto> viewer;

    bool isEmpty() const {
        return !app.has_value() && !video.has_value() && !audio.has_value() &&
               !sessionMode.has_value() && !onGameExit.has_value() && !quickSettings.has_value();
    }

    QJsonObject toJson() const;
};

// ── Protocol v8 Multi-Stream Request/Response & Cast Overlay DTOs ────────────

struct MultiStreamResponseDto {
    std::optional<MultiStreamInfoDto> stream;
    std::optional<ScreenStateDto> legacyState;
    int fastPath = 0; // 1 | 2 | 3 (with defensive bool fallback: true -> 1)
    int audioChannels = 0;
    int capturedChannels = 0;
    QString displayId;
    QString inputPolicy;
    QString fallbackAttachDisplayId;
    QString installedVersion;
    QString bundledVersion;
    int maxVirtualDisplays = 0;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool ok() const { return reachable && httpStatus >= 200 && httpStatus <= 299; }
    static MultiStreamResponseDto fromJson(const QJsonObject& obj,
                                           const QString& defaultAead = QString());
};

struct MultiStreamCreateRequest {
    QString displayMode; // "attach" | "create_virtual" | "none" | "auto"
    QString displayId;   // target displaySourceId when displayMode == "attach"
    int virtualWidth = 0;
    int virtualHeight = 0;
    int virtualRefreshHz = 0;
    bool virtualHdr10 = false;
    QString app;        // optional appId
    QString audioRoute; // v8: "with_stream" | "device_only" | "pc_only" | "both" | "off"
    QString soundStrategy;
    QString inputPolicy; // optional: "interactive" | "gamepad_only" | "view_only"
    bool takeOver = false;
    std::optional<QJsonObject> quickSettings;
    std::optional<ViewerOfferDto> viewer;

    QJsonObject toJson() const;
};

struct MultiStreamPatchRequest {
    std::optional<QString> displayMode; // "attach" | "create_virtual" | "none" | "auto"
    std::optional<QString> displayId;
    std::optional<QString> audioRoute; // "with_stream" | "device_only" | "pc_only" | "both" | "off"
    std::optional<QString> soundStrategy;
    std::optional<QString> sessionMode; // "auto" | "game" | "desktop"
    std::optional<QJsonObject> quickSettings;

    QJsonObject toJson() const;
};

struct CastOverlayRequest {
    QString mode; // normalized to "off" | "intro" | "pinned" on wire
    QJsonObject toJson() const;
};

} // namespace dish::models
