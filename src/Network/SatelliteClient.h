// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Encrypted UDP data-plane session to one satellite: a raw Winsock socket, the
// session key/token, and the heartbeat and receive threads. Streams only, since
// topology moved to REST. Crypto is delegated to core/wire/SessionCrypto, which
// is frozen byte-exact against the satellite.

#pragma once

#include "core/Bits.h"
#include "core/diagnostics/WireCounters.h"
#include "core/model/Protocol.h"
#include "core/reducer/LatencyWindow.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/TouchpadRouting.h"
#include "core/thread/LatestValue.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/Seqlock.h"
#include "core/thread/SpscRing.h"
#include "architecture/TrackedMutex.h"
#include "core/thread/WorkerWake.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dish::source {
class PriorityRequester;
} // namespace dish::source

namespace dish::net {

// sendReport() runs on the SDL input thread. Every other public call is expected
// on one owner thread (Qt main), but setConnectionParams MAY land on a live
// session for a proactive re-key, so materialMtx_ makes the swap atomic against
// both loops.
class SatelliteClient {
  public:
    // Aliases of core/model/Protocol.h, the single Qt-free source.
    static constexpr std::uint16_t kMsgInput = proto::kMsgInput;
    static constexpr std::uint16_t kMsgHeartbeatPing = proto::kMsgHeartbeat;
    static constexpr std::uint16_t kMsgHeartbeatAck = proto::kMsgHeartbeatAck;
    static constexpr std::uint16_t kMsgRumble = proto::kMsgRumble;
    static constexpr std::uint16_t kMsgMotion = proto::kMsgMotion;
    static constexpr std::uint16_t kMsgBattery = proto::kMsgBattery;
    static constexpr std::uint16_t kMsgTouchpad = proto::kMsgTouchpad;
    static constexpr std::uint16_t kMsgLightbar = proto::kMsgLightbar;
    static constexpr std::uint16_t kMsgSessionClose = proto::kMsgSessionClose;
    static constexpr std::uint16_t kMsgTriggerEffects = proto::kMsgTriggerEffects;
    static constexpr std::uint16_t kMsgPlayerLeds = proto::kMsgPlayerLeds;
    static constexpr std::uint16_t kMsgMicAudio = proto::kMsgMicAudio;
    static constexpr std::uint16_t kMsgSpeakerAudio = proto::kMsgSpeakerAudio;
    static constexpr std::uint16_t kMsgHapticAudio = proto::kMsgHapticAudio;
    static constexpr std::uint16_t kMsgMicLed = proto::kMsgMicLed;
    static constexpr std::uint16_t kMsgPointer = proto::kMsgPointer;
    static constexpr std::uint16_t kMsgPointerRefused = proto::kMsgPointerRefused;
    static constexpr std::uint16_t kMsgScreenState = proto::kMsgScreenState;
    static constexpr std::uint16_t kMsgKeyboard = proto::kMsgKeyboard;
    static constexpr std::uint16_t kMsgText = proto::kMsgText;
    static constexpr std::uint16_t kMsgPointerAbs = proto::kMsgPointerAbs;
    static constexpr std::uint16_t kMsgPointerRel = proto::kMsgPointerRel;
    static constexpr std::uint16_t kMsgTouch = proto::kMsgTouch;
    static constexpr std::uint16_t kMsgPen = proto::kMsgPen;
    static constexpr std::uint16_t kMsgClipboard = proto::kMsgClipboard;
    static constexpr std::uint16_t kMsgSessionMode = proto::kMsgSessionMode;

    // Carried in the REST descriptor's caps object.
    static constexpr std::uint16_t kCapAnalogTriggers = proto::kCapAnalogTriggers;
    static constexpr std::uint16_t kCapRumble = proto::kCapRumble;
    static constexpr std::uint16_t kCapMotion = proto::kCapMotion;
    static constexpr std::uint16_t kCapLightbar = proto::kCapLightbar;
    static constexpr std::uint16_t kCapTriggerEffects = proto::kCapTriggerEffects;
    static constexpr std::uint16_t kCapPlayerLeds = proto::kCapPlayerLeds;
    static constexpr std::uint16_t kCapMic = proto::kCapMic;
    static constexpr std::uint16_t kCapSpeaker = proto::kCapSpeaker;
    static constexpr std::uint16_t kCapHapticAudio = proto::kCapHapticAudio;
    static constexpr std::uint16_t kCapExtendedButtons = proto::kCapExtendedButtons;

    // Wire values, mirroring satellite/src/core/types.h.
    static constexpr std::uint8_t kBatteryLevelUnknown = 0xFF;
    static constexpr std::uint8_t kBatteryStatusUnknown = 0;
    static constexpr std::uint8_t kBatteryStatusDischarging = 1;
    static constexpr std::uint8_t kBatteryStatusCharging = 2;
    static constexpr std::uint8_t kBatteryStatusFull = 3;
    static constexpr std::uint8_t kBatteryStatusWired = 4;

