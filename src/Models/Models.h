// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wire-protocol and UI-aggregation DTOs for protocol-1 (satellite/docs/contract.md).
// The REST shapes mirror dish-android's Models.kt verbatim so the JSON on the
// wire and any persisted blobs stay byte-for-byte compatible. The Qt-free
// protocol constants live in core/model/Protocol.h.

#pragma once

#include "core/model/Protocol.h"
#include "core/reducer/DirectClaimFailure.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/RestOutcome.h"
#include "core/reducer/UsbPathMachine.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::models {

inline constexpr int kDefaultUdpPort = 9876;
// The connection API and pairing share one HTTPS port, so both constants
// resolve to the same value; discovery still advertises them separately.
inline constexpr int kDefaultHttpPort = 9443;
inline constexpr int kDefaultPairPort = 9443;

// Not a wire field — assigned client-side by the discovery merge.
enum class DiscoverySource : std::uint8_t { Broadcast, Mdns, Both };

// Routed through translate() even though these are protocol acronyms, so the
// i18n pipeline stays complete and a translator can override.
inline QString discoverySourceLabel(DiscoverySource source) {
    constexpr const char* ctx = "dish::models::DiscoverySource";
    switch (source) {
    case DiscoverySource::Broadcast:
        return QCoreApplication::translate(ctx, "UDP broadcast");
    case DiscoverySource::Mdns:
        return QCoreApplication::translate(ctx, "mDNS");
    case DiscoverySource::Both:
        return QCoreApplication::translate(ctx, "mDNS + broadcast");
    }
    return {};
}

struct DiscoveredServer {
    QString name;
    QString ip;
    // Optional DNS/mDNS/MagicDNS hostname (e.g. "gaming-pc.ts.net") entered via
    // Custom connection so reconnects re-resolve if the host's IP changes.
    // Empty for discovered hosts and direct IP-literal entries.
    QString hostname;
    int udpPort = kDefaultUdpPort;
    int pairPort = kDefaultPairPort;
    int httpPort = kDefaultHttpPort;
    // Stable per-install satellite identity from the beacon ("machineId") /
    // mDNS TXT ("mid"). Empty for satellites that predate it.
    QString machineId;
    // Normalized primary LAN MAC ("AA:BB:CC:DD:EE:FF" or 12-hex) for zero-config
    // Wake-on-LAN and LAN IP/MAC deduplication across protocols (D-98, D-101).
    QString macAddress;
    // Additive Protocol 7 mDNS TXT hints (`proto=7`, `gs=1`).
    int advertisedProtocolVersion = 0;
    bool gamestreamHostEnabled = false;
    // Not serialised: `toJson`/`fromJson` omit it, so a decoded beacon keeps
    // the Broadcast default.
    DiscoverySource source = DiscoverySource::Broadcast;

    // Prefers `machineId` so a DHCP address change doesn't fork the entry;
    // next prefers a persisted manual `hostname` so IP changes behind Tailscale
    // or DNS keep one identity and pairing key; falls back to ip:udpPort for
    // IP-only entries and satellites without a machineId.
    QString id() const {
        if (!machineId.isEmpty()) { return QStringLiteral("mid:%1").arg(machineId); }
        const QString trimmedHost = hostname.trimmed().toLower();
        if (!trimmedHost.isEmpty()) {
            return QStringLiteral("wifi:%1:%2").arg(trimmedHost).arg(udpPort);
        }
        return QStringLiteral("wifi:%1:%2").arg(ip).arg(udpPort);
    }
    bool isValid() const { return !ip.isEmpty() || !hostname.trimmed().isEmpty(); }

    QJsonObject toJson() const;

    // Lenient: the beacon omits `ip`, since the recipient observes it from the
    // packet source.
    static DiscoveredServer fromJson(const QJsonObject& obj);
};

// POST /api/pair. The PIN paths always answer HTTP 200, so the dish classifies
// on ok/pending. `reachable` is NOT on the wire: it is set client-side, true
// once a JSON body parses and false on a synthesised network-error response.
struct PairResponse {
    bool ok = false;
    bool pending = false;          // Path B: awaiting operator approval
    std::optional<QString> status; // /api/pair/status: approved|pending|denied|none
    std::optional<QString> error;
    std::optional<QString> code;
    std::optional<QString> sharedKey;
    // Defensive v8 429 rate-limit / burned-PIN fields.
    bool pinBurned = false;
    int retryAfterSec = 0;
    // The 409 body's range, as on SessionResponse. 0 = the server did not say.
    int supportedProtocol = 0;
    int supportedProtocolMin = 0;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    // 0 = the transport never produced a response. Lets the manager spot a 409
    // version mismatch without re-reading the body.
    int httpStatus = 0;
    bool reachable = false;
    reducer::TransportFailure failure = reducer::TransportFailure::None;

