// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol-1 constants and mappers shared by the wire layer, the REST DTO parsers
// and the reducers. The client-side subset of the authoritative
// satellite/src/core/types.h; see satellite/docs/contract.md.

#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::proto {

// Rides in every pairing/session request. The satellite accepts the whole
// [supportedMin, supported] range, settles each session on the client's offer
// and echoes the settled version back; an offer outside its range is refused
// with 409 + `supported`/`supportedMin` (see reducer/ProtocolNegotiation.h).
// 3 added the HAPTIC_AUDIO return path (kMsgHapticAudio + kCapHapticAudio); no
// frame shape changed, so a session settled on 2 is byte-identical on the wire.
// 4 appends the extended-buttons word to INPUT (kInputExtendedPayloadBytes +
// kCapExtendedButtons); a session settled on 3 keeps the 13-byte frame.
// 5 adds session-scoped pointer (kMsgPointer 0x0016, 18-byte TouchpadReportV2
// with no ctrlIdx), Windows UIPI refusal status (kMsgPointerRefused 0x0017),
// and distinct host mouse-control deny reasons (disabledByHost vs notSupported).
// 6 adds screen, sound and apps: hostFeatures.screen grant, 4-byte screenEpoch
// payload in HEARTBEAT when holding the grant, SCREEN_STATE (0x0018), the
// /api/screen REST control plane, and the sealed UDP media lane on port 9880.
// 7 adds Game Mode vs. Desktop Mode full desktop input (0x0019..0x0020, plus
// 0x0016 length-extended to 24 bytes with scrollH + eventTimeUs), additive
// media flags (4:4:4, GF16, intra-only, PCM16, 5.1/7.1 surround, standard
// cursor shapes), /api/host, /api/screen/library, /api/screen/apps/{id}/art,
// and /api/host/sleep.
// 8 adds multi-stream screen sessions (/api/screen/streams, /api/screen/displays,
// /api/screen/streams/{id}/input-policy, /api/screen/roster/panic-mute,
// /api/screen/overlay), structured artwork manifests, and Cast nativeDish dedup.
inline constexpr int kProtocolVersion = 8;

// The oldest version this client still speaks end to end. A session that
// settles on 1 streams the 16-byte TOUCHPAD frame and gets no feedback return
// paths; the client never offers below this.
inline constexpr int kProtocolVersionMin = 1;

// Whether a settled session speaks the v2 frames. Every version gate in the
// client goes through this, so raising the floor is one edit.
inline constexpr bool settledSpeaksV2(int settledVersion) { return settledVersion >= 2; }

// Whether a settled session carries the extended-buttons word behind the INPUT
// report (contract "Extended buttons"). The frame shape keys on the SETTLED
// version, as 0x000C's does: an older satellite reads only the first 13 bytes.
inline constexpr int kProtocolVersionExtendedButtons = 4;
inline constexpr bool settledCarriesExtendedButtons(int settledVersion) {
    return settledVersion >= kProtocolVersionExtendedButtons;
}

// Whether a settled session speaks protocol 5's controller-free session pointer
// (MSG_POINTER 0x0016 and MSG_POINTER_REFUSED 0x0017).
inline constexpr int kProtocolVersionSessionPointer = 5;
inline constexpr bool settledSpeaksSessionPointer(int settledVersion) {
    return settledVersion >= kProtocolVersionSessionPointer;
}

// Whether a settled session speaks protocol 6's screen, sound and apps
// (hostFeatures.screen, 4-byte screenEpoch heartbeat payload, MSG_SCREEN_STATE
// 0x0018, /api/screen routes, and the sealed UDP media lane).
inline constexpr int kProtocolVersionScreen = 6;
inline constexpr bool settledSpeaksScreen(int settledVersion) {
    return settledVersion >= kProtocolVersionScreen;
}

// Whether a settled session speaks protocol 7's Game Mode vs. Desktop Mode
// input and session-mode messages (0x0019..0x0020 and 24-byte 0x0016).
inline constexpr int kProtocolVersionV7 = 7;
inline constexpr bool settledSpeaksV7(int settledVersion) {
    return settledVersion >= kProtocolVersionV7;
}