    // Pinned to satellite types.h HEARTBEAT_INTERVAL_SEC / HEARTBEAT_MISS_MAX.
    static constexpr std::uint32_t kHeartbeatIntervalMs = 2000;
    static constexpr int kHeartbeatMissNotResponding = 2;
    static constexpr int kHeartbeatMissMax = 5;

    SatelliteClient();
    ~SatelliteClient();

    SatelliteClient(const SatelliteClient&) = delete;
    SatelliteClient& operator=(const SatelliteClient&) = delete;
    SatelliteClient(SatelliteClient&&) = delete;
    SatelliteClient& operator=(SatelliteClient&&) = delete;

    // Returns true on success. On failure the client is left closed.
    bool openSocket(const std::string& ip, int port);
    void closeSocket();

    // Takes the HKDF-derived session key, never the raw pairing key. Must be
    // called after every session PUT: the token and salt rotate there, and this
    // restarts both counters at 1, which is only safe against a fresh key.
    //
    // `settledProtocolVersion` is the version the satellite echoed for THIS
    // session, not the version this client offered — a pre-versioning satellite
    // ignores the offer and answers 1. It keys the 0x000C frame shape, so it
    // rotates with the token rather than being set once: passing our own
    // version by reflex is exactly the bug that would send 19-byte frames to a
    // 16-byte decoder.
    void setConnectionParams(const std::array<std::uint8_t, 4>& token,
                             const std::array<std::uint8_t, 32>& key, int settledProtocolVersion);

    // The version in force for the live session; proto::kProtocolVersionMin
    // until the first setConnectionParams.
    int settledProtocolVersion() const {
        return settledProtocolVersion_.load(std::memory_order_relaxed);
    }

    // Hot path: called directly from the SDL input thread. `extButtons` is the
    // protocol 4 word (proto::kExtButton*); it leaves only on a session settled
    // at 4, as the shape of the frame keys on the settled version.
    void sendReport(int controllerIndex, std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt,
                    std::int16_t lx, std::int16_t ly, std::int16_t rx, std::int16_t ry,
                    std::uint32_t extButtons);

    // `base` with `cap` set when `has` holds; the capability words are std::uint16_t, which an
    // OR would promote to int.
    static std::uint16_t withCapability(std::uint16_t base, std::uint16_t cap, bool has) {
        return has ? bits::low16(bits::u32(base) | bits::u32(cap)) : base;
    }

    static std::uint16_t withLightbarCapability(std::uint16_t base, bool hasLightbar) {
        return withCapability(base, kCapLightbar, hasLightbar);
    }

    static std::uint16_t withMotionCapability(std::uint16_t base, bool hasMotion) {
        return withCapability(base, kCapMotion, hasMotion);
    }

    static std::uint16_t withRumbleCapability(std::uint16_t base, bool hasRumble) {
        return withCapability(base, kCapRumble, hasRumble);
    }

    // Protocol 2. These advertise an ACTUATOR, not a pad feature: the satellite
    // gates 0x0010 / 0x0011 on them, so a slot that cannot land the report must
    // not set the bit or the host's effect goes into a hole.
    static std::uint16_t withTriggerEffectsCapability(std::uint16_t base, bool hasTriggerEffects) {
        return withCapability(base, kCapTriggerEffects, hasTriggerEffects);
    }

    static std::uint16_t withPlayerLedsCapability(std::uint16_t base, bool hasPlayerLeds) {
        return withCapability(base, kCapPlayerLeds, hasPlayerLeds);
    }

    // Controller audio. Same actuator/source rule: kCapMic promises the client
    // sources 0x0012 (and lands the 0x0014 lamp, which rides it), kCapSpeaker
    // that it plays 0x0013. Independent directions — the fold sets each only
    // where the matching audio route exists (core/reducer/FeedbackRouting.h).
    static std::uint16_t withMicCapability(std::uint16_t base, bool hasMic) {
        return withCapability(base, kCapMic, hasMic);
    }

    static std::uint16_t withSpeakerCapability(std::uint16_t base, bool hasSpeaker) {
        return withCapability(base, kCapSpeaker, hasSpeaker);
    }

    // Protocol 3. kCapHapticAudio promises the client plays 0x0015 into the
    // pad's own actuator lanes; without it the host reduces those lanes to
    // 0x0009 rumble, so the bit is set only where the 4-channel route exists.
    static std::uint16_t withHapticAudioCapability(std::uint16_t base, bool hasHapticAudio) {
        return withCapability(base, kCapHapticAudio, hasHapticAudio);
    }

    // Protocol 4. The house rule again: the bit says this pad SOURCES the
    // extended-buttons word, so only a slot whose input has one of those
    // buttons sets it.
    static std::uint16_t withExtendedButtonsCapability(std::uint16_t base,
                                                       bool hasExtendedButtons) {
        return withCapability(base, kCapExtendedButtons, hasExtendedButtons);
    }