    static PairResponse fromJson(const QJsonObject& obj);
    static PairResponse fromStatusJson(const QJsonObject& obj);
};

// One controller's apply outcome inside a session/controller PUT response.
// `result` is the protocol string, never localized.
struct ControllerApplyDto {
    int ctrlIdx = 0;
    QString result;
    std::uint8_t resultCode = proto::kApplyUnknown;
    int appliedType = proto::kControllerTypeXbox;
    bool motionSinkSupportedForType = false;
    bool motionBackendOk = false;

    bool ok() const { return resultCode == proto::kApplyOk; }
    // replugFailed leaves the PREVIOUS pad live, so streams keep flowing rather
    // than killing a working pad.
    bool slotIsLive() const { return proto::applyResultSlotIsLive(resultCode); }

    static ControllerApplyDto fromJson(const QJsonObject& obj);
};

// Server policy, returned in the PUT/GET response.
// The one place the auth-failure codes are compared. Three response types carry
// the same `code` field and asked the same question three times.
//
// Sized construction, not `QLatin1String(sv.data())`: a string_view carries no
// null-termination guarantee, and the single-argument overload would run off
// the end of a view that is ever built from anything but a literal.
inline bool isAuthFailureCode(const QString& code) {
    const auto latin1 = [](std::string_view sv) {
        return QLatin1String(sv.data(), static_cast<qsizetype>(sv.size()));
    };
    return code == latin1(proto::kAuthCodeNotPaired) || code == latin1(proto::kAuthCodeBadProof);
}

struct HostFeatureGrant {
    bool granted = false;
    std::optional<QString> reason; // notSupported|backendUnavailable|denied, when !granted

    static HostFeatureGrant fromJson(const QJsonObject& obj);
};

// PUT /api/connections response; doubles as the error body. `sessionSalt` and
// `token` feed deriveSessionKey — a missing salt means a pre-protocol-1 server
// and no derivable key.
struct SessionResponse {
    std::optional<QString> connectionId;
    std::optional<QString> token;       // 8-hex (4 bytes BE)
    std::optional<QString> sessionSalt; // 16-hex (8 bytes, v1-v6) or 64-hex (32 bytes, v7+)
    int epoch = 0;
    int maxControllers = 16;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    // The 409 body's range. 0 means the server did not say, which is the only
    // honest reading of a mismatch whose bounds are missing.
    int supportedProtocol = 0;
    int supportedProtocolMin = 0;
    QList<ControllerApplyDto> controllers;
    HostFeatureGrant mouseControl;
    HostFeatureGrant keyboardControl;
    HostFeatureGrant clipboard;
    HostFeatureGrant screen;
    bool screenGrantPresent = false;
    std::optional<QString> error;
    // 401 cause: NOT_PAIRED | BAD_PROOF. Either is terminal.
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;
    // Set by the gateway when `reachable` is false, so the session FSM can name
    // the cause instead of showing one sentence for every kind of silence.
    reducer::TransportFailure failure = reducer::TransportFailure::None;

    bool unauthorized() const { return code.has_value() && isAuthFailureCode(*code); }

    static SessionResponse fromJson(const QJsonObject& obj);
};

// PUT /api/connections/{id}/controllers/{idx}. No token rotation on this route.
struct ControllerPutResponse {
    int epoch = 0;
    std::optional<ControllerApplyDto> controller;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool unauthorized() const { return code.has_value() && isAuthFailureCode(*code); }

    static ControllerPutResponse fromJson(const QJsonObject& obj);
};

// One applied controller from GET /api/connections/{id}.
struct SessionViewControllerDto {
    int ctrlIdx = 0;
    bool active = false;
    int appliedType = proto::kControllerTypeXbox;
    QString touchpadMode;
    // `capsPresent` distinguishes "the server omitted the block" from an
    // all-false fold, so reconcile only compares caps it was actually told.
    std::uint16_t caps = 0;
    bool capsPresent = false;
    // Absent on older satellites.
    std::optional<bool> motionSinkSupportedForType;
    std::optional<bool> motionBackendOk;