// Whether a settled session speaks protocol 8's multi-stream control plane
// (/api/screen/streams, /displays, /input-policy, /roster/panic-mute, /overlay).
inline constexpr int kProtocolVersionV8 = 8;
inline constexpr bool settledSpeaksV8(int settledVersion) {
    return settledVersion >= kProtocolVersionV8;
}

// ── UDP opcodes ─────────────────────────────────────────────────────────────
// The topology-mutation opcodes 0x0004..0x0008 and 0x000E are gone in
// protocol-1; leaving them undefined makes a stray reference fail to compile.
inline constexpr std::uint16_t kMsgInput =
    0x0001; // c→s ctrlIdx + GamepadReport(12) [+ extButtons u32]
inline constexpr std::uint16_t kMsgHeartbeat = 0x0002;    // c→s empty
inline constexpr std::uint16_t kMsgHeartbeatAck = 0x0003; // s→c enriched (see below)
inline constexpr std::uint16_t kMsgRumble = 0x0009;       // s→c ctrlIdx + strong/weak/dur (BE)
inline constexpr std::uint16_t kMsgMotion = 0x000A;       // c→s ctrlIdx + 6×i16 + u32 (LE)
inline constexpr std::uint16_t kMsgBattery = 0x000B;      // c→s ctrlIdx + level + status
inline constexpr std::uint16_t kMsgTouchpad = 0x000C;     // c→s ctrlIdx + 15 (v1) or 18 (v2)
inline constexpr std::uint16_t kMsgLightbar = 0x000D;     // s→c ctrlIdx + r + g + b
inline constexpr std::uint16_t kMsgSessionClose = 0x000F; // s→c reason(1)
// Protocol-2 feedback return paths. Both are caps-gated: the satellite sends
// them only to a session whose descriptor advertised the matching actuator, so
// a client that never advertises never has to handle them.
inline constexpr std::uint16_t kMsgTriggerEffects = 0x0010; // s→c ctrlIdx + left(11) + right(11)
inline constexpr std::uint16_t kMsgPlayerLeds = 0x0011;     // s→c ctrlIdx + ledMask(1)
// Controller audio: the EMULATED pad's own endpoints, never the host's game
// audio. Both audio messages carry ctrlIdx(1) + seq(u16 BE) + exactly one 20 ms
// Opus packet; `seq` wraps and buys only gap detection and late-drop inside the
// receiver's 2-frame reorder window (core/audio/AudioJitter.h) — no acks, no
// retransmits, Opus in-band FEC + PLC conceal loss.
inline constexpr std::uint16_t kMsgMicAudio = 0x0012;     // c→s the pad's headset mic, mono
inline constexpr std::uint16_t kMsgSpeakerAudio = 0x0013; // s→c the pad's speaker out, stereo
// Mic-mute lamp (s→c): ctrlIdx(1) + state(1), kMicLedState*. Coalesced
// last-value-wins server-side like the lightbar. Gated on kCapMic rather than a
// cap of its own: a mute lamp without a microphone behind it is dead metal.
inline constexpr std::uint16_t kMsgMicLed = 0x0014;
// HD haptics (s→c, protocol 3): channels 3/4 of the DualSense's 4-channel OUT
// stream, the two voice-coil actuators, as their own stereo Opus stream with
// the speaker's exact shape and cadence and its own seq (left actuator on
// channel 1). Gated on kCapHapticAudio: a client that never advertises it
// gets the host's reduction of the same lanes to kMsgRumble instead.
inline constexpr std::uint16_t kMsgHapticAudio = 0x0015;
// Protocol 5: session-scoped pointer (c→s, 18-byte TouchpadReportV2 with NO ctrlIdx)
// and host UIPI pointer refusal edge (s→c, 1-byte state: 1=refused, 0=cleared).
inline constexpr std::uint16_t kMsgPointer = 0x0016;
inline constexpr std::uint16_t kMsgPointerRefused = 0x0017;
// Protocol 6: screen-state change notice (s→c, 4-byte u32 BE screenEpoch).
// Occupied permanently; Protocol 7 opcodes begin cleanly at 0x0019.
inline constexpr std::uint16_t kMsgScreenState = 0x0018;
// Protocol 7: desktop input, touch/pen, opt-in clipboard, and Game/Desktop mode sync.
inline constexpr std::uint16_t kMsgKeyboard =
    0x0019; // c→s 10 B (HID usage + flags + mods + seq + eventTimeUs)