    // Axes are the satellite's right-handed frame (+X right, +Y up, +Z toward
    // player); SDL already applies the manufacturer rotation for HIDAPI pads, so
    // samples arrive in that frame. Scale: gyro LSB = 2000/32767 deg/s, accel LSB
    // = 4/32767 g. `timestampDeltaUs` is 0 on the controller's first packet.
    void sendMotion(int controllerIndex, std::int16_t gyroX, std::int16_t gyroY, std::int16_t gyroZ,
                    std::int16_t accelX, std::int16_t accelY, std::int16_t accelZ,
                    std::uint32_t timestampDeltaUs);

    // `level` is 0..100 or kBatteryLevelUnknown; `status` a kBatteryStatus*.
    void sendBattery(int controllerIndex, std::uint8_t level, std::uint8_t status);

    // `eventTimeMs` is the sender-side uptime stamp; the host's mouse-mode timing
    // depends on it, so it is not optional. Coordinates are normalised int16.
    // `rightPressed` and `scrollV` are the POINTER frame's (protocol 2); a v1
    // session has nowhere to put them and drops them.
    void sendTouchpad(int controllerIndex, bool finger0Active, std::uint8_t finger0Id,
                      std::int16_t finger0X, std::int16_t finger0Y, bool finger1Active,
                      std::uint8_t finger1Id, std::int16_t finger1X, std::int16_t finger1Y,
                      bool buttonPressed, std::uint32_t eventTimeMs, bool rightPressed = false,
                      std::int16_t scrollV = 0);

    // Protocol 5 controller-free session pointer (0x0016): 18-byte TouchpadReportV2 with NO
    // ctrlIdx, length-extended to 24 bytes (scrollH + eventTimeUs) on Protocol 7+.
    bool sendSessionPointer(bool finger0Active, std::uint8_t finger0Id, std::int16_t finger0X,
                            std::int16_t finger0Y, bool finger1Active, std::uint8_t finger1Id,
                            std::int16_t finger1X, std::int16_t finger1Y, bool buttonPressed,
                            std::uint32_t eventTimeMs, bool rightPressed = false,
                            std::int16_t scrollV = 0, std::int16_t scrollH = 0,
                            std::uint32_t eventTimeUs = 0);

    // ── Protocol 7 Desktop Input, Touch/Pen, Clipboard, and Session Mode ─────
    struct TouchContactV7 {
        std::uint32_t pointerId = 0;
        std::uint8_t eventType = proto::kTouchEventMove;
        std::uint8_t rotationDeg = 0xFFU;
        std::uint16_t normX = 0;
        std::uint16_t normY = 0;
        std::uint16_t pressure = 0;
        std::uint16_t contactRadius = 0;
    };

    bool sendKeyboard(std::uint16_t hidUsage, std::uint8_t flags, std::uint8_t modifiers,
                      std::uint16_t seq, std::uint32_t eventTimeUs);
    bool sendText(std::uint16_t seq, const char* utf8, std::size_t utf8Len);
    bool sendPointerAbs(std::uint16_t normX, std::uint16_t normY, std::uint8_t buttons,
                        std::uint8_t flags, std::int16_t wheelV, std::int16_t wheelH,
                        std::uint16_t seq, std::uint32_t eventTimeUs);
    bool sendPointerRel(std::int16_t dx, std::int16_t dy, std::uint8_t buttons, std::uint8_t flags,
                        std::int16_t wheelV, std::int16_t wheelH, std::uint32_t eventTimeUs);
    bool sendTouchV7(const TouchContactV7* contacts, std::size_t count,
                     std::uint8_t displayTarget = 0);
    bool sendPenV7(std::uint8_t eventType, std::uint8_t toolAndBtns, std::uint16_t normX,
                   std::uint16_t normY, std::uint16_t pressure, std::int16_t tiltXDeg,
                   std::int16_t tiltYDeg, std::uint16_t rotationDeg, std::uint32_t eventTimeUs);
    bool sendClipboardChunk(std::uint32_t transferId, std::uint16_t chunkIdx,
                            std::uint16_t chunkTotal, std::uint8_t flags, const std::uint8_t* utf8,
                            std::size_t utf8Len);
    bool sendSessionMode(std::uint8_t mode, std::uint8_t reason, std::uint16_t flags = 0,
                         std::uint32_t screenEpoch = 0);

    static std::array<std::uint8_t, 24>
    encodeSessionPointerV7Payload(const reducer::TouchpadForward& f, std::int16_t scrollH,
                                  std::uint32_t eventTimeUs);
    static std::array<std::uint8_t, 10>
    encodeKeyboardPayload(std::uint16_t hidUsage, std::uint8_t flags, std::uint8_t modifiers,
                          std::uint16_t seq, std::uint32_t eventTimeUs);
    static std::array<std::uint8_t, 16>
    encodePointerAbsPayload(std::uint16_t normX, std::uint16_t normY, std::uint8_t buttons,
                            std::uint8_t flags, std::int16_t wheelV, std::int16_t wheelH,
                            std::uint16_t seq, std::uint32_t eventTimeUs);
    static std::array<std::uint8_t, 14>
    encodePointerRelPayload(std::int16_t dx, std::int16_t dy, std::uint8_t buttons,
                            std::uint8_t flags, std::int16_t wheelV, std::int16_t wheelH,
                            std::uint32_t eventTimeUs);
    static std::array<std::uint8_t, 18>
    encodePenPayload(std::uint8_t eventType, std::uint8_t toolAndBtns, std::uint16_t normX,
                     std::uint16_t normY, std::uint16_t pressure, std::int16_t tiltXDeg,
                     std::int16_t tiltYDeg, std::uint16_t rotationDeg, std::uint32_t eventTimeUs);
    static std::array<std::uint8_t, 8> encodeSessionModePayload(std::uint8_t mode,
                                                                std::uint8_t reason,
                                                                std::uint16_t flags,
                                                                std::uint32_t screenEpoch);

