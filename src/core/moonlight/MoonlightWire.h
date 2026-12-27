// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Byte-exact encoders for the Moonlight control-stream plaintexts this client
// sends, and decoders for the host->client events it handles. Layouts mirror
// Wolf's moonlight/control.hpp packed structs and the input-data protocol page;
// the unit tests pin them against the documented network fixtures.
//
// Encoders write at fixed offsets into a caller-owned buffer and never
// allocate, so the CONTROLLER_MULTI path can run on the input thread with a
// preallocated scratch buffer. Every encoder returns the bytes written.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace dish::moonwire {

// Total plaintext sizes ([type u16][len u16] header included).
inline constexpr std::size_t kControllerMultiSize = 38;
inline constexpr std::size_t kControllerArrivalSize = 20;
inline constexpr std::size_t kControllerTouchSize = 32;
inline constexpr std::size_t kControllerMotionSize = 28;
inline constexpr std::size_t kControllerBatterySize = 16;
inline constexpr std::size_t kMouseMoveRelSize = 16;
inline constexpr std::size_t kMouseMoveAbsSize = 22;
inline constexpr std::size_t kMouseButtonSize = 13;
inline constexpr std::size_t kMouseScrollSize = 18;
inline constexpr std::size_t kMouseHScrollSize = 14;
inline constexpr std::size_t kKeyboardSize = 18;
inline constexpr std::size_t kUtf8TextMaxBytes = 32;
inline constexpr std::size_t kMultiTouchSize = 36;
inline constexpr std::size_t kPenSize = 36;
inline constexpr std::size_t kRequestIdrSize = 12;
inline constexpr std::size_t kInvalidateRefFramesSize = 24;
inline constexpr std::size_t kFrameFecStatusSize = 32;
inline constexpr std::size_t kPeriodicPingSize = 12;
inline constexpr std::size_t kTerminationSize = 8;

// Large enough for any plaintext this client encodes.
inline constexpr std::size_t kMaxPlaintextSize = 96;

// RTP hole-punch ping datagrams (plaintext UDP, not control-stream sealed).
inline constexpr std::size_t kRtpPingLegacySize = 4; // "PING"
inline constexpr std::size_t kRtpPingSize = 20;      // SS_PING{payload[16], seq}

// The hot-path report. `buttonFlags` is the effective 32-bit word; the encoder
// splits it into the legacy 16-bit field plus the buttonFlags2 extension.
// `activeMask` has a bit set per attached controller; dropping a bit tells the
// host that pad was unplugged. Sticks are Moonlight's frame: +Y is up.
std::size_t encodeControllerMulti(std::uint8_t* out, std::uint8_t controllerNumber,
                                  std::uint16_t activeMask, std::uint32_t buttonFlags,
                                  std::uint8_t leftTrigger, std::uint8_t rightTrigger,
                                  std::int16_t leftX, std::int16_t leftY, std::int16_t rightX,
                                  std::int16_t rightY);

// Announces a pad with its emulated type (moonproto::kControllerType*), its
// capability bitfield (moonproto::kCap*) and the buttons it can report.
std::size_t encodeControllerArrival(std::uint8_t* out, std::uint8_t controllerNumber,
                                    std::uint8_t controllerType, std::uint8_t capabilities,
                                    std::uint32_t supportedButtons);

// One pointer event on the emulated pad's touch surface. `x` / `y` are
// normalised 0..1 across the pad (the host multiplies by its emulated
// touchpad's resolution) and `pressure` is 1.0 for a solid contact, 0.0 on
// release. Unlike the satellite's full-state frame this is an EVENT stream, so
// the caller diffs first (MoonlightTouchDiffer.h).
std::size_t encodeControllerTouch(std::uint8_t* out, std::uint8_t controllerNumber,
                                  std::uint8_t eventType, std::uint32_t pointerId, float x, float y,
                                  float pressure);

// Motion sample. `motionType` is moonproto::kMotionAcceleration/Gyroscope; the
// components are IEEE-754 floats stored little-endian ("netfloat"). Units:
// m/s^2 for accel, deg/s for gyro.
std::size_t encodeControllerMotion(std::uint8_t* out, std::uint8_t controllerNumber,
                                   std::uint8_t motionType, float x, float y, float z);

// Battery report. `state` is a moonproto::kBattery* constant, `percentage`
// 0..100 or moonproto::kBatteryPercentageUnknown.
std::size_t encodeControllerBattery(std::uint8_t* out, std::uint8_t controllerNumber,
                                    std::uint8_t state, std::uint8_t percentage);

// Relative mouse motion; the deltas are BIG-endian on the wire, unlike
// everything else in the payload.
std::size_t encodeMouseMoveRel(std::uint8_t* out, std::int16_t deltaX, std::int16_t deltaY);

// Absolute mouse position within reference dimensions (all big-endian on wire).
std::size_t encodeMouseMoveAbs(std::uint8_t* out, std::int16_t x, std::int16_t y,
                               std::int16_t refWidth, std::int16_t refHeight);

// Mouse button press/release (1=Left, 2=Middle, 3=Right, 4=X1, 5=X2).
std::size_t encodeMouseButton(std::uint8_t* out, bool pressed, std::uint8_t button);