inline constexpr std::uint16_t kMsgText = 0x001A; // c→s 4 + 1..256 B (seq + utf8Len + utf8)
inline constexpr std::uint16_t kMsgPointerAbs =
    0x001B; // c→s 16 B (normX/Y + btns + flags + wheelV/H + seq + us)
inline constexpr std::uint16_t kMsgPointerRel =
    0x001C; // c→s 14 B (dx/dy + btns + flags + wheelV/H + us)
inline constexpr std::uint16_t kMsgTouch = 0x001D; // c→s 4 + 14*N B (1..10 contacts)
inline constexpr std::uint16_t kMsgPen = 0x001E;   // c→s 18 B (stylus event)
inline constexpr std::uint16_t kMsgClipboard =
    0x001F; // bidirectional 10 + 0..1400 B (opt-in UTF-8)
inline constexpr std::uint16_t kMsgSessionMode =
    0x0020; // bidirectional 8 B (mode + reason + flags + epoch)

inline constexpr int kScreenStatePayloadBytes = 4;
inline constexpr int kHeartbeatScreenEpochBytes = 4;
inline constexpr int kDefaultScreenPort = 9880;

// Protocol 7 payload sizes & flag bitmasks.
inline constexpr int kPointerV7PayloadBytes = 24;
inline constexpr int kKeyboardPayloadBytes = 10;
inline constexpr int kTextHeaderBytes = 4;
inline constexpr std::size_t kTextMaxUtf8Bytes = 256;
inline constexpr int kPointerAbsPayloadBytes = 16;
inline constexpr int kPointerRelPayloadBytes = 14;
inline constexpr int kTouchHeaderBytes = 4;
inline constexpr int kTouchContactBytes = 14;
inline constexpr std::size_t kTouchMaxContacts = 10;
inline constexpr int kPenPayloadBytes = 18;
inline constexpr int kClipboardHeaderBytes = 10;
inline constexpr std::size_t kClipboardMaxChunkBytes = 1400;
inline constexpr std::size_t kClipboardMaxTotalBytes = std::size_t{64U} * 1024U;
inline constexpr int kSessionModePayloadBytes = 8;

inline constexpr std::uint8_t kKeyFlagDown = 0x01;
inline constexpr std::uint8_t kKeyFlagAutoRepeat = 0x02;
inline constexpr std::uint8_t kKeyFlagReleaseAll = 0x04;

inline constexpr std::uint8_t kHidModLCtrl = 0x01;
inline constexpr std::uint8_t kHidModLShift = 0x02;
inline constexpr std::uint8_t kHidModLAlt = 0x04;
inline constexpr std::uint8_t kHidModLMeta = 0x08;
inline constexpr std::uint8_t kHidModRCtrl = 0x10;
inline constexpr std::uint8_t kHidModRShift = 0x20;
inline constexpr std::uint8_t kHidModRAlt = 0x40;
inline constexpr std::uint8_t kHidModRMeta = 0x80;

inline constexpr std::uint8_t kPointerButtonX1 = 0x08;
inline constexpr std::uint8_t kPointerButtonX2 = 0x10;

inline constexpr std::uint8_t kPointerAbsFlagMove = 0x01;
inline constexpr std::uint8_t kPointerAbsFlagButtons = 0x02;
inline constexpr std::uint8_t kPointerAbsFlagScroll = 0x04;

inline constexpr std::uint8_t kPointerRelFlagRawGameDelta = 0x01;
inline constexpr std::uint8_t kPointerRelFlagButtons = 0x02;

inline constexpr std::uint8_t kTouchEventDown = 1;
inline constexpr std::uint8_t kTouchEventMove = 2;
inline constexpr std::uint8_t kTouchEventUp = 3;
inline constexpr std::uint8_t kTouchEventCancel = 4;
inline constexpr std::uint8_t kTouchEventHover = 5;

inline constexpr std::uint8_t kPenEventDown = 1;
inline constexpr std::uint8_t kPenEventMove = 2;
inline constexpr std::uint8_t kPenEventUp = 3;
inline constexpr std::uint8_t kPenEventHover = 4;
inline constexpr std::uint8_t kPenEventLeave = 5;
inline constexpr std::uint8_t kPenEventCancel = 6;
inline constexpr std::uint8_t kPenToolPen = 0x01;
inline constexpr std::uint8_t kPenToolEraser = 0x02;
inline constexpr std::uint8_t kPenBtnTip = 0x10;
inline constexpr std::uint8_t kPenBtnBarrelPrimary = 0x20;
inline constexpr std::uint8_t kPenBtnBarrelSecondary = 0x40;
inline constexpr std::uint8_t kPenBtnInverted = 0x80;