    static SessionViewControllerDto fromJson(const QJsonObject& obj);
};

// GET /api/connections/{id}: the reconcile endpoint's applied state.
struct SessionViewDto {
    std::optional<QString> connectionId;
    int epoch = 0;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    int maxControllers = 16;
    QList<SessionViewControllerDto> controllers;
    HostFeatureGrant mouseControl;
    HostFeatureGrant keyboardControl;
    HostFeatureGrant clipboard;
    HostFeatureGrant screen;
    bool screenGrantPresent = false;
    std::optional<QString> error;
    std::optional<QString> code;
    int httpStatus = 0;
    bool reachable = false;

    bool unauthorized() const { return code.has_value() && isAuthFailureCode(*code); }

    static SessionViewDto fromJson(const QJsonObject& obj);
};

// The receiver's own inventory for a feature slug. `supported` is the static
// fact; `available` is a coarse runtime read, absent when unreported.
struct HostCapabilityDto {
    bool supported = false;
    std::optional<bool> available;

    bool operator==(const HostCapabilityDto&) const = default;
};

// D-95 additive strategy option reported under `capabilities.host.screen.strategies[]`
// and `capabilities.host.sound.strategies[]`.
struct HostStrategyOptionDto {
    QString id;
    bool supported = false;
    bool available = false;
    std::optional<QString> reason;

    bool operator==(const HostStrategyOptionDto&) const = default;
    static HostStrategyOptionDto fromJson(const QJsonObject& obj);
};

// D-95 additive virtual display driver inventory reported under
// `capabilities.host.screen.virtualDisplayDriver`.
struct HostVirtualDisplayDriverDto {
    QString
        id; // satellite|sudovda|mttvdd|kwin|mutter|hyprland|sway|gamescope|cgvirtualdisplay|none
    bool installed = false;
    std::optional<QString> version;
    std::optional<QString> bundledVersion;
    QString versionState; // current|outdated|newer|unknown
    bool inDriverEncode = false;
    int maxRefreshHz = 0;

    bool operator==(const HostVirtualDisplayDriverDto&) const = default;
    static HostVirtualDisplayDriverDto fromJson(const QJsonObject& obj);
};

// D-95 additive display inventory item under `capabilities.host.screen.displays[]`.
struct HostDisplayDto {
    QString id;
    QString label;
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    bool hdr10 = false;
    bool primary = false;
    bool isVirtual = false;

    bool operator==(const HostDisplayDto&) const = default;
    static HostDisplayDto fromJson(const QJsonObject& obj);
};

// D-103 additive host encoder entry under `capabilities.host.screen.encoders[]`.
struct HostEncoderDto {
    QString codec;
    int maxWidth = 0;
    int maxHeight = 0;
    bool hdr10 = false;
    bool chroma444 = false;

    bool operator==(const HostEncoderDto&) const = default;
    static HostEncoderDto fromJson(const QJsonObject& obj);
};

// D-95 / D-103 additive screen capabilities under `capabilities.host.screen`.
struct HostScreenCapabilitiesDto {
    bool supported = false;
    std::optional<bool> available;
    QString strategyConfigured; // auto|virtual_driver_encode|virtual_capture|physical_mirror
    QString strategyActive;
    QList<HostStrategyOptionDto> strategies;
    std::optional<HostVirtualDisplayDriverDto> virtualDisplayDriver;
    QString hdrMode; // auto|sdr|hdr10
    bool hdr10Supported = false;
    std::optional<bool> hdrActive;
    bool matchClientMode = false;
    QString refreshMultiplier; // 1x|2x|4x|max
    bool blankPhysicalSupported = false;
    bool blankPhysicalEnabled = false;
    QString encoderName;
    bool softwareEncoder = false;
    QList<HostDisplayDto> displays;
    bool hasStrategyMetadata = false;

    // D-103 additive capability envelope.
    QStringList codecs;
    QList<HostEncoderDto> encoders;
    bool chroma444 = false;
    bool pyrowave = false;
    int virtualDisplayMaxWidth = 0;
    int virtualDisplayMaxHeight = 0;
    int virtualDisplayMaxRefreshHz = 0;
    int physicalMaxRefreshHz = 0;
    bool liveReconfigureSupported = true;
    QStringList pacingModes;
    bool hasD103Metadata = false;