    // MSG_MIC_AUDIO: ctrlIdx(1) + seq(u16 BE) + exactly one 20 ms Opus packet.
    // `seq` wraps and exists only for the receiver's gap detection and
    // late-drop; the caller advances it once per encoded frame. An empty packet
    // is malformed by contract (a DTX silence frame is a 1-byte packet, not an
    // empty one) and is refused here, as is a packet the datagram ceiling
    // cannot carry. Returns false when nothing was sent.
    bool sendMicAudio(int controllerIndex, std::uint16_t seq, const std::uint8_t* opus,
                      std::size_t opusLen);

    // The 3-byte header both audio messages carry ahead of their Opus bytes,
    // big-endian unlike the LE up-stream payloads: it mirrors the satellite's
    // own encodeAudioFrameHeader (core/types.h). Explicit shifts keep it
    // host-byte-order-independent.
    static std::array<std::uint8_t, 3> encodeAudioFrameHeader(std::uint8_t controllerIndex,
                                                              std::uint16_t seq);

    // MSG_MOTION inner payload, after the 4-byte type+length header: ctrlIdx +
    // 6×i16 + u32, little-endian to match the satellite's decodeMotionReport.
    static std::array<std::uint8_t, 17>
    encodeMotionPayload(std::uint8_t controllerIndex, std::int16_t gyroX, std::int16_t gyroY,
                        std::int16_t gyroZ, std::int16_t accelX, std::int16_t accelY,
                        std::int16_t accelZ, std::uint32_t timestampDeltaUs);

    // ctrlIdx + level + status.
    static std::array<std::uint8_t, 3>
    encodeBatteryPayload(std::uint8_t controllerIndex, std::uint8_t level, std::uint8_t status);

    // ctrlIdx(1) + flags(1) + f0(id1 x2 y2) + f1(id1 x2 y2) + eventTimeMs(u32),
    // little-endian. flags bit0 = finger0 active, bit1 = finger1, bit2 = button.
    // The 15 bytes after ctrlIdx match satellite types.h::TouchpadReport.
    static std::array<std::uint8_t, 16>
    encodeTouchpadPayload(std::uint8_t controllerIndex, bool finger0Active, std::uint8_t finger0Id,
                          std::int16_t finger0X, std::int16_t finger0Y, bool finger1Active,
                          std::uint8_t finger1Id, std::int16_t finger1X, std::int16_t finger1Y,
                          bool buttonPressed, std::uint32_t eventTimeMs);

    // Protocol 2's POINTER frame on the same opcode: ctrlIdx(1) +
    // fingerFlags(1) + buttons(1) + f0(id1 x2 y2) + f1(id1 x2 y2) +
    // eventTimeMs(u32) + scrollV(i16), little-endian. The click that was
    // flags bit2 in v1 is buttons bit0 here.
    static std::array<std::uint8_t, 19> encodePointerPayload(std::uint8_t controllerIndex,
                                                             const reducer::TouchpadForward& f);

    // Protocol 5 session pointer (0x0016): exact 18-byte TouchpadReportV2 without ctrlIdx.
    static std::array<std::uint8_t, 18>
    encodeSessionPointerPayload(const reducer::TouchpadForward& f);

    // MSG_INPUT, sized by the settled version: ctrlIdx(1) + the 12-byte XUSB
    // report, then from protocol 4 the extended-buttons word (u32 LE). A fixed
    // record rather than a vector, because sendReport is the hot path.
    static constexpr std::size_t kInputFrameMaxBytes =
        1 + static_cast<std::size_t>(proto::kInputExtendedPayloadBytes);
    struct InputFrame {
        std::array<std::uint8_t, kInputFrameMaxBytes> bytes{};
        std::size_t length = 0;
    };
    static InputFrame encodeInputPayload(int settledVersion, std::uint8_t controllerIndex,
                                         std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt,
                                         std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                         std::int16_t ry, std::uint32_t extButtons);

    struct TriggerEffectsMessage {
        int controllerIndex = 0;
        // The game's own DualSense effect blocks, left then right, forwarded
        // verbatim by the satellite. Never interpreted here: byte 0 of each is
        // the effect mode and the remaining ten are its parameters, and a
        // client that "understood" them would be guessing at firmware.
        std::array<std::uint8_t, proto::kTriggerEffectBlockBytes> left{};
        std::array<std::uint8_t, proto::kTriggerEffectBlockBytes> right{};
    };