inline constexpr std::uint8_t kClipboardFlagRequestSync = 0x01;
inline constexpr std::uint8_t kClipboardFlagAck = 0x02;
inline constexpr std::uint8_t kClipboardMimeUtf8 = 0x00;

inline constexpr std::uint8_t kSessionModeDesktop = 0;
inline constexpr std::uint8_t kSessionModeGame = 1;
inline constexpr std::uint8_t kSessionModeReasonAutoApp = 0;
inline constexpr std::uint8_t kSessionModeReasonUserOverride = 1;
inline constexpr std::uint8_t kSessionModeReasonGameLaunched = 2;
inline constexpr std::uint8_t kSessionModeReasonGameExited = 3;
inline constexpr std::uint16_t kSessionModeFlagCursorSeparate = 0x0001;
inline constexpr std::uint16_t kSessionModeFlagHdrActive = 0x0002;

inline constexpr std::uint8_t kPointerRefusedCleared = 0;
inline constexpr std::uint8_t kPointerRefusedBlocked = 1;
inline constexpr int kPointerRefusedPayloadBytes = 1;

// Privacy-isolated occupancy held by other paired clients (D-66): computed strictly from
// HEARTBEAT_ACK without exposing peer device names or counts.
inline constexpr int computeOtherSlots(int totalActiveControllers,
                                       std::uint16_t activeBitmap) noexcept {
    const int mine = static_cast<int>(std::popcount(activeBitmap));
    return std::max(0, totalActiveControllers - mine);
}

// After the 4-byte inner type+len header: backendAvailable(1) +
// totalActiveControllers(1) + epoch(u16 BE) + activeBitmap(u16 BE).
inline constexpr int kHeartbeatAckPayloadBytes = 6;

// Single-word atomic snapshot packing for MSG_HEARTBEAT_ACK so the receive thread publishes all
// four fields in one release store and GUI/telemetry readers observe a tear-free tuple (preventing
// e.g. a false (backendAvailable=0, totalActiveControllers=1) live-bus-crash read during an
// idle<->active transition).
// Bit layout:
//   bit  63    : present (1 once an enriched ack has landed, 0 before / after reset)
//   bit  40    : backendAvailable (0 or 1)
//   bits 32..39: totalActiveControllers (uint8)
//   bits 16..31: epoch (uint16)
//   bits  0..15: activeBitmap (uint16)
inline constexpr std::uint64_t kPackedHeartbeatAckPresentBit = std::uint64_t{1} << 63U;
inline constexpr unsigned kPackedHeartbeatAckBackendShift = 40U;
inline constexpr unsigned kPackedHeartbeatAckActiveShift = 32U;
inline constexpr unsigned kPackedHeartbeatAckEpochShift = 16U;

struct PackedHeartbeatAckFields {
    bool backendAvailable = false;
    std::uint8_t totalActiveControllers = 0;
    std::uint16_t epoch = 0;
    std::uint16_t activeBitmap = 0;

    bool operator==(const PackedHeartbeatAckFields&) const = default;
};

inline constexpr std::uint64_t packHeartbeatAck(bool backendAvailable,
                                                std::uint8_t totalActiveControllers,
                                                std::uint16_t epoch,
                                                std::uint16_t activeBitmap) noexcept {
    return kPackedHeartbeatAckPresentBit |
           (static_cast<std::uint64_t>(backendAvailable ? 1U : 0U)
            << kPackedHeartbeatAckBackendShift) |
           (static_cast<std::uint64_t>(totalActiveControllers) << kPackedHeartbeatAckActiveShift) |
           (static_cast<std::uint64_t>(epoch) << kPackedHeartbeatAckEpochShift) |
           static_cast<std::uint64_t>(activeBitmap);
}