    bool operator==(const HostScreenCapabilitiesDto&) const = default;
    static HostScreenCapabilitiesDto fromJson(const QJsonObject& obj);
};

// D-95 additive sound capabilities under `capabilities.host.sound`.
struct HostSoundCapabilitiesDto {
    bool supported = false;
    std::optional<bool> available;
    QString strategyConfigured; // auto|virtual_sink|loopback_shared
    QString strategyActive;
    QList<HostStrategyOptionDto> strategies;
    std::optional<bool> virtualAudioActive;
    double periodMs = 0.0;
    bool hasStrategyMetadata = false;

    bool operator==(const HostSoundCapabilitiesDto&) const = default;
    static HostSoundCapabilitiesDto fromJson(const QJsonObject& obj);
};

// One entry of the additive `backends[]` array: the host's full backend option
// list, most-preferred first. Read for the runtime-switched `audio` flag; the
// singular flattened backend fields below stay what every other caller uses.
struct CapabilitiesBackendDto {
    QString id;
    bool supported = false;
    bool available = false;
    // Whether this backend will materialize a pad with real audio endpoints
    // right now: its own ability AND the host's controllerAudio setting. Absent
    // on satellites predating controller audio, which reads as false.
    bool audio = false;
};

// GET /api/server/capabilities: live backend health. Unauthenticated, so it is
// the only pre-pairing signal that the receiver's driver stack is broken.
struct CapabilitiesDto {
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    QString serverVersion;
    QString macAddress;
    QStringList macAddresses;
    int maxControllers = 16;
    QString backendId;
    bool hasBackendBlock = false;
    bool backendSupported = false;
    bool backendAvailable = false;
    std::optional<QString> backendErrorCode;

    // Driver-level virtual-controller availability from GET /api/server/capabilities:
    // true when the host advertises an available backend, false when it reports one unavailable
    // (missing driver or macOS "none" stub), and nullopt for legacy satellites omitting `backend`.
    std::optional<bool> driverAvailable() const {
        if (!hasBackendBlock && backendId.isEmpty()) { return std::nullopt; }
        return backendAvailable;
    }
    bool motionAvailable = false;
    // An older satellite omits the `host` block entirely, so the client must
    // fall back to catalog-era defaults rather than read four false entries as
    // "the receiver can do nothing".
    bool hasHostBlock = false;
    HostCapabilityDto hostCatalog;
    HostCapabilityDto hostMouseControl;
    HostCapabilityDto hostKeyboardControl;
    HostCapabilityDto hostClipboard;
    HostCapabilityDto hostTouchPen;
    HostCapabilityDto hostRumble;
    bool hostPowerSleepSupported = false;
    bool hostPowerSleepAllowed = false;
    bool hostGamestreamEnabled = false;
    int hostGamestreamHttpPort = 47989;
    int hostGamestreamHttpsPort = 47984;
    bool hasHostScreen = false;
    HostCapabilityDto hostScreen;
    HostScreenCapabilitiesDto hostScreenDetail;
    bool hasHostSound = false;
    HostCapabilityDto hostSound;
    HostSoundCapabilitiesDto hostSoundDetail;
    // Additive; empty on satellites that predate the array.
    QList<CapabilitiesBackendDto> backends;
    // The top-level `controllerAudio` block: the host's audio switch split by
    // direction. `hasControllerAudioBlock` distinguishes ABSENT (unknown — an
    // older satellite may still carry audio, reported per-backend) from a
    // present block whose fields are false; reducer/HostAudioVerdict.h owns the
    // fold, so no other caller should read these four directly. A field missing
    // from a PRESENT block reads false, the opt-out the rest of this document
    // takes.
    bool hasControllerAudioBlock = false;
    bool controllerAudioEnabled = false;
    bool controllerAudioMic = false;
    bool controllerAudioSpeaker = false;
    bool controllerAudioHapticAudio = false;
    int httpStatus = 0;
    bool reachable = false;

    static CapabilitiesDto fromJson(const QJsonObject& obj);
};