// Vertical (0x0000000A) and horizontal (0x55000003) mouse wheel scroll (120/notch).
std::size_t encodeMouseScroll(std::uint8_t* out, std::int16_t amount);
std::size_t encodeMouseHScroll(std::uint8_t* out, std::int16_t amount);

// Keyboard press/release using Win32 virtual-key code + Moonlight modifier byte.
std::size_t encodeKeyboard(std::uint8_t* out, bool pressed, std::uint16_t winVk,
                           std::uint8_t modifiers, std::uint8_t flags = 0);

// UTF-8 text commit (<= 32 bytes per packet). Returns 0 on empty/oversize input.
std::size_t encodeUtf8Text(std::uint8_t* out, const char* utf8, std::size_t utf8Len);

// Multi-touch (0x55000001) and stylus/pen (0x55000002) events.
std::size_t encodeMultiTouch(std::uint8_t* out, std::uint8_t eventType, std::uint32_t pointerId,
                             float x, float y, float pressure, float contactMajor,
                             float contactMinor, std::uint16_t rotation);
std::size_t encodePen(std::uint8_t* out, std::uint8_t eventType, std::uint8_t toolType,
                      std::uint8_t penButtons, float x, float y, float pressure, float contactMajor,
                      float contactMinor, std::uint16_t rotation, std::uint8_t tilt);

// Video feedback / recovery messages (C->H).
std::size_t encodeRequestIdr(std::uint8_t* out);
std::size_t encodeInvalidateRefFrames(std::uint8_t* out, std::int64_t firstFrame,
                                      std::int64_t lastFrame);
std::size_t encodeFrameFecStatus(std::uint8_t* out, std::uint32_t frameIndex,
                                 std::uint16_t highestRcvdSeq, std::uint16_t nextContiguousSeq,
                                 std::uint16_t missingBeforeHighest, std::uint16_t totalData,
                                 std::uint16_t totalParity, std::uint16_t receivedData,
                                 std::uint16_t receivedParity, std::uint8_t fecPct,
                                 std::uint8_t blockIdx, std::uint8_t blockCount);

// Keep-alive, byte-for-byte the plaintext a real client sends.
std::size_t encodePeriodicPing(std::uint8_t* out);

// Graceful-quit notice with the standard reason code.
std::size_t encodeTermination(std::uint8_t* out);

// The RTP hole-punch ping datagram for the video/audio ports. When the host
// supplied an X-SS-Ping-Payload in RTSP SETUP (`payloadLen` > 0), the ping is
// the 20-byte SS_PING the host matches sessions by: the payload zero-padded or
// truncated to its fixed 16 bytes, then the sequence number little-endian.
// Without one it is the 4-byte legacy "PING". `out` needs kRtpPingSize bytes.
std::size_t encodeRtpPing(std::uint8_t* out, const char* payload, std::size_t payloadLen,
                          std::uint32_t sequence);

// ── Host -> client events ────────────────────────────────────────────────────

enum class HostEventType : std::uint8_t {
    Unknown, // a type this client does not handle: ignore gracefully
    Rumble,
    RumbleTriggers,
    MotionRequest,
    RgbLed,
    AdaptiveTriggers,
    PlayerLeds,
    HdrMode,
    Termination,
};

struct HdrMetadata {
    std::array<std::uint16_t, 6> displayPrimaries{}; // Rx,Ry,Gx,Gy,Bx,By
    std::uint16_t whitePointX = 0;
    std::uint16_t whitePointY = 0;
    std::uint16_t maxDisplayLuminance = 1000;
    std::uint16_t minDisplayLuminance = 50;
    std::uint16_t maxContentLightLevel = 1000;
    std::uint16_t maxFrameAverageLightLevel = 400;
};

struct HostEvent {
    HostEventType type = HostEventType::Unknown;

    std::uint16_t controllerNumber = 0;

    // Rumble: body motor magnitudes; RumbleTriggers reuses low/high as
    // left/right trigger magnitudes.
    std::uint16_t rumbleLow = 0;
    std::uint16_t rumbleHigh = 0;

    // MotionRequest: the host asks the client to START sending motion of
    // `motionType` at `motionRateHz` (0 stops it).
    std::uint16_t motionRateHz = 0;
    std::uint8_t motionType = 0;

    // RgbLed.
    std::uint8_t red = 0;
    std::uint8_t green = 0;
    std::uint8_t blue = 0;

    // AdaptiveTriggers (0x5503): eventFlags bit0=right, bit1=left; 10-byte raw blocks.
    std::uint8_t triggerEventFlags = 0;
    std::array<std::uint8_t, 11> triggerLeft{};
    std::array<std::uint8_t, 11> triggerRight{};

    // PlayerLeds (0x5504).
    std::uint8_t playerLedMask = 0;

    // HdrMode (0x010E).
    bool hdrEnabled = false;
    HdrMetadata hdrMeta{};
};

// Decodes one decrypted control plaintext ([type u16 LE][len u16 LE][body]).
// nullopt means malformed (too short for its declared shape); a well-formed
// packet of an unhandled type comes back as HostEventType::Unknown so the
// caller can drop it without treating it as an error.
std::optional<HostEvent> decodeHostEvent(const std::uint8_t* data, std::size_t len);

} // namespace dish::moonwire