    using TriggerEffectsHandler = std::function<void(const TriggerEffectsMessage&)>;
    void setTriggerEffectsHandler(TriggerEffectsHandler handler);

    static constexpr std::size_t kTriggerEffectsPayloadLen =
        1 + static_cast<std::size_t>(proto::kTriggerEffectsPayloadBytes);

    // Header already stripped. Fixed 23 bytes: ctrlIdx(1) + left(11) + right(11).
    static std::optional<TriggerEffectsMessage>
    parseTriggerEffectsMessage(const std::uint8_t* payload, std::size_t len);

    struct PlayerLedsMessage {
        int controllerIndex = 0;
        std::uint8_t ledMask = 0; // bit 0 = leftmost LED
    };

    using PlayerLedsHandler = std::function<void(const PlayerLedsMessage&)>;
    void setPlayerLedsHandler(PlayerLedsHandler handler);

    static constexpr std::size_t kPlayerLedsPayloadLen = 2;

    // Header already stripped. Fixed 2 bytes: ctrlIdx(1) + ledMask(1).
    static std::optional<PlayerLedsMessage> parsePlayerLedsMessage(const std::uint8_t* payload,
                                                                   std::size_t len);

    struct SpeakerAudioMessage {
        int controllerIndex = 0;
        std::uint16_t seq = 0;
        // One Opus packet, borrowed from the receive buffer: valid only for the
        // duration of the handler call, so a consumer that queues must copy.
        // Opus packets are self-delimiting, so the length IS the packet.
        const std::uint8_t* opus = nullptr;
        std::size_t opusLen = 0;
    };

    using SpeakerAudioHandler = std::function<void(const SpeakerAudioMessage&)>;
    void setSpeakerAudioHandler(SpeakerAudioHandler handler);

    // kMsgHapticAudio has the speaker message's exact shape (one stereo Opus
    // packet behind ctrlIdx + seq), so it shares the struct, the parser and
    // the borrowing contract; only the handler differs.
    using HapticAudioHandler = std::function<void(const SpeakerAudioMessage&)>;
    void setHapticAudioHandler(HapticAudioHandler handler);

    // Header already stripped. Floor kAudioWireMinPayloadLen (header + at least
    // one Opus byte); everything past the header is the packet.
    static constexpr std::size_t kAudioWireMinPayloadLen =
        static_cast<std::size_t>(proto::kAudioWireMinPayloadBytes);
    static std::optional<SpeakerAudioMessage> parseSpeakerAudioMessage(const std::uint8_t* payload,
                                                                       std::size_t len);

    struct MicLedMessage {
        int controllerIndex = 0;
        std::uint8_t state = 0; // proto::kMicLedState*
    };

    using MicLedHandler = std::function<void(const MicLedMessage&)>;
    void setMicLedHandler(MicLedHandler handler);

    // Header already stripped. Exactly 2 bytes — ctrlIdx(1) + state(1) — and
    // the state must be a known kMicLedState*: an unknown lamp mode can only
    // come from a host speaking something we do not, so it is dropped rather
    // than guessed at (the same rule as the satellite's own decoder).
    static constexpr std::size_t kMicLedPayloadLen = 2;
    static std::optional<MicLedMessage> parseMicLedMessage(const std::uint8_t* payload,
                                                           std::size_t len);

    struct RumbleMessage {
        int controllerIndex = 0;
        std::uint16_t strongMagnitude = 0;
        std::uint16_t weakMagnitude = 0;
        std::uint16_t durationMs = 0;
    };

    using RumbleHandler = std::function<void(const RumbleMessage&)>;
    void setRumbleHandler(RumbleHandler handler);

    static constexpr std::size_t kRumblePayloadLen = 7;

    // Header already stripped. Fixed 7 bytes: ctrlIdx(1) strong(2) weak(2)
    // durMs(2), big-endian unlike the LE up-stream payloads.
    static std::optional<RumbleMessage> parseRumbleMessage(const std::uint8_t* payload,
                                                           std::size_t len);

    struct LightbarMessage {
        int controllerIndex = 0;
        std::uint8_t r = 0;
        std::uint8_t g = 0;
        std::uint8_t b = 0;
    };

    using LightbarHandler = std::function<void(const LightbarMessage&)>;
    void setLightbarHandler(LightbarHandler handler);

    // ctrlIdx + r + g + b.
    static std::optional<LightbarMessage> parseLightbarMessage(const std::uint8_t* payload,
                                                               std::size_t len);

    // backendAvailable(1) + totalActiveControllers(1) + epoch(u16 BE) +
    // activeBitmap(u16 BE). Drives the reconcile loop.
    struct HeartbeatAck {
        bool backendAvailable = false;
        std::uint8_t totalActiveControllers = 0;
        std::uint16_t epoch = 0;
        std::uint16_t activeBitmap = 0;
    };

    // nullopt for a short payload, which is the bare ack an older server sends:
    // it still counts for liveness but carries nothing to reconcile against.
    static std::optional<HeartbeatAck> parseHeartbeatAck(const std::uint8_t* payload,
                                                         std::size_t len);

    struct PointerRefusedMessage {
        bool refused = false;
    };