// GET /api/host: compact (<300 B) unauthenticated probe for <800 ms parallel
// protocol auto-detection and LAN MAC deduplication (D-98, D-101).
struct HostProbeDto {
    QString software; // "satellite"
    QString machineId;
    QString hostName;
    QString serverVersion;
    int protocolVersion = proto::kProtocolVersionMin;
    QString macAddress;
    QStringList macAddresses;
    bool gamestreamEnabled = false;
    int gamestreamHttpPort = 47989;
    int gamestreamHttpsPort = 47984;
    int httpStatus = 0;
    bool reachable = false;

    bool ok() const { return reachable && httpStatus >= 200 && httpStatus <= 299; }

    static HostProbeDto fromJson(const QJsonObject& obj);
};

// GET /api/catalog sub-DTOs — the localized controller-type catalog behind the
// Emulate picker. Feature slugs are capability data the client only offers when
// it has code for them.
struct CatalogFeatureDto {
    bool supported = false;
    std::optional<QString> requires_; // structured code e.g. "vigembus>=1.17"
    // Empty means a pre-modes catalog: the client falls back to its prior
    // assumption rather than gating the feature off.
    QStringList modes;
};

// Optional hint for which detected pad a virtual type is the natural default
// for. The mapping policy lives on the server so new hardware needs no client
// release.
struct CatalogEmulatesDto {
    QString sdlType; // clients' SDL_GameControllerType vocabulary (ps4, ps5, …)
    QStringList usb; // lowercase "vid:pid" identities
};

struct CatalogTypeDto {
    int id = 0;
    QString slug;
    QString name;
    QString shortName;
    QString description;
    QString imageHref;
    QString imageEtag;
    // Keys are protocol constants (rumble, motion, …).
    QHash<QString, CatalogFeatureDto> features;
    std::optional<CatalogEmulatesDto> emulates;

    static CatalogTypeDto fromJson(const QJsonObject& obj);
};

struct CatalogHostFeatureDto {
    bool supported = false;
    QStringList modes; // valid descriptor touchpadMode values for this host feature
};

struct CatalogDto {
    QString locale;
    // Absent on the wire means 1 (a pre-versioning satellite), so an
    // unparsed DTO must never look like it agreed to the newest frames.
    int protocolVersion = proto::kProtocolVersionMin;
    // Catalog SCHEMA version, distinct from the wire protocol and the build. A
    // response omitting it is the legacy v1 catalog, so absent reads as 1 and
    // clients branch on schema level instead of sniffing for fields.
    int catalogVersion = 1;
    QString serverVersion;
    QString etag; // "<serverVersion>+<locale>" — cache key for If-None-Match
    QList<CatalogTypeDto> controllerTypes;
    QHash<QString, CatalogHostFeatureDto> hostFeatures;
    int httpStatus = 0;
    bool notModified = false; // 304 → caller serves its cache
    bool reachable = false;

    static CatalogDto fromJson(const QJsonObject& obj);
};

// Declarative per-controller desired state for the session/controller PUT body.
// Always sent WHOLE — a toggle is a re-send with one field changed, and the
// server converges.
struct ControllerDescriptor {
    int ctrlIdx = 0;
    std::uint8_t type = proto::kControllerTypeXbox;
    std::uint16_t caps = 0; // proto::kCap* word
    std::uint8_t touchpadMode = proto::kTouchpadModeOff;

    // `ctrlIdx` is included, though on the per-controller route the path's
    // index wins server-side anyway.
    QJsonObject toJson() const;
};

QJsonArray controllersJson(const QList<ControllerDescriptor>& descriptors);

// The chip a connection row renders: the persistent "have we paired?" axis
// crossed with the live "do we see it / is the session up?" axis.
//
// | LinkState  | Pairing axis    | Presence axis    | User-facing chip |
// |------------|-----------------|------------------|------------------|
// | Found      | unpaired        | seen             | "Found"          |
// | Stale      | broken (lost)   | any              | "Needs pairing"  |
// | Saved      | paired          | absent           | "Offline"        |
// | Ready      | paired          | seen, no session | "Ready"          |
// | Connecting | paired          | linking          | "Connecting…"    |
// | Connected  | paired          | live             | "Online"         |
// | Unstable   | paired          | faltering        | "Unsteady"       |
//
// Stale is entered by a terminal 401 or a close-notify(unpaired), which drops
// the key and stops auto-retry. Unstable enters at two consecutive missed
// heartbeat acks (the contract's "not responding" threshold) and recovers to
// Connected the moment an ack lands.
enum class LinkState : std::uint8_t { Found, Stale, Saved, Ready, Connecting, Connected, Unstable };