inline constexpr std::optional<PackedHeartbeatAckFields>
unpackHeartbeatAck(std::uint64_t packed) noexcept {
    if ((packed & kPackedHeartbeatAckPresentBit) == 0U) { return std::nullopt; }
    PackedHeartbeatAckFields f;
    f.backendAvailable = ((packed >> kPackedHeartbeatAckBackendShift) & std::uint64_t{1}) != 0U;
    f.totalActiveControllers =
        static_cast<std::uint8_t>((packed >> kPackedHeartbeatAckActiveShift) & std::uint64_t{0xFF});
    f.epoch = static_cast<std::uint16_t>((packed >> kPackedHeartbeatAckEpochShift) &
                                         std::uint64_t{0xFFFF});
    f.activeBitmap = static_cast<std::uint16_t>(packed & std::uint64_t{0xFFFF});
    return f;
}

// INPUT after the 1-byte ctrlIdx: the 12-byte XUSB report (wButtons u16, LT, RT,
// LX LY RX RY i16, all LE), and on a session settled at protocol 4 the
// extended-buttons word (u32 LE) behind it. The receiver reads the frame by
// length: 17 B or more carries the word, 13..16 B reads it as 0.
inline constexpr int kInputPayloadBytes = 12;
inline constexpr int kInputExtendedPayloadBytes = 16;

// The extended-buttons word, in SDL's names (contract "Extended buttons"). Bits
// are levels like wButtons; everything above the known mask is reserved, so a
// sender writes it as 0.
inline constexpr std::uint32_t kExtButtonRightPaddle1 = 0x0001;
inline constexpr std::uint32_t kExtButtonLeftPaddle1 = 0x0002;
inline constexpr std::uint32_t kExtButtonRightPaddle2 = 0x0004;
inline constexpr std::uint32_t kExtButtonLeftPaddle2 = 0x0008;
inline constexpr std::uint32_t kExtButtonMisc1 = 0x0010;
inline constexpr std::uint32_t kExtButtonLeftPadClick = 0x0020;
inline constexpr std::uint32_t kExtButtonRightPadClick = 0x0040;
inline constexpr std::uint32_t kExtButtonLeftTriggerClick = 0x0080;
inline constexpr std::uint32_t kExtButtonRightTriggerClick = 0x0100;
inline constexpr std::uint32_t kExtButtonLeftStickTouch = 0x0200;
inline constexpr std::uint32_t kExtButtonRightStickTouch = 0x0400;
inline constexpr std::uint32_t kExtButtonLeftGripTouch = 0x0800;
inline constexpr std::uint32_t kExtButtonRightGripTouch = 0x1000;
inline constexpr std::uint32_t kExtButtonsKnownMask = 0x1FFF;

// After the 1-byte ctrlIdx: flags(1) + f0(id1+x2+y2) + f1(id1+x2+y2) +
// eventTimeMs(u32 LE). The server requires an inner msgLen >= 16, so the
// pre-protocol-1 12-byte body without eventTimeMs is dropped.
inline constexpr int kTouchpadPayloadBytes = 15;

// Protocol 2 reshapes 0x000C into the POINTER frame, 19 bytes total: the click
// moved out of the finger flags into its own buttons byte and a signed vertical
// wheel was appended. The receiver disambiguates by frame length, so the two
// generations coexist on one opcode.
// After ctrlIdx: fingerFlags(1) + buttons(1) + f0(id1+x2+y2) + f1(id1+x2+y2) +
// eventTimeMs(u32 LE) + scrollV(i16 LE).
inline constexpr int kPointerPayloadBytes = 18;

// POINTER buttons byte.
inline constexpr std::uint8_t kPointerButtonLeft = 0x01;
inline constexpr std::uint8_t kPointerButtonRight = 0x02;
inline constexpr std::uint8_t kPointerButtonMiddle = 0x04;

// POINTER fingerFlags byte. The click bit (0x04 in the v1 flags byte) is gone:
// it lives in the buttons byte now.
inline constexpr std::uint8_t kPointerFinger0Active = 0x01;
inline constexpr std::uint8_t kPointerFinger1Active = 0x02;

// scrollV is an event, not a level: one wheel notch is 120 and a resend carries
// 0. Nothing in this client synthesizes a wheel today (see PointerRouting.h).
inline constexpr std::int16_t kScrollUnitsPerNotch = 120;