    using PointerRefusedHandler = std::function<void(const PointerRefusedMessage&)>;
    void setPointerRefusedHandler(PointerRefusedHandler handler);

    static constexpr std::size_t kPointerRefusedPayloadLen =
        static_cast<std::size_t>(proto::kPointerRefusedPayloadBytes);
    static std::optional<PointerRefusedMessage>
    parsePointerRefusedMessage(const std::uint8_t* payload, std::size_t len);

    // Protocol 6: server-pushed screen epoch notice (0x0018, 4-byte u32 BE).
    struct ScreenStateMessage {
        std::uint32_t screenEpoch = 0;
    };

    using ScreenStateHandler = std::function<void(const ScreenStateMessage&)>;
    void setScreenStateHandler(ScreenStateHandler handler);

    static constexpr std::size_t kScreenStatePayloadLen =
        static_cast<std::size_t>(proto::kScreenStatePayloadBytes);
    static std::optional<ScreenStateMessage> parseScreenStateMessage(const std::uint8_t* payload,
                                                                     std::size_t len);

    // Protocol 7: bidirectional opt-in UTF-8 clipboard chunk (0x001F).
    struct ClipboardMessage {
        std::uint32_t transferId = 0;
        std::uint16_t chunkIdx = 0;
        std::uint16_t chunkTotal = 0;
        std::uint8_t flags = 0;
        std::uint8_t mimeType = proto::kClipboardMimeUtf8;
        const std::uint8_t* utf8 = nullptr; // borrowed from receive buffer
        std::size_t utf8Len = 0;
    };
    using ClipboardHandler = std::function<void(const ClipboardMessage&)>;
    void setClipboardHandler(ClipboardHandler handler);
    static std::optional<ClipboardMessage> parseClipboardMessage(const std::uint8_t* payload,
                                                                 std::size_t len);

    // Protocol 7: host -> client Game/Desktop session mode notice (0x0020).
    struct SessionModeMessage {
        std::uint8_t mode = proto::kSessionModeDesktop;
        std::uint8_t reason = proto::kSessionModeReasonAutoApp;
        std::uint16_t flags = 0;
        std::uint32_t screenEpoch = 0;
    };
    using SessionModeHandler = std::function<void(const SessionModeMessage&)>;
    void setSessionModeHandler(SessionModeHandler handler);
    static constexpr std::size_t kSessionModePayloadLen =
        static_cast<std::size_t>(proto::kSessionModePayloadBytes);
    static std::optional<SessionModeMessage> parseSessionModeMessage(const std::uint8_t* payload,
                                                                     std::size_t len);

    // Controls whether HEARTBEAT (0x0002) appends the 4-byte BE screenEpoch
    // payload. Must be active only on a protocol 6+ session holding the `screen`
    // grant; when false, HEARTBEAT stays 0 bytes (byte-identical to v1..v5).
    // Lock-free atomic update safe from the GUI thread while heartbeatLoop runs.
    void setScreenEpoch(bool grantActive, std::uint32_t screenEpoch) noexcept {
        clientScreenEpoch_.store(screenEpoch, std::memory_order_relaxed);
        screenGrantActive_.store(grantActive, std::memory_order_release);
    }

    // Tear-free snapshot of the latest MSG_SCREEN_STATE epoch received; nullopt
    // before the first notice or after setConnectionParams / closeSocket.
    std::optional<std::uint32_t> latestScreenEpoch() const noexcept {
        const std::uint64_t packed = latestScreenEpoch_.load(std::memory_order_acquire);
        if ((packed & (std::uint64_t{1} << 32U)) == 0U) { return std::nullopt; }
        return static_cast<std::uint32_t>(packed & 0xFFFFFFFFULL);
    }

    // Invoked on the receive thread.
    using HeartbeatAckHandler = std::function<void(const HeartbeatAck&)>;
    void setHeartbeatAckHandler(HeartbeatAckHandler handler);

    // Invoked on the receive thread with the proto::kCloseReason* byte, which the
    // session maps to a teardown action.
    using CloseHandler = std::function<void(std::uint8_t reason)>;
    void setCloseHandler(CloseHandler handler);

    void startHeartbeat();
    void stopHeartbeat();
    // Before startReceiveLoop: what the receive thread asks for its priority through as it
    // starts. None asks for nothing.
    void setPriorityRequester(const source::PriorityRequester* requester) { priority_ = requester; }
    void startReceiveLoop();
    void stopReceiveLoop();