// What a physical controller's HARDWARE exposes, detected once at attach.
// Distinct from any user "forward this feature?" preference, so the slot card
// can tell "my pad has no gyro" apart from "gyro is switched off".
struct ControllerCapabilities {
    bool hasMotion = false;
    bool hasLightbar = false;
    // Gates both the Touchpad and the Mouse rows of the capability solver:
    // mouse is a routing of the touchpad, so a pad without one can't drive it.
    bool hasTouchpad = false;
    // Whether the pad carries rumble motors at all: the SDL probe for a
    // Standard slot, the parser family for a USB-direct claim. The wire fold
    // additionally requires a path that can drive them (CAP_RUMBLE is never
    // advertised for a Direct claim — no output write path exists yet).
    bool hasRumble = false;
    bool hasTriggerEffects = false;
    bool hasTriggerRumble = false;
    bool hasMicRoute = false;
    bool hasSpeakerRoute = false;
    bool hasHapticRoute = false;

    // For a wireless pad this is the controller's own charge; for a wired or
    // unknown one on the SDL path it is the HOST machine's battery, and for a
    // Direct-claimed pad it is the charge its own report carries. `batteryLevel`
    // is 0..100 or 0xFF for unknown, `batteryStatus` a
    // SatelliteClient::kBatteryStatus* constant. 0xFF / 0 until the first 30 s
    // poll (or the first Direct report) completes.
    std::uint8_t batteryLevel = 0xFF;
    std::uint8_t batteryStatus = 0;

    bool operator==(const ControllerCapabilities&) const = default;
};

struct ConnectionSummary {
    QString id;
    QString label;
    QString detail;
    LinkState live = LinkState::Saved;
    std::optional<QString> boundSlotId;
    QStringList boundSlotIds;

    bool operator==(const ConnectionSummary&) const = default;
};

// The live-stats numbers the slot card shows. `*Hz` are the current quantized
// rates, `*PeakHz` the high-water marks shown with a "~" when the live value is
// idle, `directPollHz` the independently-measured USB-direct poll rate (0 for a
// non-direct pad). All 0 until a reading lands; `hasAny()` gates the row.
struct SlotLiveRates {
    int gamepadHz = 0;
    int gamepadPeakHz = 0;
    int motionHz = 0;
    int motionPeakHz = 0;
    int directPollHz = 0;

    bool hasAny() const {
        return gamepadHz > 0 || gamepadPeakHz > 0 || motionHz > 0 || motionPeakHz > 0 ||
               directPollHz > 0;
    }
    bool operator==(const SlotLiveRates& o) const {
        return gamepadHz == o.gamepadHz && gamepadPeakHz == o.gamepadPeakHz &&
               motionHz == o.motionHz && motionPeakHz == o.motionPeakHz &&
               directPollHz == o.directPollHz;
    }
    bool operator!=(const SlotLiveRates& o) const { return !(*this == o); }
};

// The desktop clients expose no virtual touch-controller slot, so android's SlotInputType
// and physicalDeviceId have no counterpart here.
struct ControllerSlot {
    QString id;
    QString name;
    // 0 when the transport does not report one (Bluetooth through SDL).
    int vendorId = 0;
    int productId = 0;
    // The controls built into the machine Dish runs on (core/reducer/HostBuiltInPad.h).
    bool hostBuiltIn = false;
    // The bridge's identity for the pad here, empty for a synthetic: what a standing binding
    // follows.
    QString padIdentity;
    std::optional<QString> boundConnectionId;
    std::optional<ConnectionSummary> boundStatus;
    // The resolved type's localized short name for the "· as <type>" suffix.
    // Empty when unbound or the catalog offers no name, and the row then omits
    // the suffix rather than guessing.
    QString emulateName;
    bool isMoonlightBinding = false;
    int bindingSlotOrdinal = 0;
    int bindingHostCapacity = 0;
    std::optional<std::uint8_t> bindingResult;

    bool connected() const {
        return boundStatus.has_value() && boundStatus->live == LinkState::Connected;
    }

    bool registering() const {
        return connected() && !isMoonlightBinding && !bindingResult.has_value();
    }