// MSG_TRIGGER_EFFECTS payload after the 1-byte ctrlIdx: two 11-byte DualSense
// trigger-effect blocks, left then right. The bytes are the game's own output
// report fields, forwarded verbatim by the satellite and replayed verbatim into
// the pad, so nothing here interprets them.
inline constexpr int kTriggerEffectBlockBytes = 11;
inline constexpr int kTriggerEffectsPayloadBytes = 2 * kTriggerEffectBlockBytes;

// MSG_PLAYER_LEDS payload after the 1-byte ctrlIdx: the indicator bitmask,
// bit 0 = leftmost LED (DualSense uses bits 0-4, Switch Pro bits 0-3).
inline constexpr int kPlayerLedsPayloadBytes = 1;

// ── Datagram ceilings ───────────────────────────────────────────────────────
// One Ethernet MTU in either direction, so a full audio frame crosses a LAN
// without fragmenting (a fragmented Opus packet would be an all-or-nothing loss
// anyway). What the crypto framing leaves behind is the ceiling every sender
// must stay under; the satellite pins the same number and truncates a longer
// read, which then fails the AEAD.
inline constexpr std::size_t kUdpDatagramMaxBytes = 1500;
inline constexpr std::size_t kUdpOuterHeaderBytes = 8; // token(4) + counter(4 BE)
inline constexpr std::size_t kUdpInnerHeaderBytes = 4; // msgType(2 BE) + msgLen(2 BE)
inline constexpr std::size_t kUdpAeadTagBytes = 16;    // ChaCha20-Poly1305-IETF
inline constexpr std::size_t kUdpMaxInnerPayloadBytes =
    kUdpDatagramMaxBytes - kUdpOuterHeaderBytes - kUdpInnerHeaderBytes - kUdpAeadTagBytes;

// ── Controller audio wire format (kMsgMicAudio / kMsgSpeakerAudio) ──────────
// Fixed on the wire, never negotiated: Opus resamples to 48 kHz internally
// regardless, so pinning the rate costs nothing and spares both ends a
// resampler; 20 ms is also the emulated pad's USB-audio service interval, so no
// side re-windows. Mirrors satellite core/types.h AUDIO_*.
inline constexpr int kAudioSampleRateHz = 48000;
inline constexpr int kAudioFrameMs = 20;
inline constexpr int kAudioFrameSamples = kAudioSampleRateHz / 1000 * kAudioFrameMs; // per channel
// Mic is the pad's headset microphone (mono); speaker is channels 1/2 of the
// DualSense 4-channel OUT stream, its speaker and headset jack (stereo);
// haptics are channels 3/4 of that same stream, carried apart.
inline constexpr int kAudioMicChannels = 1;
inline constexpr int kAudioSpeakerChannels = 2;
inline constexpr int kAudioHapticChannels = 2;
// The DualSense's own render endpoint: speaker pair then haptic pair. A voice
// that plays into it writes its lane and leaves the other pair at zero, so two
// independent streams share one endpoint without either touching the other.
inline constexpr int kDualSenseEndpointChannels = 4;

// Both audio messages: ctrlIdx(1) + seq(u16 BE) ahead of the Opus bytes.
inline constexpr int kAudioWireHeaderBytes = 3;
// Smallest frame worth dispatching: the header plus at least one Opus byte. A
// 1-byte Opus packet is legal (a valid DTX silence frame, and the mic encoder
// really does emit those); a header with nothing behind it is malformed.
inline constexpr int kAudioWireMinPayloadBytes = kAudioWireHeaderBytes + 1;
// Largest Opus packet one datagram can carry. Two orders of magnitude above a
// real 20 ms packet (~80 bytes mic, ~240 speaker); a bound, not a target.
inline constexpr std::size_t kAudioWireMaxOpusBytes =
    kUdpMaxInnerPayloadBytes - static_cast<std::size_t>(kAudioWireHeaderBytes);

// kMsgMicLed state byte. Pulse is the DualSense's own breathing pattern, which
// the pad renders itself; the satellite only forwards which mode the game asked
// for. Anything else is malformed and dropped rather than guessed at.
inline constexpr std::uint8_t kMicLedStateOff = 0;
inline constexpr std::uint8_t kMicLedStateOn = 1;
inline constexpr std::uint8_t kMicLedStatePulse = 2;
inline constexpr std::uint8_t kMicLedStateCount = 3;
// After the 1-byte ctrlIdx: state(1).
inline constexpr int kMicLedPayloadBytes = 1;