    bool isOpen() const { return sock_.load(std::memory_order_acquire) >= 0; }
    bool isAlive() const { return connectionAlive_.load(std::memory_order_relaxed); }
    int missedAcks() const { return missedAcks_.load(std::memory_order_relaxed); }
    // Tear-free snapshot of the latest enriched heartbeat ack; nullopt before the first ack, after
    // setConnectionParams() reset, or after closeSocket().
    std::optional<HeartbeatAck> latestHeartbeatAck() const {
        const auto unpacked = proto::unpackHeartbeatAck(latestAck_.load(std::memory_order_acquire));
        if (!unpacked.has_value()) { return std::nullopt; }
        return HeartbeatAck{unpacked->backendAvailable, unpacked->totalActiveControllers,
                            unpacked->epoch, unpacked->activeBitmap};
    }
    // Poll alternatives derived from latestHeartbeatAck(). -1 until the first enriched ack.
    std::int32_t serverEpoch() const {
        const auto ack = latestHeartbeatAck();
        return ack.has_value() ? static_cast<std::int32_t>(ack->epoch) : -1;
    }
    std::int32_t serverBitmap() const {
        const auto ack = latestHeartbeatAck();
        return ack.has_value() ? static_cast<std::int32_t>(ack->activeBitmap) : -1;
    }
    std::int8_t backendAvailable() const {
        const auto ack = latestHeartbeatAck();
        return ack.has_value() ? static_cast<std::int8_t>(ack->backendAvailable ? 1 : 0) : -1;
    }
    std::int8_t activeControllerCount() const {
        const auto ack = latestHeartbeatAck();
        return ack.has_value() ? static_cast<std::int8_t>(ack->totalActiveControllers) : -1;
    }
    // -1 if no SESSION_CLOSE arrived. Non-negative is terminal immediately, so
    // the alive-poll need not wait out the heartbeat death count.
    std::int32_t sessionCloseReason() const {
        return sessionCloseReason_.load(std::memory_order_relaxed);
    }
    bool pointerRefused() const { return pointerRefused_.load(std::memory_order_relaxed); }
    // The next counter value, for the proactive re-PUT guard. Clamped rather than
    // truncated so that past exhaustion the poll keeps reading "re-PUT needed"
    // instead of wrapping back under the threshold.
    std::uint32_t sendCounter() const {
        return reducer::clampedSendCounter(sendCounter_.load(std::memory_order_relaxed));
    }

    // Datagrams dropped because the socket's send buffer was full: the socket never blocks, so a
    // burst the network cannot take is dropped, as the network itself would.
    std::uint64_t softDrops() const { return softDrops_.load(std::memory_order_relaxed); }

    // Half the median of the sliding heartbeat-RTT window. Zeroed by
    // setConnectionParams so the readout always answers the current session.
    // Polled from the main thread; samples land on the receive thread.
    struct LatencySnapshot {
        double oneWayMs = 0.0;
        int samples = 0;
    };
    LatencySnapshot latencySnapshot() const;

    // The same window's round trips for the diagnostics page, emptied with it.
    reducer::LatencySummary latencySummary() const;

    // What this session put on the wire and what came back, per message kind, for the support
    // report. Counted by every sending thread and the receive thread with one relaxed add each.
    diagnostics::WireCounts wireCounts() const { return wireCounters_.counts(); }

  private:
    // Test-only seam to park the send counter near exhaustion.
    friend class SatelliteClientTestAccess;

    // False when nothing went on the wire: no socket, counter exhausted, a re-key
    // under way, the AEAD refused, a full send buffer, or the payload is over the
    // datagram ceiling (the one-time logged refusal — see the guard in the definition).
    bool sendEncrypted(std::uint16_t msgType, const std::uint8_t* payload, std::size_t len);
    bool sendEncryptedParts(std::uint16_t msgType, const std::uint8_t* prefix,
                            std::size_t prefixLen, const std::uint8_t* payload,
                            std::size_t payloadLen);
    void heartbeatLoop();
    void receiveLoop();
    // Copies the datagram to the stack and opens it there; the receive loop opens its own buffer
    // in place.
    void processIncoming(const std::uint8_t* buf, std::size_t n);
    void processIncomingInPlace(std::uint8_t* buf, std::size_t n);

    struct Material {
        std::array<std::uint8_t, 4> token{};
        std::array<std::uint8_t, 32> key{};
    };
    // False on a torn read, a re-key being written; `generation` is the write it came from.
    bool readMaterial(Material& out, std::uint32_t& generation) const;
    bool decryptIncoming(std::uint8_t* buf, std::size_t n, unsigned long long& plainLen);
    void dispatchIncoming(std::uint16_t msgType, const std::uint8_t* body, std::size_t bodyLen);
    void recordAckLatency();
    void onHeartbeatAck(const std::uint8_t* body, std::size_t bodyLen);
    void onSessionClose(const std::uint8_t* body, std::size_t bodyLen);
    void onPointerRefused(const std::uint8_t* body, std::size_t bodyLen);
    void onScreenState(const std::uint8_t* body, std::size_t bodyLen);
    void startTxLoop();
    void stopTxLoop();
    void txLoop();
    void sealAndSendOnTx(std::uint16_t msgType, const std::uint8_t* payload, std::size_t len,
                         std::uint32_t generation);
    // Moves the receive thread's round trips into the window. Caller holds latencyMtx_.
    void drainLatencySamplesLocked() const;

    struct TxPacket {
        std::uint16_t msgType = 0;
        std::uint16_t len = 0;
        std::uint32_t generation = 0;
        std::array<std::uint8_t, proto::kUdpMaxInnerPayloadBytes> payload{};
    };
    static constexpr std::size_t kTxQueueCapacity = 4096;
    using TxQueue = thread::MpscQueue<TxPacket, kTxQueueCapacity>;