    bool streaming() const {
        if (!connected()) { return false; }
        if (isMoonlightBinding) { return true; }
        return bindingResult.has_value() && proto::applyResultSlotIsLive(*bindingResult);
    }

    ControllerCapabilities capabilities;
    // A USB-direct (raw-HID) synthetic rather than an SDL pad. Direct streams
    // continuously, so its gamepad Hz reads live rather than as a "~peak".
    bool usbDirect = false;
    // Attached over Bluetooth. reducer::slotPathFields refuses USB-path fields
    // for a BT slot and twin-dedup hides BT twins last — the raw-HID claim is
    // USB-only, so a BT instance is never the claimed device. Always false for
    // a USB-direct synthetic.
    bool bluetooth = false;
    // A raw-joystick-backed SDL pad the "Configure controls" page may remap.
    // False for synthetics and SDL-recognised game controllers, which use SDL's
    // own mapping and ignore any remap, so the page entry must not show.
    bool remappable = false;
    SlotLiveRates liveRates;

    // Stamped in AppModel::rebuild() from the matching UsbController via
    // reducer::slotPathFields. `pathSupported` is false for a pad the raw-HID
    // gateway can't claim (an Xbox pad, which publishes no hidraw node).
    // Defaults are the inert "no controller" state.
    reducer::UsbPhase pathPhase = reducer::UsbPhase::Routed;
    reducer::PathChoice desiredPath = reducer::PathChoice::Standard;
    bool pathSupported = false;
    std::optional<reducer::DirectClaimFailure> directFailure;
    // A wireless receiver Dish reads directly while none of its controllers is
    // connected (reducer::modelCardFor): the card says it waits for one.
    bool waitingForController = false;
    // The slot can carry a binding. False for a receiver's card (reducer::modelCardFor), which
    // stands for the receiver and not for a pad and carries the path control only.
    bool bindable = true;

    // The raw-HID fast lane knows this model's report layout. Drives the
    // "Layout guessed" warn chip, which belongs on the Direct option card
    // because the risk exists only there. Always false for a Bluetooth pad.
    bool verifiedModel = false;

    // Controller audio. `micArmed` is "this slot's descriptor claims a
    // microphone" (route matched AND the per-binding toggle on) — the
    // condition for showing a mute control at all, because a mute over no
    // microphone is dead chrome. `micMuted` is the LOCAL mute truth
    // (MicMuteStore), shown unconditionally where armed: the pad's own lamp
    // may later be repainted by the host, but the app never reports a state it
    // did not decide.
    bool micArmed = false;
    bool micMuted = false;

    bool operator==(const ControllerSlot&) const = default;
};

struct RememberedWifi {
    QString id;
    QString name;
    QString ip;
    // Optional persisted hostname for manual DNS/Tailscale entries so reconnect
    // re-resolves when the IP changes. Absent in legacy JSON reads as empty.
    QString hostname;
    int udpPort = kDefaultUdpPort;
    int pairPort = kDefaultPairPort;
    int httpPort = kDefaultHttpPort;
    // Persisted so a remembered satellite that changes IP keeps its identity.
    QString machineId;
    // Auto-learned primary LAN MAC for zero-config Wake-on-LAN & LAN dedup.
    QString macAddress;

    DiscoveredServer toDiscovered() const;
    QJsonObject toJson() const;
    static RememberedWifi fromJson(const QJsonObject& obj);
};

QJsonArray rememberedListToJson(const QList<RememberedWifi>& list);
QList<RememberedWifi> rememberedListFromJson(const QJsonArray& arr);

// A typed user-facing notification. `kind` is a free-form tag for callers that
// want to dedup or categorise; the renderer does not switch on it. A persistent
// banner the user can't dismiss sets `dismissible` false.
struct DishNotification {
    enum class Severity : std::uint8_t { Info, Success, Warn, Error };

    // kDurationPersistent keeps the toast up until NotificationQueue::dismiss.
    static constexpr int kDurationShortMs = 3'500;
    static constexpr int kDurationLongMs = 6'000;
    static constexpr int kDurationPersistent = 0;

    int id = 0;
    QString kind;
    Severity severity = Severity::Info;
    QString message;
    bool dismissible = true;
    int durationMs = kDurationShortMs;
    // Optional per-toast action (e.g. "Undo" for D-91 bindings made by playing).
    // Empty when the toast carries no action.
    QString actionLabel;
    QString actionToken;
};

} // namespace dish::models