// ── MSG_SESSION_CLOSE reason byte ───────────────────────────────────────────
inline constexpr std::uint8_t kCloseReasonShutdown = 0; // server going down
inline constexpr std::uint8_t kCloseReasonKicked = 1;   // admin kick (transient)
inline constexpr std::uint8_t kCloseReasonReplaced = 2; // superseded by a newer PUT
inline constexpr std::uint8_t kCloseReasonUnpaired = 3; // trust revoked (terminal)

// ── Controller capability bits (descriptor caps word) ───────────────────────
inline constexpr std::uint16_t kCapAnalogTriggers = 0x0001;
inline constexpr std::uint16_t kCapRumble = 0x0002;
inline constexpr std::uint16_t kCapMotion = 0x0004;
inline constexpr std::uint16_t kCapLightbar = 0x0008;
// Protocol-2 additions. They advertise the CLIENT's actuator: the satellite
// sends 0x0010 / 0x0011 only to a session that claimed it can land them.
inline constexpr std::uint16_t kCapTriggerEffects = 0x0010;
inline constexpr std::uint16_t kCapPlayerLeds = 0x0020;
// Controller audio. Same house rule: a cap advertises the CLIENT's own
// actuator/source — kCapMic says this client sources kMsgMicAudio (and takes
// the kMsgMicLed return path, which rides it), kCapSpeaker that it accepts
// kMsgSpeakerAudio. Independent directions; neither implies the other.
inline constexpr std::uint16_t kCapMic = 0x0040;
inline constexpr std::uint16_t kCapSpeaker = 0x0080;
// Protocol 3. Advertised only when this client can play the haptic WAVEFORM
// into the pad's own audio function (a DualSense on USB whose 4-channel render
// endpoint this machine can name). A client that would only ever reduce it to
// motor strength leaves this off and lets the host do that.
inline constexpr std::uint16_t kCapHapticAudio = 0x0100;
// Protocol 4. The client's claim that this pad SOURCES the extended-buttons
// word (a paddle, a pad or trigger click, a capacitive touch). Like kCapMotion
// it is not a receive gate: the satellite reads the word by frame length.
inline constexpr std::uint16_t kCapExtendedButtons = 0x0200;

// ── Controller types (catalog ids / descriptor `type`) ──────────────────────
inline constexpr std::uint8_t kControllerTypeXbox = 0;
inline constexpr std::uint8_t kControllerTypePlayStation = 1;
inline constexpr std::uint8_t kControllerTypeDualSense = 2;
inline constexpr std::uint8_t kControllerTypeSwitchPro = 3;
// Protocol 4: the DualSense with the four paddles rendered as its back and Fn
// buttons. Catalogs list types in id order, so it comes last and a client never
// defaults to it.
inline constexpr std::uint8_t kControllerTypeDualSenseEdge = 4;

// ── Touchpad routing modes (descriptor `touchpadMode`, wire strings) ─────────
inline constexpr std::uint8_t kTouchpadModeDs4 = 0;
inline constexpr std::uint8_t kTouchpadModeMouse = 1;
inline constexpr std::uint8_t kTouchpadModeOff = 2;

inline constexpr std::string_view touchpadModeName(std::uint8_t mode) {
    switch (mode) {
    case kTouchpadModeMouse:
        return "mouse";
    case kTouchpadModeOff:
        return "off";
    case kTouchpadModeDs4:
    default:
        return "ds4";
    }
}

// Unknown maps to off, matching the server's default.
inline std::uint8_t touchpadModeFromName(std::string_view name) {
    if (name == "ds4") { return kTouchpadModeDs4; }
    if (name == "mouse") { return kTouchpadModeMouse; }
    return kTouchpadModeOff;
}

// ── Per-controller apply outcome (PUT/controller-PUT response) ───────────────
// Wire form is the lowercase string, never localized; the numeric codes mirror
// satellite APPLY_*.
inline constexpr std::uint8_t kApplyOk = 0;
inline constexpr std::uint8_t kApplyNoSlots = 1;
inline constexpr std::uint8_t kApplyPluginFailed = 2;
inline constexpr std::uint8_t kApplyReplugFailed = 3;
inline constexpr std::uint8_t kApplyBackendUnavailable = 4;
inline constexpr std::uint8_t kApplyInvalidType = 5;
inline constexpr std::uint8_t kApplyInvalidIndex = 6;
inline constexpr std::uint8_t kApplyUnknown = 0xFF; // unrecognised string from a newer server