    std::atomic<int> sock_{-1};
    sockaddr_in dest_{};
    // Session material: written by a re-key under materialMtx_, copied out by txThread_ and the
    // receive thread through the seqlock. txThread_ verifies materialSeq_.generation() before and
    // after drawing a counter, so a counter from a new key never leaves under the old.
    thread::TrackedMutex materialMtx_{"satellite.material"};
    thread::Seqlock materialSeq_;
    thread::AtomicWords<Material> material_;
    // 64-bit so exhaustion parks the sender silent rather than wrapping the
    // 32-bit wire field into nonce reuse.
    std::atomic<std::uint64_t> sendCounter_{1};
    // Lock-free MPSC outbound ring drained solely by txThread_ (nice -10 via PriorityRequester),
    // eliminating any spinlock or priority inversion across AEAD + sendto() on SdlInput,
    // UsbReader, AudioCapture, Heartbeat, and Gui threads.
    std::unique_ptr<TxQueue> txQueue_ = std::make_unique<TxQueue>();
    thread::WorkerWake txWake_;
    std::atomic<bool> txRunning_{false};
    std::atomic<bool> txStopping_{false};
    std::thread txThread_;
    std::atomic<std::uint64_t> softDrops_{0};
    // Hot path: a relaxed add per datagram sent and per message dispatched, never a lock.
    diagnostics::WireCounters wireCounters_;
    // The receive thread's replay guard: the material generation it belongs to (high word) and the
    // last accepted counter (low word, 0 lets the first packet in). A re-key stores its own
    // generation with counter 0; only the receive thread advances it.
    std::atomic<std::uint64_t> recvMark_{0};

    std::atomic<bool> heartbeatRunning_{false};
    std::atomic<bool> ackRunning_{false};
    std::thread heartbeatThread_;
    std::thread ackThread_;
    const source::PriorityRequester* priority_ = nullptr;

    // µs stamp of the in-flight heartbeat ping, 0 for none. Armed on the
    // heartbeat thread, consumed on the receive thread via exchange(0). Per
    // client, so concurrent satellites cannot cross-pair a ping with another's
    // ack.
    std::atomic<std::int64_t> pingSentUs_{0};
    // Round trips go from the receive thread to the readers through the ring; the window belongs
    // to the readers, under latencyMtx_.
    mutable thread::SpscRing<double, 16> latencySamples_;
    mutable thread::TrackedMutex latencyMtx_{"satellite.latency"};
    mutable reducer::LatencyWindow latencyWindow_;

    std::atomic<int> missedAcks_{0};
    std::atomic<bool> connectionAlive_{true};
    // Packed {present, backendAvailable, totalActiveControllers, epoch, activeBitmap} published in
    // one release store (proto::packHeartbeatAck) so readers never see a torn tuple.
    std::atomic<std::uint64_t> latestAck_{0};
    std::atomic<std::int32_t> sessionCloseReason_{-1};
    std::atomic<bool> pointerRefused_{false};
    std::atomic<bool> screenGrantActive_{false};
    std::atomic<std::uint32_t> clientScreenEpoch_{0};
    // bit 32 = present, bits 0..31 = latest server screenEpoch from 0x0018.
    std::atomic<std::uint64_t> latestScreenEpoch_{0};

    // Every handler the receive thread calls. The setters edit their own copy under handlersMtx_
    // and hand the receive thread a fresh immutable one, which it takes before its next message.
    struct Handlers {
        RumbleHandler rumble;
        LightbarHandler lightbar;
        TriggerEffectsHandler triggerEffects;
        PlayerLedsHandler playerLeds;
        SpeakerAudioHandler speakerAudio;
        HapticAudioHandler hapticAudio;
        MicLedHandler micLed;
        PointerRefusedHandler pointerRefused;
        ScreenStateHandler screenState;
        ClipboardHandler clipboard;
        SessionModeHandler sessionMode;
        HeartbeatAckHandler ack;
        CloseHandler close;
    };
    template <typename Edit> void editHandlers(Edit&& edit);
    thread::TrackedMutex handlersMtx_{"satellite.handlers"};
    Handlers handlersDraft_;
    thread::LatestValue<const Handlers> handlersBox_;
    // The receive thread's own.
    std::unique_ptr<const Handlers> handlers_ = std::make_unique<const Handlers>();
    // One log line per client for an oversize send, not one per frame: at 50
    // audio frames a second a misconfigured caller would otherwise turn one
    // mistake into a log flood.
    std::atomic<bool> oversizeSendLogged_{false};

    // Read on the input thread (frame selection) and written on the owner
    // thread (a re-PUT), so it is atomic rather than guarded by materialMtx_:
    // the hot path must not take a lock to pick a frame shape, and a stale read
    // across a re-key can only cost one mis-shaped packet, which the receiver
    // disambiguates by length anyway.
    std::atomic<int> settledProtocolVersion_{proto::kProtocolVersionMin};
};

} // namespace dish::net
