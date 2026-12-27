// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/moonlight/MoonlightWire.h"

#include "Util/Endian.h"
#include "core/Bits.h"
#include "core/moonlight/MoonlightProtocol.h"

#include <cstring>

namespace dish::moonwire {
namespace {

// Little-endian writers. The control stream is little-endian except where a
// field is explicitly called out as big-endian (the INPUT_DATA size prefix and
// the mouse deltas).
void putU16Le(std::uint8_t* dst, std::uint16_t v) noexcept { bits::storeLe16(dst, v); }

void putU32Le(std::uint8_t* dst, std::uint32_t v) noexcept { bits::storeLe32(dst, v); }

void putI16Le(std::uint8_t* dst, std::int16_t v) noexcept {
    putU16Le(dst, static_cast<std::uint16_t>(v));
}

void putF32Le(std::uint8_t* dst, float v) noexcept {
    static_assert(sizeof(float) == 4, "netfloat assumes 32-bit IEEE-754 floats");
    std::uint32_t raw = 0;
    std::memcpy(&raw, &v, sizeof(raw));
    putU32Le(dst, raw);
}

std::uint16_t readU16Le(const std::uint8_t* src) noexcept { return bits::loadLe16(src); }

// Writes the [type][len] control header plus the INPUT_DATA wrapper: the
// data size (BIG-endian, covering input type + body) and the input type
// (little-endian). Returns the offset the body starts at, which is 12.
std::size_t putInputHeader(std::uint8_t* out, std::uint32_t inputType, std::size_t bodyLen) {
    const std::size_t dataSize = 4 + bodyLen; // input type + body
    putU16Le(out, moonproto::kPktInputData);
    putU16Le(out + 2, static_cast<std::uint16_t>(4 + dataSize)); // size prefix + data
    util::putU32Be(out + 4, static_cast<std::uint32_t>(dataSize));
    putU32Le(out + 8, inputType);
    return 12;
}

// CONTROLLER_MULTI's fixed filler words, observed on the wire and named after
// Wolf's CONTROLLER_MULTI_PACKET fields. They are remnants of the legacy
// multi-controller framing and constant in the modern format.
constexpr std::uint16_t kMultiHeaderB = 0x001A;
constexpr std::uint16_t kMultiMidB = 0x0014;
constexpr std::uint16_t kMultiTailA = 0x009C;
constexpr std::uint16_t kMultiTailB = 0x0055;

} // namespace

std::size_t encodeControllerMulti(std::uint8_t* out, std::uint8_t controllerNumber,
                                  std::uint16_t activeMask, std::uint32_t buttonFlags,
                                  std::uint8_t leftTrigger, std::uint8_t rightTrigger,
                                  std::int16_t leftX, std::int16_t leftY, std::int16_t rightX,
                                  std::int16_t rightY) {
    std::size_t off = putInputHeader(out, moonproto::kInputControllerMulti, 26);
    putU16Le(out + off, kMultiHeaderB);
    putU16Le(out + off + 2, static_cast<std::uint16_t>(controllerNumber));
    putU16Le(out + off + 4, activeMask);
    putU16Le(out + off + 6, kMultiMidB);
    putU16Le(out + off + 8, bits::low16(buttonFlags));
    out[off + 10] = leftTrigger;
    out[off + 11] = rightTrigger;
    putI16Le(out + off + 12, leftX);
    putI16Le(out + off + 14, leftY);
    putI16Le(out + off + 16, rightX);
    putI16Le(out + off + 18, rightY);
    putU16Le(out + off + 20, kMultiTailA);
    putU16Le(out + off + 22, bits::low16(buttonFlags >> 16U));
    putU16Le(out + off + 24, kMultiTailB);
    return kControllerMultiSize;
}

std::size_t encodeControllerArrival(std::uint8_t* out, std::uint8_t controllerNumber,
                                    std::uint8_t controllerType, std::uint8_t capabilities,
                                    std::uint32_t supportedButtons) {
    std::size_t off = putInputHeader(out, moonproto::kInputControllerArrival, 8);
    out[off] = controllerNumber;
    out[off + 1] = controllerType;
    out[off + 2] = capabilities;
    out[off + 3] = 0;
    putU32Le(out + off + 4, supportedButtons);
    return kControllerArrivalSize;
}

std::size_t encodeControllerTouch(std::uint8_t* out, std::uint8_t controllerNumber,
                                  std::uint8_t eventType, std::uint32_t pointerId, float x, float y,
                                  float pressure) {
    // body: ctrl#(1) + eventType(1) + zero(2) + pointerId(4) + 3 netfloats(12) = 20.
    std::size_t off = putInputHeader(out, moonproto::kInputControllerTouch, 20);
    out[off] = controllerNumber;
    out[off + 1] = eventType;
    out[off + 2] = 0;
    out[off + 3] = 0;
    putU32Le(out + off + 4, pointerId);
    putF32Le(out + off + 8, x);
    putF32Le(out + off + 12, y);
    putF32Le(out + off + 16, pressure);
    return kControllerTouchSize;
}

std::size_t encodeControllerMotion(std::uint8_t* out, std::uint8_t controllerNumber,
                                   std::uint8_t motionType, float x, float y, float z) {
    std::size_t off = putInputHeader(out, moonproto::kInputControllerMotion, 16);
    out[off] = controllerNumber;
    out[off + 1] = motionType;
    out[off + 2] = 0;
    out[off + 3] = 0;
    putF32Le(out + off + 4, x);
    putF32Le(out + off + 8, y);
    putF32Le(out + off + 12, z);
    return kControllerMotionSize;
}

std::size_t encodeControllerBattery(std::uint8_t* out, std::uint8_t controllerNumber,
                                    std::uint8_t state, std::uint8_t percentage) {
    std::size_t off = putInputHeader(out, moonproto::kInputControllerBattery, 4);
    out[off] = controllerNumber;
    out[off + 1] = state;
    out[off + 2] = percentage;
    out[off + 3] = 0;
    return kControllerBatterySize;
}

std::size_t encodeMouseMoveRel(std::uint8_t* out, std::int16_t deltaX, std::int16_t deltaY) {
    std::size_t off = putInputHeader(out, moonproto::kInputMouseMoveRel, 4);
    util::putU16Be(out + off, static_cast<std::uint16_t>(deltaX));
    util::putU16Be(out + off + 2, static_cast<std::uint16_t>(deltaY));
    return kMouseMoveRelSize;
}

std::size_t encodeMouseMoveAbs(std::uint8_t* out, std::int16_t x, std::int16_t y,
                               std::int16_t refWidth, std::int16_t refHeight) {
    // body: x(i16 BE) + y(i16 BE) + unused(2) + width(i16 BE) + height(i16 BE) = 10 B.
    std::size_t off = putInputHeader(out, moonproto::kInputMouseMoveAbs, 10);
    util::putU16Be(out + off + 0, static_cast<std::uint16_t>(x));
    util::putU16Be(out + off + 2, static_cast<std::uint16_t>(y));
    out[off + 4] = 0;
    out[off + 5] = 0;
    util::putU16Be(out + off + 6, static_cast<std::uint16_t>(refWidth));
    util::putU16Be(out + off + 8, static_cast<std::uint16_t>(refHeight));
    return kMouseMoveAbsSize;
}

std::size_t encodeMouseButton(std::uint8_t* out, bool pressed, std::uint8_t button) {
    const std::uint32_t kind =
        pressed ? moonproto::kInputMouseButtonDown : moonproto::kInputMouseButtonUp;
    std::size_t off = putInputHeader(out, kind, 1);
    out[off] = button;
    return kMouseButtonSize;
}

std::size_t encodeMouseScroll(std::uint8_t* out, std::int16_t amount) {
    // body: scrollAmt1(i16 BE) + scrollAmt2(i16 BE) + zero(2) = 6 B.
    std::size_t off = putInputHeader(out, moonproto::kInputMouseScroll, 6);
    util::putU16Be(out + off + 0, static_cast<std::uint16_t>(amount));
    util::putU16Be(out + off + 2, static_cast<std::uint16_t>(amount));
    out[off + 4] = 0;
    out[off + 5] = 0;
    return kMouseScrollSize;
}

std::size_t encodeMouseHScroll(std::uint8_t* out, std::int16_t amount) {
    std::size_t off = putInputHeader(out, moonproto::kInputMouseHScroll, 2);
    util::putU16Be(out + off, static_cast<std::uint16_t>(amount));
    return kMouseHScrollSize;
}

std::size_t encodeKeyboard(std::uint8_t* out, bool pressed, std::uint16_t winVk,
                           std::uint8_t modifiers, std::uint8_t flags) {
    // body: flags(1) + keyCode(u16 LE) + modifiers(1) + zero(2) = 6 B.
    const std::uint32_t kind =
        pressed ? moonproto::kInputKeyboardDown : moonproto::kInputKeyboardUp;
    std::size_t off = putInputHeader(out, kind, 6);
    out[off + 0] = flags;
    putU16Le(out + off + 1, static_cast<std::uint16_t>(0x8000U | (winVk & 0x00FFU)));
    out[off + 3] = modifiers;
    out[off + 4] = 0;
    out[off + 5] = 0;
    return kKeyboardSize;
}

std::size_t encodeUtf8Text(std::uint8_t* out, const char* utf8, std::size_t utf8Len) {
    if (utf8 == nullptr || utf8Len == 0U || utf8Len > kUtf8TextMaxBytes) { return 0U; }
    std::size_t off = putInputHeader(out, moonproto::kInputUtf8Text, utf8Len);
    std::memcpy(out + off, utf8, utf8Len);
    return off + utf8Len;
}

std::size_t encodeMultiTouch(std::uint8_t* out, std::uint8_t eventType, std::uint32_t pointerId,
                             float x, float y, float pressure, float contactMajor,
                             float contactMinor, std::uint16_t rotation) {
    // body: eventType(1)+zero(1)+rotation(2)+pointerId(4)+x(4)+y(4)+pressure(4)+major(4)+minor(4) =
    // 28 B.
    std::size_t off = putInputHeader(out, moonproto::kInputMultiTouch, 24);
    out[off + 0] = eventType;
    out[off + 1] = 0;
    putU16Le(out + off + 2, rotation);
    putU32Le(out + off + 4, pointerId);
    putF32Le(out + off + 8, x);
    putF32Le(out + off + 12, y);
    putF32Le(out + off + 16, pressure);
    // Compact contact size packed in remaining 4 bytes as major/minor u16 normalized.
    const auto encArea = [](float v) -> std::uint16_t {
        if (v <= 0.0F) { return 0U; }
        if (v >= 1.0F) { return 65535U; }
        return static_cast<std::uint16_t>(v * 65535.0F);
    };
    putU16Le(out + off + 20, encArea(contactMajor));
    putU16Le(out + off + 22, encArea(contactMinor));
    return kMultiTouchSize;
}

std::size_t encodePen(std::uint8_t* out, std::uint8_t eventType, std::uint8_t toolType,
                      std::uint8_t penButtons, float x, float y, float pressure, float contactMajor,
                      float contactMinor, std::uint16_t rotation, std::uint8_t tilt) {
    std::size_t off = putInputHeader(out, moonproto::kInputPen, 24);
    out[off + 0] = eventType;
    out[off + 1] = toolType;
    out[off + 2] = penButtons;
    out[off + 3] = tilt;
    putF32Le(out + off + 4, x);
    putF32Le(out + off + 8, y);
    putF32Le(out + off + 12, pressure);
    putU16Le(out + off + 16, rotation);
    const auto encArea = [](float v) -> std::uint16_t {
        if (v <= 0.0F) { return 0U; }
        if (v >= 1.0F) { return 65535U; }
        return static_cast<std::uint16_t>(v * 65535.0F);
    };
    putU16Le(out + off + 18, encArea(contactMajor));
    putU16Le(out + off + 20, encArea(contactMinor));
    putU16Le(out + off + 22, 0U);
    return kPenSize;
}

std::size_t encodeRequestIdr(std::uint8_t* out) {
    putU16Le(out + 0, moonproto::kPktRequestIdr);
    putU16Le(out + 2, 8);
    std::memset(out + 4, 0, 8);
    return kRequestIdrSize;
}

std::size_t encodeInvalidateRefFrames(std::uint8_t* out, std::int64_t firstFrame,
                                      std::int64_t lastFrame) {
    putU16Le(out + 0, moonproto::kPktInvalidateRefFrames);
    putU16Le(out + 2, 20);
    const auto f1 = static_cast<std::uint64_t>(firstFrame);
    const auto f2 = static_cast<std::uint64_t>(lastFrame);
    putU32Le(out + 4, static_cast<std::uint32_t>(f1 & 0xFFFFFFFFULL));
    putU32Le(out + 8, static_cast<std::uint32_t>(f1 >> 32U));
    putU32Le(out + 12, static_cast<std::uint32_t>(f2 & 0xFFFFFFFFULL));
    putU32Le(out + 16, static_cast<std::uint32_t>(f2 >> 32U));
    putU32Le(out + 20, 0U);
    return kInvalidateRefFramesSize;
}

std::size_t encodeFrameFecStatus(std::uint8_t* out, std::uint32_t frameIndex,
                                 std::uint16_t highestRcvdSeq, std::uint16_t nextContiguousSeq,
                                 std::uint16_t missingBeforeHighest, std::uint16_t totalData,
                                 std::uint16_t totalParity, std::uint16_t receivedData,
                                 std::uint16_t receivedParity, std::uint8_t fecPct,
                                 std::uint8_t blockIdx, std::uint8_t blockCount) {
    putU16Le(out + 0, moonproto::kPktFrameFecStatus);
    putU16Le(out + 2, 28);
    putU32Le(out + 4, frameIndex);
    putU16Le(out + 8, highestRcvdSeq);
    putU16Le(out + 10, nextContiguousSeq);
    putU16Le(out + 12, missingBeforeHighest);
    putU16Le(out + 14, totalData);
    putU16Le(out + 16, totalParity);
    putU16Le(out + 18, receivedData);
    putU16Le(out + 20, receivedParity);
    out[22] = fecPct;
    out[23] = blockIdx;
    out[24] = blockCount;
    std::memset(out + 25, 0, 7);
    return kFrameFecStatusSize;
}

std::size_t encodePeriodicPing(std::uint8_t* out) {
    // Byte-for-byte the keep-alive a real client sends (Wolf testControl.cpp's
    // captured session): type 0x0200, len 8, then the fixed payload.
    static constexpr std::uint8_t kPing[kPeriodicPingSize] = {0x00, 0x02, 0x08, 0x00, 0x04, 0x00,
                                                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(out, kPing, sizeof(kPing));
    return kPeriodicPingSize;
}

std::size_t encodeTermination(std::uint8_t* out) {
    putU16Le(out, moonproto::kPktTermination);
    putU16Le(out + 2, 4);
    // The reason rides big-endian, per Wolf's TERMINATE_REASON_GRACEFULL.
    util::putU32Be(out + 4, moonproto::kTerminateReasonGraceful);
    return kTerminationSize;
}

std::size_t encodeRtpPing(std::uint8_t* out, const char* payload, std::size_t payloadLen,
                          std::uint32_t sequence) {
    if (payload == nullptr || payloadLen == 0) {
        // Legacy 4-byte ping, for hosts that never advertised a payload.
        out[0] = 'P';
        out[1] = 'I';
        out[2] = 'N';
        out[3] = 'G';
        return kRtpPingLegacySize;
    }
    // SS_PING: the payload field is a fixed 16 bytes on the wire, so a short
    // header value is zero-padded and an overlong one truncated.
    constexpr std::size_t kPayloadField = 16;
    std::memset(out, 0, kPayloadField);
    std::memcpy(out, payload, payloadLen < kPayloadField ? payloadLen : kPayloadField);
    putU32Le(out + kPayloadField, sequence);
    return kRtpPingSize;
}

// One arm per host packet kind, each its own wire layout written beside the bytes it reads.
// Kept whole on purpose: a decoder per kind would hold three lines and its layout comment.
std::optional<HostEvent> decodeHostEvent(const std::uint8_t* data, std::size_t len) {
    if (data == nullptr || len < 4) { return std::nullopt; }
    const std::uint16_t type = readU16Le(data);
    const std::uint8_t* body = data + 4;
    const std::size_t bodyLen = len - 4;

    HostEvent ev;
    switch (type) {
    case moonproto::kPktRumbleData: {
        // [unused u32][ctrl u16][low u16][high u16]
        if (bodyLen < 10) { return std::nullopt; }
        ev.type = HostEventType::Rumble;
        ev.controllerNumber = readU16Le(body + 4);
        ev.rumbleLow = readU16Le(body + 6);
        ev.rumbleHigh = readU16Le(body + 8);
        return ev;
    }
    case moonproto::kPktRumbleTriggers: {
        // [ctrl u16][left u16][right u16]
        if (bodyLen < 6) { return std::nullopt; }
        ev.type = HostEventType::RumbleTriggers;
        ev.controllerNumber = readU16Le(body);
        ev.rumbleLow = readU16Le(body + 2);
        ev.rumbleHigh = readU16Le(body + 4);
        return ev;
    }
    case moonproto::kPktMotionEvent: {
        // [ctrl u16][rate u16][type u8]
        if (bodyLen < 5) { return std::nullopt; }
        ev.type = HostEventType::MotionRequest;
        ev.controllerNumber = readU16Le(body);
        ev.motionRateHz = readU16Le(body + 2);
        ev.motionType = body[4];
        return ev;
    }
    case moonproto::kPktRgbLed: {
        // [ctrl u16][r][g][b]
        if (bodyLen < 5) { return std::nullopt; }
        ev.type = HostEventType::RgbLed;
        ev.controllerNumber = readU16Le(body);
        ev.red = body[2];
        ev.green = body[3];
        ev.blue = body[4];
        return ev;
    }
    case moonproto::kPktAdaptiveTriggers: {
        // [ctrl u16][eventFlags u8][typeLeft u8][left 10B][typeRight u8][right 10B] = 25 B
        if (bodyLen < 25) { return std::nullopt; }
        ev.type = HostEventType::AdaptiveTriggers;
        ev.controllerNumber = readU16Le(body);
        ev.triggerEventFlags = body[2];
        // Pack mode + 10 params into Dish's 11-byte DualSense trigger block.
        std::memcpy(ev.triggerLeft.data(), body + 3, 11);
        std::memcpy(ev.triggerRight.data(), body + 14, 11);
        return ev;
    }
    case moonproto::kPktPlayerLeds: {
        // [ctrl u16][ledMask u8]
        if (bodyLen < 3) { return std::nullopt; }
        ev.type = HostEventType::PlayerLeds;
        ev.controllerNumber = readU16Le(body);
        ev.playerLedMask = body[2];
        return ev;
    }
    case moonproto::kPktHdrMode: {
        // [enabled u8] + optional 24-byte SS_HDR_METADATA (12x u16 LE)
        if (bodyLen < 1) { return std::nullopt; }
        ev.type = HostEventType::HdrMode;
        ev.hdrEnabled = body[0] != 0;
        if (bodyLen >= 25) {
            for (std::size_t i = 0; i < 6; ++i) {
                ev.hdrMeta.displayPrimaries[i] = readU16Le(body + 1 + (i * 2));
            }
            ev.hdrMeta.whitePointX = readU16Le(body + 13);
            ev.hdrMeta.whitePointY = readU16Le(body + 15);
            ev.hdrMeta.maxDisplayLuminance = readU16Le(body + 17);
            ev.hdrMeta.minDisplayLuminance = readU16Le(body + 19);
            ev.hdrMeta.maxContentLightLevel = readU16Le(body + 21);
            ev.hdrMeta.maxFrameAverageLightLevel = readU16Le(body + 23);
        }
        return ev;
    }
    case moonproto::kPktTermination:
    case moonproto::kPktTerminationLegacy: {
        ev.type = HostEventType::Termination;
        return ev;
    }
    default:
        ev.type = HostEventType::Unknown;
        return ev;
    }
}

} // namespace dish::moonwire