inline std::string_view applyResultName(std::uint8_t code) {
    switch (code) {
    case kApplyOk:
        return "ok";
    case kApplyNoSlots:
        return "noSlots";
    case kApplyPluginFailed:
        return "pluginFailed";
    case kApplyReplugFailed:
        return "replugFailed";
    case kApplyBackendUnavailable:
        return "backendUnavailable";
    case kApplyInvalidType:
        return "invalidType";
    case kApplyInvalidIndex:
        return "invalidIndex";
    default:
        return "unknown";
    }
}

// A result a newer server invented maps to kApplyUnknown rather than guessing
// success or failure; the caller treats it as not-live.
inline std::uint8_t applyResultFromName(std::string_view name) {
    if (name == "ok") { return kApplyOk; }
    if (name == "noSlots") { return kApplyNoSlots; }
    if (name == "pluginFailed") { return kApplyPluginFailed; }
    if (name == "replugFailed") { return kApplyReplugFailed; }
    if (name == "backendUnavailable") { return kApplyBackendUnavailable; }
    if (name == "invalidType") { return kApplyInvalidType; }
    if (name == "invalidIndex") { return kApplyInvalidIndex; }
    return kApplyUnknown;
}

// A failed replug still counts as live: the previous pad is left untouched and
// `appliedType` reports the type still in force.
inline bool applyResultSlotIsLive(std::uint8_t code) {
    return code == kApplyOk || code == kApplyReplugFailed;
}

// ── 401 machine-readable cause, from the body's `code` field ─────────────────
// Either code is terminal: drop the key, surface "re-pair needed", stop retrying.
inline constexpr std::string_view kAuthCodeNotPaired = "NOT_PAIRED";
inline constexpr std::string_view kAuthCodeBadProof = "BAD_PROOF";

// ── Host-feature deny reasons (wire strings, never localized) ───────────────
inline constexpr std::string_view kHostDenyNotSupported = "notSupported";
inline constexpr std::string_view kHostDenyDisabledByHost = "disabledByHost";
inline constexpr std::string_view kHostDenyBackendUnavailable = "backendUnavailable";
inline constexpr std::string_view kHostDenyDenied = "denied";

// ── Protocol 6, 7 & 8 screen route error codes ──────────────────────────────
inline constexpr std::string_view kErrCodeScreenNotGranted = "SCREEN_NOT_GRANTED";
inline constexpr std::string_view kErrCodeTakeoverRequiresAdmin = "TAKEOVER_REQUIRES_ADMIN";
inline constexpr std::string_view kErrCodeUnknownDisplay = "UNKNOWN_DISPLAY";
inline constexpr std::string_view kErrCodeUnknownApp = "UNKNOWN_APP";
inline constexpr std::string_view kErrCodeUnknownTarget = "UNKNOWN_TARGET";
inline constexpr std::string_view kErrCodeVirtualDisplayLimitReached =
    "VIRTUAL_DISPLAY_LIMIT_REACHED";
inline constexpr std::string_view kErrCodeNothingPlayable = "NOTHING_PLAYABLE";
inline constexpr std::string_view kErrCodeEncoderCapacityExhausted = "ENCODER_CAPACITY_EXHAUSTED";
inline constexpr std::string_view kErrCodeVirtualDisplayDriverUnavailable =
    "VIRTUAL_DISPLAY_DRIVER_UNAVAILABLE";
inline constexpr std::string_view kErrCodePakeConfirmFailed = "pakeConfirmFailed";
inline constexpr std::string_view kErrUnknownApp = "unknownApp";
inline constexpr std::string_view kErrUnknownTarget = "unknownTarget";
inline constexpr std::string_view kErrNothingPlayable = "nothingPlayable";
inline constexpr std::string_view kErrPinBurned = "pinBurned";
inline constexpr std::string_view kErrNotClosable = "notClosable";

// ── Protocol 8 multi-stream input policy wire tokens ────────────────────────
inline constexpr std::string_view kInputPolicyInteractive = "interactive";
inline constexpr std::string_view kInputPolicyGamepadOnly = "gamepad_only";
inline constexpr std::string_view kInputPolicyViewOnly = "view_only";

} // namespace dish::proto
