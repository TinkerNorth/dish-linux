// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "SatelliteClient.h"

#include "core/Bits.h"
#include "core/util/Endian.h"
#include "core/wire/SessionCrypto.h"
#include "source/system/ThreadPriority.h"

#include <QtGlobal>

#include <sodium.h>

#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <thread>

namespace dish::net {

using util::putU16Be;
using util::putU32Be;
using util::readU16Be;

namespace {
constexpr std::size_t kAuthTag = 16;   // Poly1305 tag appended by the AEAD
constexpr std::size_t kHeaderSize = 8; // token(4) + counter(4)
// The ports a UDP destination can carry. Outside them the 16-bit cast below would wrap to a
// port nobody asked for.
constexpr int kLowestPort = 1;
constexpr int kHighestPort = 65535;
constexpr std::size_t kInnerHeaderSize = 4;
// Room for a burst of audio frames and reports while the link drains, before a send is dropped.
constexpr int kSendBufferBytes = 256 * 1024;
// How long the receive thread waits for a datagram before it looks at its stop flag again.
constexpr long kReceivePollUs = 100'000;

std::int64_t nowSteadyUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

// libsodium is initialised by the process's main before anything constructs this, and a failure
// ends the process there.
SatelliteClient::SatelliteClient() = default;

SatelliteClient::~SatelliteClient() { closeSocket(); }

bool SatelliteClient::openSocket(const std::string& ip, int port) {
    const bool portIsUsable = port >= kLowestPort && port <= kHighestPort;
    if (!portIsUsable) { return false; }
    const int s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) { return false; }

    // DSCP EF, best-effort only: many Wi-Fi stacks silently strip IP_TOS and
    // the call still reports success.
    int tos = 0xB8;
    ::setsockopt(s, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));

    // Also best-effort: older kernels want CAP_NET_ADMIN and refuse it. Losing
    // the poll spin costs latency, never the socket.
    int busyPoll = 50;
    ::setsockopt(s, SOL_SOCKET, SO_BUSY_POLL, &busyPoll, sizeof(busyPoll));

    // A sender never blocks: every sendto passes MSG_DONTWAIT, and a datagram the send buffer
    // cannot take is dropped (softDrops). The socket itself stays blocking, so the receive thread
    // waits in recvfrom, where SO_BUSY_POLL applies, for at most kReceivePollUs.
    const int sendBuffer = kSendBufferBytes;
    ::setsockopt(s, SOL_SOCKET, SO_SNDBUF, &sendBuffer, sizeof(sendBuffer));
    timeval rtv{};
    rtv.tv_sec = 0;
    rtv.tv_usec = kReceivePollUs;
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        ::close(s);
        return false;
    }

    closeSocket();
    dest_ = addr;
    // Drain any stale queued entries from a previous socket while txThread_ is stopped.
    TxPacket stale;
    while (txQueue_ != nullptr && txQueue_->pop(stale)) {}
    sock_.store(s, std::memory_order_release);
    startTxLoop();
    return true;
}

// The sender thread is joined BEFORE closing the socket descriptor so no sendto()
// can ever target a closed or kernel-recycled fd.
void SatelliteClient::closeSocket() {
    stopHeartbeat();
    stopReceiveLoop();
    stopTxLoop();
    latestAck_.store(0, std::memory_order_release);
    latestScreenEpoch_.store(0, std::memory_order_release);
    screenGrantActive_.store(false, std::memory_order_release);
    const int s = sock_.exchange(-1, std::memory_order_acq_rel);
    if (s >= 0) { ::close(s); }
}

void SatelliteClient::setConnectionParams(const std::array<std::uint8_t, 4>& token,
                                          const std::array<std::uint8_t, 32>& key,
                                          int settledProtocolVersion) {
    // Clamped, not trusted: a version outside what this build encodes would pick
    // a frame shape with no encoder behind it. Below the floor falls back to the
    // floor, above the ceiling to the ceiling.
    const int clamped = settledProtocolVersion < proto::kProtocolVersionMin
                            ? proto::kProtocolVersionMin
                        : settledProtocolVersion > proto::kProtocolVersion ? proto::kProtocolVersion
                                                                           : settledProtocolVersion;
    settledProtocolVersion_.store(clamped, std::memory_order_relaxed);
    {
        std::lock_guard<thread::TrackedMutex> lock(materialMtx_);
        const std::uint32_t written = materialSeq_.generation() + 2;
        materialSeq_.beginWrite();
        material_.store(Material{token, key});
        // Safe to restart only because the key rotated with the token; the recv
        // guard resets so the first server packet is accepted.
        sendCounter_.store(1, std::memory_order_release);
        recvMark_.store(std::uint64_t{written} << 32U, std::memory_order_release);
        materialSeq_.endWrite();
    }
    missedAcks_.store(0, std::memory_order_relaxed);
    connectionAlive_.store(true, std::memory_order_relaxed);
    latestAck_.store(0, std::memory_order_release);
    latestScreenEpoch_.store(0, std::memory_order_release);
    sessionCloseReason_.store(-1, std::memory_order_relaxed);
    pointerRefused_.store(false, std::memory_order_relaxed);
    // A stale in-flight stamp must not pair with the new session's first ack.
    pingSentUs_.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<thread::TrackedMutex> lock(latencyMtx_);
        drainLatencySamplesLocked();
        latencyWindow_.reset();
    }
}

SatelliteClient::InputFrame
SatelliteClient::encodeInputPayload(int settledVersion, std::uint8_t controllerIndex,
                                    std::uint16_t buttons, std::uint8_t lt, std::uint8_t rt,
                                    std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                    std::int16_t ry, std::uint32_t extButtons) {
    // Explicit LE byte-shifts, like every other encoder here: the receiver decodes
    // the same way and neither side may depend on struct layout.
    InputFrame frame;
    frame.bytes[0] = controllerIndex;
    bits::storeLe16(frame.bytes.data() + 1, buttons);
    frame.bytes[3] = lt;
    frame.bytes[4] = rt;
    bits::storeLe16(frame.bytes.data() + 5, bits::asUint16(lx));
    bits::storeLe16(frame.bytes.data() + 7, bits::asUint16(ly));
    bits::storeLe16(frame.bytes.data() + 9, bits::asUint16(rx));
    bits::storeLe16(frame.bytes.data() + 11, bits::asUint16(ry));
    const std::size_t reportBytes = 1 + static_cast<std::size_t>(proto::kInputPayloadBytes);
    if (!proto::settledCarriesExtendedButtons(settledVersion)) {
        frame.length = reportBytes;
        return frame;
    }
    const std::uint32_t known = extButtons & proto::kExtButtonsKnownMask;
    bits::storeLe32(frame.bytes.data() + reportBytes, known);
    frame.length = kInputFrameMaxBytes;
    return frame;
}

void SatelliteClient::sendReport(int controllerIndex, std::uint16_t buttons, std::uint8_t lt,
                                 std::uint8_t rt, std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                 std::int16_t ry, std::uint32_t extButtons) {
    const int settled = settledProtocolVersion_.load(std::memory_order_relaxed);
    const InputFrame frame = encodeInputPayload(settled, static_cast<std::uint8_t>(controllerIndex),
                                                buttons, lt, rt, lx, ly, rx, ry, extButtons);
    sendEncrypted(kMsgInput, frame.bytes.data(), frame.length);
}

std::array<std::uint8_t, 17> SatelliteClient::encodeMotionPayload(
    std::uint8_t controllerIndex, std::int16_t gyroX, std::int16_t gyroY, std::int16_t gyroZ,
    std::int16_t accelX, std::int16_t accelY, std::int16_t accelZ, std::uint32_t timestampDeltaUs) {
    // Written as explicit LE byte-shifts, not a struct copy, because the receiver
    // decodes the same way and neither side may depend on struct layout.
    std::array<std::uint8_t, 17> out{};
    out[0] = controllerIndex;
    auto storeLe16 = [&out](std::size_t off, std::int16_t v) {
        bits::storeLe16(out.data() + off, bits::asUint16(v));
    };
    auto storeLe32 = [&out](std::size_t off, std::uint32_t v) {
        bits::storeLe32(out.data() + off, v);
    };
    storeLe16(1, gyroX);
    storeLe16(3, gyroY);
    storeLe16(5, gyroZ);
    storeLe16(7, accelX);
    storeLe16(9, accelY);
    storeLe16(11, accelZ);
    storeLe32(13, timestampDeltaUs);
    return out;
}

void SatelliteClient::sendMotion(int controllerIndex, std::int16_t gyroX, std::int16_t gyroY,
                                 std::int16_t gyroZ, std::int16_t accelX, std::int16_t accelY,
                                 std::int16_t accelZ, std::uint32_t timestampDeltaUs) {
    const auto payload =
        encodeMotionPayload(static_cast<std::uint8_t>(controllerIndex), gyroX, gyroY, gyroZ, accelX,
                            accelY, accelZ, timestampDeltaUs);
    sendEncrypted(kMsgMotion, payload.data(), payload.size());
}

std::array<std::uint8_t, 3> SatelliteClient::encodeBatteryPayload(std::uint8_t controllerIndex,
                                                                  std::uint8_t level,
                                                                  std::uint8_t status) {
    return {controllerIndex, level, status};
}

void SatelliteClient::sendBattery(int controllerIndex, std::uint8_t level, std::uint8_t status) {
    const auto payload =
        encodeBatteryPayload(static_cast<std::uint8_t>(controllerIndex), level, status);
    sendEncrypted(kMsgBattery, payload.data(), payload.size());
}

std::array<std::uint8_t, 16> SatelliteClient::encodeTouchpadPayload(
    std::uint8_t controllerIndex, bool finger0Active, std::uint8_t finger0Id, std::int16_t finger0X,
    std::int16_t finger0Y, bool finger1Active, std::uint8_t finger1Id, std::int16_t finger1X,
    std::int16_t finger1Y, bool buttonPressed, std::uint32_t eventTimeMs) {
    // The server drops the packet unless the post-ctrlIdx body is the full 15
    // bytes, so the trailing eventTimeMs is mandatory even when unused.
    std::array<std::uint8_t, 16> out{};
    out[0] = controllerIndex;
    std::uint8_t flags = 0;
    if (finger0Active) { flags |= 0x01U; }
    if (finger1Active) { flags |= 0x02U; }
    if (buttonPressed) { flags |= 0x04U; }
    out[1] = flags;
    auto storeLe16 = [&out](std::size_t off, std::int16_t v) {
        bits::storeLe16(out.data() + off, bits::asUint16(v));
    };
    out[2] = finger0Id;
    storeLe16(3, finger0X);
    storeLe16(5, finger0Y);
    out[7] = finger1Id;
    storeLe16(8, finger1X);
    storeLe16(10, finger1Y);
    bits::storeLe32(out.data() + 12, eventTimeMs);
    return out;
}

std::array<std::uint8_t, 18>
SatelliteClient::encodeSessionPointerPayload(const reducer::TouchpadForward& f) {
    std::array<std::uint8_t, 18> out{};
    out[0] = reducer::pointerFingerFlags(f);
    out[1] = reducer::pointerButtons(f);
    auto storeLe16 = [&out](int off, std::int16_t v) {
        bits::storeLe16(out.data() + off, bits::asUint16(v));
    };
    out[2] = f.finger0Id;
    storeLe16(3, f.finger0X);
    storeLe16(5, f.finger0Y);
    out[7] = f.finger1Id;
    storeLe16(8, f.finger1X);
    storeLe16(10, f.finger1Y);
    bits::storeLe32(out.data() + 12, f.eventTimeMs);
    storeLe16(16, f.scrollV);
    return out;
}

std::array<std::uint8_t, 19>
SatelliteClient::encodePointerPayload(std::uint8_t controllerIndex,
                                      const reducer::TouchpadForward& f) {
    std::array<std::uint8_t, 19> out{};
    out[0] = controllerIndex;
    const auto body = encodeSessionPointerPayload(f);
    std::memcpy(out.data() + 1, body.data(), body.size());
    return out;
}

std::array<std::uint8_t, 24>
SatelliteClient::encodeSessionPointerV7Payload(const reducer::TouchpadForward& f,
                                               std::int16_t scrollH, std::uint32_t eventTimeUs) {
    std::array<std::uint8_t, 24> out{};
    const auto base = encodeSessionPointerPayload(f);
    std::memcpy(out.data(), base.data(), base.size());
    bits::storeLe16(out.data() + 18, bits::asUint16(scrollH));
    bits::storeLe32(out.data() + 20, eventTimeUs);
    return out;
}

std::array<std::uint8_t, 10> SatelliteClient::encodeKeyboardPayload(std::uint16_t hidUsage,
                                                                    std::uint8_t flags,
                                                                    std::uint8_t modifiers,
                                                                    std::uint16_t seq,
                                                                    std::uint32_t eventTimeUs) {
    std::array<std::uint8_t, 10> out{};
    bits::storeLe16(out.data() + 0, hidUsage);
    out[2] = flags;
    out[3] = modifiers;
    bits::storeLe16(out.data() + 4, seq);
    bits::storeLe32(out.data() + 6, eventTimeUs);
    return out;
}

std::array<std::uint8_t, 16> SatelliteClient::encodePointerAbsPayload(
    std::uint16_t normX, std::uint16_t normY, std::uint8_t buttons, std::uint8_t flags,
    std::int16_t wheelV, std::int16_t wheelH, std::uint16_t seq, std::uint32_t eventTimeUs) {
    std::array<std::uint8_t, 16> out{};
    bits::storeLe16(out.data() + 0, normX);
    bits::storeLe16(out.data() + 2, normY);
    out[4] = buttons;
    out[5] = flags;
    bits::storeLe16(out.data() + 6, bits::asUint16(wheelV));
    bits::storeLe16(out.data() + 8, bits::asUint16(wheelH));
    bits::storeLe16(out.data() + 10, seq);
    bits::storeLe32(out.data() + 12, eventTimeUs);
    return out;
}

std::array<std::uint8_t, 14>
SatelliteClient::encodePointerRelPayload(std::int16_t dx, std::int16_t dy, std::uint8_t buttons,
                                         std::uint8_t flags, std::int16_t wheelV,
                                         std::int16_t wheelH, std::uint32_t eventTimeUs) {
    std::array<std::uint8_t, 14> out{};
    bits::storeLe16(out.data() + 0, bits::asUint16(dx));
    bits::storeLe16(out.data() + 2, bits::asUint16(dy));
    out[4] = buttons;
    out[5] = flags;
    bits::storeLe16(out.data() + 6, bits::asUint16(wheelV));
    bits::storeLe16(out.data() + 8, bits::asUint16(wheelH));
    bits::storeLe32(out.data() + 10, eventTimeUs);
    return out;
}

std::array<std::uint8_t, 18>
SatelliteClient::encodePenPayload(std::uint8_t eventType, std::uint8_t toolAndBtns,
                                  std::uint16_t normX, std::uint16_t normY, std::uint16_t pressure,
                                  std::int16_t tiltXDeg, std::int16_t tiltYDeg,
                                  std::uint16_t rotationDeg, std::uint32_t eventTimeUs) {
    std::array<std::uint8_t, 18> out{};
    out[0] = eventType;
    out[1] = toolAndBtns;
    bits::storeLe16(out.data() + 2, normX);
    bits::storeLe16(out.data() + 4, normY);
    bits::storeLe16(out.data() + 6, pressure);
    bits::storeLe16(out.data() + 8, bits::asUint16(tiltXDeg));
    bits::storeLe16(out.data() + 10, bits::asUint16(tiltYDeg));
    bits::storeLe16(out.data() + 12, rotationDeg);
    bits::storeLe32(out.data() + 14, eventTimeUs);
    return out;
}

std::array<std::uint8_t, 8> SatelliteClient::encodeSessionModePayload(std::uint8_t mode,
                                                                      std::uint8_t reason,
                                                                      std::uint16_t flags,
                                                                      std::uint32_t screenEpoch) {
    std::array<std::uint8_t, 8> out{};
    out[0] = mode;
    out[1] = reason;
    putU16Be(out.data() + 2, flags);
    putU32Be(out.data() + 4, screenEpoch);
    return out;
}

bool SatelliteClient::sendSessionPointer(bool finger0Active, std::uint8_t finger0Id,
                                         std::int16_t finger0X, std::int16_t finger0Y,
                                         bool finger1Active, std::uint8_t finger1Id,
                                         std::int16_t finger1X, std::int16_t finger1Y,
                                         bool buttonPressed, std::uint32_t eventTimeMs,
                                         bool rightPressed, std::int16_t scrollV,
                                         std::int16_t scrollH, std::uint32_t eventTimeUs) {
    const int settled = settledProtocolVersion_.load(std::memory_order_relaxed);
    if (!proto::settledSpeaksSessionPointer(settled)) { return false; }
    reducer::TouchpadForward f = reducer::assembleTouchpadForward(
        finger0Active, finger0Id, finger0X, finger0Y, finger1Active, finger1Id, finger1X, finger1Y,
        buttonPressed, eventTimeMs);
    f.rightPressed = rightPressed;
    f.scrollV = scrollV;
    if (proto::settledSpeaksV7(settled)) {
        const auto payload = encodeSessionPointerV7Payload(f, scrollH, eventTimeUs);
        return sendEncrypted(kMsgPointer, payload.data(), payload.size());
    }
    const auto payload = encodeSessionPointerPayload(f);
    return sendEncrypted(kMsgPointer, payload.data(), payload.size());
}

bool SatelliteClient::sendKeyboard(std::uint16_t hidUsage, std::uint8_t flags,
                                   std::uint8_t modifiers, std::uint16_t seq,
                                   std::uint32_t eventTimeUs) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = encodeKeyboardPayload(hidUsage, flags, modifiers, seq, eventTimeUs);
    return sendEncrypted(kMsgKeyboard, payload.data(), payload.size());
}

bool SatelliteClient::sendText(std::uint16_t seq, const char* utf8, std::size_t utf8Len) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    if (utf8 == nullptr || utf8Len == 0U || utf8Len > proto::kTextMaxUtf8Bytes) { return false; }
    std::array<std::uint8_t, 4> hdr{};
    bits::storeLe16(hdr.data() + 0, seq);
    bits::storeLe16(hdr.data() + 2, static_cast<std::uint16_t>(utf8Len));
    return sendEncryptedParts(kMsgText, hdr.data(), hdr.size(),
                              reinterpret_cast<const std::uint8_t*>(utf8), utf8Len);
}

bool SatelliteClient::sendPointerAbs(std::uint16_t normX, std::uint16_t normY, std::uint8_t buttons,
                                     std::uint8_t flags, std::int16_t wheelV, std::int16_t wheelH,
                                     std::uint16_t seq, std::uint32_t eventTimeUs) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload =
        encodePointerAbsPayload(normX, normY, buttons, flags, wheelV, wheelH, seq, eventTimeUs);
    return sendEncrypted(kMsgPointerAbs, payload.data(), payload.size());
}

bool SatelliteClient::sendPointerRel(std::int16_t dx, std::int16_t dy, std::uint8_t buttons,
                                     std::uint8_t flags, std::int16_t wheelV, std::int16_t wheelH,
                                     std::uint32_t eventTimeUs) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload =
        encodePointerRelPayload(dx, dy, buttons, flags, wheelV, wheelH, eventTimeUs);
    return sendEncrypted(kMsgPointerRel, payload.data(), payload.size());
}

bool SatelliteClient::sendTouchV7(const TouchContactV7* contacts, std::size_t count,
                                  std::uint8_t displayTarget) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    if (contacts == nullptr || count == 0U || count > proto::kTouchMaxContacts) { return false; }
    std::array<std::uint8_t, 4U + (proto::kTouchMaxContacts * 14U)> buf{};
    buf[0] = static_cast<std::uint8_t>(count);
    buf[1] = static_cast<std::uint8_t>(displayTarget & 0x0FU);
    buf[2] = 0U;
    buf[3] = 0U;
    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* p = buf.data() + 4U + (i * 14U);
        bits::storeLe32(p + 0, contacts[i].pointerId);
        p[4] = contacts[i].eventType;
        p[5] = contacts[i].rotationDeg;
        bits::storeLe16(p + 6, contacts[i].normX);
        bits::storeLe16(p + 8, contacts[i].normY);
        bits::storeLe16(p + 10, contacts[i].pressure);
        bits::storeLe16(p + 12, contacts[i].contactRadius);
    }
    return sendEncrypted(kMsgTouch, buf.data(), 4U + (count * 14U));
}

bool SatelliteClient::sendPenV7(std::uint8_t eventType, std::uint8_t toolAndBtns,
                                std::uint16_t normX, std::uint16_t normY, std::uint16_t pressure,
                                std::int16_t tiltXDeg, std::int16_t tiltYDeg,
                                std::uint16_t rotationDeg, std::uint32_t eventTimeUs) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = encodePenPayload(eventType, toolAndBtns, normX, normY, pressure, tiltXDeg,
                                          tiltYDeg, rotationDeg, eventTimeUs);
    return sendEncrypted(kMsgPen, payload.data(), payload.size());
}

bool SatelliteClient::sendClipboardChunk(std::uint32_t transferId, std::uint16_t chunkIdx,
                                         std::uint16_t chunkTotal, std::uint8_t flags,
                                         const std::uint8_t* utf8, std::size_t utf8Len) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    if (utf8Len > proto::kClipboardMaxChunkBytes || (utf8Len > 0U && utf8 == nullptr)) {
        return false;
    }
    std::array<std::uint8_t, 10> hdr{};
    putU32Be(hdr.data() + 0, transferId);
    putU16Be(hdr.data() + 4, chunkIdx);
    putU16Be(hdr.data() + 6, chunkTotal);
    hdr[8] = flags;
    hdr[9] = proto::kClipboardMimeUtf8;
    if (utf8Len == 0U) { return sendEncrypted(kMsgClipboard, hdr.data(), hdr.size()); }
    return sendEncryptedParts(kMsgClipboard, hdr.data(), hdr.size(), utf8, utf8Len);
}

bool SatelliteClient::sendSessionMode(std::uint8_t mode, std::uint8_t reason, std::uint16_t flags,
                                      std::uint32_t screenEpoch) {
    if (!proto::settledSpeaksV7(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        return false;
    }
    const auto payload = encodeSessionModePayload(mode, reason, flags, screenEpoch);
    return sendEncrypted(kMsgSessionMode, payload.data(), payload.size());
}

void SatelliteClient::sendTouchpad(int controllerIndex, bool finger0Active, std::uint8_t finger0Id,
                                   std::int16_t finger0X, std::int16_t finger0Y, bool finger1Active,
                                   std::uint8_t finger1Id, std::int16_t finger1X,
                                   std::int16_t finger1Y, bool buttonPressed,
                                   std::uint32_t eventTimeMs, bool rightPressed,
                                   std::int16_t scrollV) {
    // The settled version, never this client's own: a v1 satellite decodes only
    // the 16-byte frame and drops anything longer.
    if (proto::settledSpeaksV2(settledProtocolVersion_.load(std::memory_order_relaxed))) {
        reducer::TouchpadForward f = reducer::assembleTouchpadForward(
            finger0Active, finger0Id, finger0X, finger0Y, finger1Active, finger1Id, finger1X,
            finger1Y, buttonPressed, eventTimeMs);
        f.rightPressed = rightPressed;
        f.scrollV = scrollV;
        const auto payload = encodePointerPayload(static_cast<std::uint8_t>(controllerIndex), f);
        sendEncrypted(kMsgTouchpad, payload.data(), payload.size());
        return;
    }
    const auto payload = encodeTouchpadPayload(
        static_cast<std::uint8_t>(controllerIndex), finger0Active, finger0Id, finger0X, finger0Y,
        finger1Active, finger1Id, finger1X, finger1Y, buttonPressed, eventTimeMs);
    sendEncrypted(kMsgTouchpad, payload.data(), payload.size());
}

std::array<std::uint8_t, 3> SatelliteClient::encodeAudioFrameHeader(std::uint8_t controllerIndex,
                                                                    std::uint16_t seq) {
    return {controllerIndex, bits::byteOf(bits::u32(seq), 1U), bits::byteOf(bits::u32(seq), 0U)};
}

bool SatelliteClient::sendMicAudio(int controllerIndex, std::uint16_t seq, const std::uint8_t* opus,
                                   std::size_t opusLen) {
    // An empty packet is malformed by contract, and the satellite would drop
    // it anyway; the upper bound keeps the assembled payload under the
    // datagram ceiling so the refusal happens before the copy, not after.
    if (opus == nullptr || opusLen == 0 || opusLen > proto::kAudioWireMaxOpusBytes) {
        return false;
    }
    const auto header = encodeAudioFrameHeader(static_cast<std::uint8_t>(controllerIndex), seq);
    return sendEncryptedParts(kMsgMicAudio, header.data(), header.size(), opus, opusLen);
}

bool SatelliteClient::readMaterial(Material& out, std::uint32_t& generation) const {
    const std::uint32_t before = materialSeq_.generation();
    if ((before & 1U) != 0U) { return false; }
    if (!materialSeq_.read([&] { out = material_.load(); })) { return false; }
    if (materialSeq_.generation() != before) { return false; }
    generation = before;
    return true;
}

void SatelliteClient::startTxLoop() {
    if (txRunning_.exchange(true, std::memory_order_acq_rel)) { return; }
    txStopping_.store(false, std::memory_order_release);
    txThread_ = std::thread([this] { txLoop(); });
}

void SatelliteClient::stopTxLoop() {
    if (!txRunning_.exchange(false, std::memory_order_acq_rel)) { return; }
    txStopping_.store(true, std::memory_order_seq_cst);
    txWake_.notify();
    if (txThread_.joinable()) { txThread_.join(); }
}

void SatelliteClient::txLoop() {
    // Dedicated sender thread: takes zero TrackedMutexes (verified by Law 3) and
    // serializes counter draws, ChaCha20-Poly1305 AEAD, and non-blocking sendto()
    // with zero cross-thread spinlock contention or priority inversion.
    const thread::ScopedThreadRole role(thread::ThreadRole::Receive);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::Receive); }
    TxPacket pkt;
    for (;;) {
        txWake_.sleepUnless([this] {
            return txStopping_.load(std::memory_order_seq_cst) ||
                   (txQueue_ != nullptr && !txQueue_->empty());
        });
        while (txQueue_ != nullptr && txQueue_->pop(pkt)) {
            sealAndSendOnTx(pkt.msgType, pkt.payload.data(), pkt.len, pkt.generation);
        }
        if (txStopping_.load(std::memory_order_seq_cst) &&
            (txQueue_ == nullptr || txQueue_->empty())) {
            return;
        }
    }
}

void SatelliteClient::sealAndSendOnTx(std::uint16_t msgType, const std::uint8_t* payload,
                                      std::size_t len, std::uint32_t generation) {
    const int sock = sock_.load(std::memory_order_acquire);
    if (sock < 0) { return; }

    Material m;
    std::optional<std::uint32_t> ctr;
    for (int attempt = 0; attempt < 4; ++attempt) {
        std::uint32_t curGen = 0;
        if (!readMaterial(m, curGen)) { continue; }
        // Drop packets queued before a session re-key so stale pre-rekey frames
        // are never sealed under the new session key.
        if (curGen != generation) { return; }
        // Must never wrap: a second plaintext under one (key, nonce) leaks
        // keystream, so past 2^32-1 the session goes silent instead. The
        // proactive re-key re-PUTs long before that.
        const auto candidate =
            reducer::wireSendCounter(sendCounter_.fetch_add(1, std::memory_order_acq_rel));
        if (!candidate.has_value()) { return; }
        if (materialSeq_.generation() == curGen) {
            ctr = candidate;
            break;
        }
    }
    if (!ctr.has_value()) { return; }

    constexpr std::size_t kSmallInnerPayloadMax = 64;
    constexpr std::size_t kSmallPacketBytes =
        kHeaderSize + kInnerHeaderSize + kSmallInnerPayloadMax + kAuthTag;
    const std::uint32_t tokenBe = util::readU32Be(m.token.data());

    auto sealAndSend = [&](std::uint8_t* packetData) {
        std::uint8_t* const inner = packetData + kHeaderSize;
        const std::size_t innerLen = kInnerHeaderSize + len;
        putU16Be(inner, msgType);
        putU16Be(inner + 2, static_cast<std::uint16_t>(len));
        if (len > 0) { std::memcpy(inner + kInnerHeaderSize, payload, len); }
        std::memcpy(packetData, m.token.data(), m.token.size());
        putU32Be(packetData + 4, *ctr);
        unsigned long long cipherLen = 0;
        if (wire::encryptPacket(m.key.data(), wire::kDirClientToServer, *ctr, tokenBe, inner,
                                innerLen, inner, &cipherLen)) {
            const std::size_t packetLen = kHeaderSize + static_cast<std::size_t>(cipherLen);
            // MSG_DONTWAIT: a blocking sendto was observed to stall 1.5 s
            // across a Wi-Fi power-save transition.
            const ssize_t rc = ::sendto(sock, packetData, packetLen, MSG_NOSIGNAL | MSG_DONTWAIT,
                                        reinterpret_cast<const sockaddr*>(&dest_), sizeof(dest_));
            if (rc < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                softDrops_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };

    if (len <= kSmallInnerPayloadMax) {
        std::array<std::uint8_t, kSmallPacketBytes> smallPacket;
        sealAndSend(smallPacket.data());
        return;
    }
    std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> largePacket;
    sealAndSend(largePacket.data());
}

bool SatelliteClient::sendEncrypted(std::uint16_t msgType, const std::uint8_t* payload,
                                    std::size_t len) {
    return sendEncryptedParts(msgType, nullptr, 0, payload, len);
}

bool SatelliteClient::sendEncryptedParts(std::uint16_t msgType, const std::uint8_t* prefix,
                                         std::size_t prefixLen, const std::uint8_t* payload,
                                         std::size_t payloadLen) {
    if (sock_.load(std::memory_order_acquire) < 0 || !txRunning_.load(std::memory_order_acquire) ||
        txQueue_ == nullptr) {
        return false;
    }
    if ((prefix == nullptr && prefixLen > 0) || (payload == nullptr && payloadLen > 0)) {
        return false;
    }
    // Datagram ceiling (overflow-safe before summing prefixLen + payloadLen).
    // Nothing legitimate approaches it — everything but audio sits under 30 bytes,
    // and a real 20 ms Opus packet is ~80-240 — so an oversize payload is a caller
    // bug: refuse it here rather than emit a fragmented datagram the satellite
    // would truncate and fail the AEAD on. Logged once per client, not per frame
    // (see oversizeSendLogged_).
    if (prefixLen > proto::kUdpMaxInnerPayloadBytes ||
        payloadLen > proto::kUdpMaxInnerPayloadBytes - prefixLen) {
        if (!oversizeSendLogged_.exchange(true, std::memory_order_relaxed)) {
            qWarning("SatelliteClient: refusing oversize payload (%zu+%zu > %zu bytes, "
                     "msgType 0x%04X)",
                     prefixLen, payloadLen, proto::kUdpMaxInnerPayloadBytes, msgType);
        }
        return false;
    }
    if (!reducer::wireSendCounter(sendCounter_.load(std::memory_order_relaxed)).has_value()) {
        return false;
    }

    const std::uint32_t enqueueGen = materialSeq_.generation();
    if ((enqueueGen & 1U) != 0U) { return false; }

    const std::size_t len = prefixLen + payloadLen;
    const bool queued = txQueue_->push([&](TxPacket& pkt) {
        pkt.msgType = msgType;
        pkt.len = static_cast<std::uint16_t>(len);
        pkt.generation = enqueueGen;
        if (prefix != nullptr && prefixLen > 0) {
            std::memcpy(pkt.payload.data(), prefix, prefixLen);
        }
        if (payload != nullptr && payloadLen > 0) {
            std::memcpy(pkt.payload.data() + prefixLen, payload, payloadLen);
        }
    });
    if (!queued) {
        softDrops_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    wireCounters_.countSent(msgType);
    txWake_.notify();
    return true;
}

void SatelliteClient::startHeartbeat() {
    if (heartbeatRunning_.exchange(true)) { return; }
    missedAcks_.store(0, std::memory_order_relaxed);
    connectionAlive_.store(true, std::memory_order_relaxed);
    heartbeatThread_ = std::thread([this] { heartbeatLoop(); });
}

void SatelliteClient::stopHeartbeat() {
    if (!heartbeatRunning_.exchange(false)) { return; }
    if (heartbeatThread_.joinable()) { heartbeatThread_.join(); }
}

void SatelliteClient::heartbeatLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Heartbeat);
    using namespace std::chrono;
    while (heartbeatRunning_.load(std::memory_order_relaxed)) {
        const int settled = settledProtocolVersion_.load(std::memory_order_relaxed);
        if (proto::settledSpeaksScreen(settled) &&
            screenGrantActive_.load(std::memory_order_acquire)) {
            std::array<std::uint8_t, proto::kHeartbeatScreenEpochBytes> epochBuf{};
            bits::storeBe32(epochBuf.data(), clientScreenEpoch_.load(std::memory_order_relaxed));
            sendEncrypted(kMsgHeartbeatPing, epochBuf.data(), epochBuf.size());
        } else {
            sendEncrypted(kMsgHeartbeatPing, nullptr, 0);
        }
        // Arm only when no ping is outstanding, or the outstanding one aged past
        // the loss cap. Overwriting would pair a late ack with the newer ping's
        // stamp and read artificially low.
        const std::int64_t now = nowSteadyUs();
        if (reducer::shouldArmPing(pingSentUs_.load(std::memory_order_relaxed), now)) {
            pingSentUs_.store(now, std::memory_order_relaxed);
        }
        const int missed = missedAcks_.fetch_add(1, std::memory_order_relaxed) + 1;
        if (missed >= kHeartbeatMissMax) {
            connectionAlive_.store(false, std::memory_order_relaxed);
        }
        // Chunked so stopHeartbeat() returns promptly.
        auto slept = 0U;
        while (heartbeatRunning_.load(std::memory_order_relaxed) && slept < kHeartbeatIntervalMs) {
            std::this_thread::sleep_for(milliseconds(100));
            slept += 100;
        }
    }
}

void SatelliteClient::startReceiveLoop() {
    if (ackRunning_.exchange(true)) { return; }
    ackThread_ = std::thread([this] { receiveLoop(); });
}

void SatelliteClient::stopReceiveLoop() {
    if (!ackRunning_.exchange(false)) { return; }
    if (ackThread_.joinable()) { ackThread_.join(); }
}

void SatelliteClient::receiveLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Receive);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::Receive); }
    // A full datagram, not the 256 bytes of the pre-audio protocol: recvfrom
    // TRUNCATES a UDP datagram to the buffer and a truncated SPEAKER_AUDIO
    // ciphertext then fails the AEAD, so every full-size audio frame would be
    // silently dropped here.
    std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> buf{};
    while (ackRunning_.load(std::memory_order_relaxed)) {
        const int sock = sock_.load(std::memory_order_acquire);
        if (sock < 0) { break; }
        sockaddr_in from{};
        socklen_t fl = sizeof(from);
        const ssize_t n =
            ::recvfrom(sock, buf.data(), buf.size(), 0, reinterpret_cast<sockaddr*>(&from), &fl);
        if (n <= 0) {
            continue; // EAGAIN / EWOULDBLOCK on SO_RCVTIMEO
        }
        processIncomingInPlace(buf.data(), static_cast<std::size_t>(n));
    }
}

namespace {

// A message that did not parse is dropped, and so is one nobody handles.
template <typename Handler, typename Parsed>
void callHandler(const Handler& handler, const std::optional<Parsed>& msg) {
    if (msg && handler) { handler(*msg); }
}

} // namespace

// False for a packet this session cannot read: a foreign token, a replay, a body that does not
// authenticate, or one that arrived while a re-key replaced the key it was read under. Opened in
// place; the plaintext starts kHeaderSize into `buf`.
bool SatelliteClient::decryptIncoming(std::uint8_t* buf, std::size_t n,
                                      unsigned long long& plainLen) {
    Material m;
    std::uint32_t generation = 0;
    if (!readMaterial(m, generation)) { return false; }
    if (std::memcmp(buf, m.token.data(), m.token.size()) != 0) { return false; }

    const std::uint64_t mark = recvMark_.load(std::memory_order_acquire);
    if ((mark >> 32U) != generation) { return false; }
    const auto last = static_cast<std::uint32_t>(mark);
    const std::uint32_t counter = util::readU32Be(buf + 4);
    if (last != 0 && counter <= last) { return false; }

    if (!wire::decryptPacket(m.key.data(), wire::kDirServerToClient, counter,
                             util::readU32Be(m.token.data()), buf + kHeaderSize, n - kHeaderSize,
                             buf + kHeaderSize, &plainLen)) {
        return false;
    }
    std::uint64_t expected = mark;
    return recvMark_.compare_exchange_strong(expected, (std::uint64_t{generation} << 32U) | counter,
                                             std::memory_order_acq_rel, std::memory_order_acquire);
}

// exchange(), so a duplicate ack cannot double-count the same ping. The window drops a sample past
// the loss cap, so a reclaimed ping's late ack never skews the median; a full ring drops it here.
void SatelliteClient::recordAckLatency() {
    const std::int64_t sent = pingSentUs_.exchange(0, std::memory_order_relaxed);
    if (sent == 0) { return; }
    latencySamples_.push(static_cast<double>(nowSteadyUs() - sent) / 1000.0);
}

void SatelliteClient::drainLatencySamplesLocked() const {
    double rttMs = 0.0;
    while (latencySamples_.pop(rttMs)) { latencyWindow_.push(rttMs); }
}

void SatelliteClient::onHeartbeatAck(const std::uint8_t* body, std::size_t bodyLen) {
    recordAckLatency();
    missedAcks_.store(0, std::memory_order_relaxed);
    connectionAlive_.store(true, std::memory_order_relaxed);

    const auto ack = parseHeartbeatAck(body, bodyLen);
    if (!ack) { return; }
    latestAck_.store(proto::packHeartbeatAck(ack->backendAvailable, ack->totalActiveControllers,
                                             ack->epoch, ack->activeBitmap),
                     std::memory_order_release);
    callHandler(handlers_->ack, ack);
}

// Gone server-side already, so the heartbeat death window is skipped.
void SatelliteClient::onSessionClose(const std::uint8_t* body, std::size_t bodyLen) {
    if (bodyLen < 1) { return; }
    const std::uint8_t reason = body[0];
    sessionCloseReason_.store(static_cast<std::int32_t>(reason), std::memory_order_relaxed);
    connectionAlive_.store(false, std::memory_order_relaxed);
    if (handlers_->close) { handlers_->close(reason); }
}

void SatelliteClient::onPointerRefused(const std::uint8_t* body, std::size_t bodyLen) {
    const auto parsed = parsePointerRefusedMessage(body, bodyLen);
    if (!parsed) { return; }
    pointerRefused_.store(parsed->refused, std::memory_order_relaxed);
    callHandler(handlers_->pointerRefused, parsed);
}

void SatelliteClient::onScreenState(const std::uint8_t* body, std::size_t bodyLen) {
    const auto parsed = parseScreenStateMessage(body, bodyLen);
    if (!parsed) { return; }
    latestScreenEpoch_.store((std::uint64_t{1} << 32U) | std::uint64_t{parsed->screenEpoch},
                             std::memory_order_release);
    callHandler(handlers_->screenState, parsed);
}

void SatelliteClient::dispatchIncoming(std::uint16_t msgType, const std::uint8_t* body,
                                       std::size_t bodyLen) {
    if (auto next = handlersBox_.take()) { handlers_ = std::move(next); }
    wireCounters_.countReceived(msgType);
    const Handlers& h = *handlers_;
    switch (msgType) {
    case kMsgHeartbeatAck:
        onHeartbeatAck(body, bodyLen);
        return;
    case kMsgRumble:
        callHandler(h.rumble, parseRumbleMessage(body, bodyLen));
        return;
    case kMsgLightbar:
        callHandler(h.lightbar, parseLightbarMessage(body, bodyLen));
        return;
    case kMsgTriggerEffects:
        callHandler(h.triggerEffects, parseTriggerEffectsMessage(body, bodyLen));
        return;
    case kMsgPlayerLeds:
        callHandler(h.playerLeds, parsePlayerLedsMessage(body, bodyLen));
        return;
    case kMsgSpeakerAudio:
        // The message borrows the receive buffer: the handler decodes or copies before returning,
        // which is the SpeakerAudioMessage contract.
        callHandler(h.speakerAudio, parseSpeakerAudioMessage(body, bodyLen));
        return;
    case kMsgHapticAudio:
        // Same shape and the same borrowing contract as the speaker frame.
        callHandler(h.hapticAudio, parseSpeakerAudioMessage(body, bodyLen));
        return;
    case kMsgMicLed:
        callHandler(h.micLed, parseMicLedMessage(body, bodyLen));
        return;
    case kMsgPointerRefused:
        onPointerRefused(body, bodyLen);
        return;
    case kMsgScreenState:
        onScreenState(body, bodyLen);
        return;
    case kMsgClipboard:
        callHandler(h.clipboard, parseClipboardMessage(body, bodyLen));
        return;
    case kMsgSessionMode:
        callHandler(h.sessionMode, parseSessionModeMessage(body, bodyLen));
        return;
    case kMsgSessionClose:
        onSessionClose(body, bodyLen);
        return;
    default:
        return;
    }
}

void SatelliteClient::processIncoming(const std::uint8_t* buf, std::size_t n) {
    if (n > proto::kUdpDatagramMaxBytes) { return; }
    std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> copy{};
    std::memcpy(copy.data(), buf, n);
    processIncomingInPlace(copy.data(), n);
}

void SatelliteClient::processIncomingInPlace(std::uint8_t* buf, std::size_t n) {
    if (n < kHeaderSize + kAuthTag) { return; }
    unsigned long long plainLen = 0;
    if (!decryptIncoming(buf, n, plainLen)) { return; }
    if (plainLen < kInnerHeaderSize) { return; }
    const std::uint8_t* plain = buf + kHeaderSize;
    dispatchIncoming(readU16Be(plain), plain + kInnerHeaderSize,
                     static_cast<std::size_t>(plainLen) - kInnerHeaderSize);
}

template <typename Edit> void SatelliteClient::editHandlers(Edit&& edit) {
    std::lock_guard<thread::TrackedMutex> lock(handlersMtx_);
    edit(handlersDraft_);
    handlersBox_.publish(std::make_unique<const Handlers>(handlersDraft_));
}

void SatelliteClient::setRumbleHandler(RumbleHandler handler) {
    editHandlers([&handler](Handlers& h) { h.rumble = std::move(handler); });
}

void SatelliteClient::setLightbarHandler(LightbarHandler handler) {
    editHandlers([&handler](Handlers& h) { h.lightbar = std::move(handler); });
}

void SatelliteClient::setTriggerEffectsHandler(TriggerEffectsHandler handler) {
    editHandlers([&handler](Handlers& h) { h.triggerEffects = std::move(handler); });
}

void SatelliteClient::setPlayerLedsHandler(PlayerLedsHandler handler) {
    editHandlers([&handler](Handlers& h) { h.playerLeds = std::move(handler); });
}

void SatelliteClient::setSpeakerAudioHandler(SpeakerAudioHandler handler) {
    editHandlers([&handler](Handlers& h) { h.speakerAudio = std::move(handler); });
}

void SatelliteClient::setHapticAudioHandler(HapticAudioHandler handler) {
    editHandlers([&handler](Handlers& h) { h.hapticAudio = std::move(handler); });
}

void SatelliteClient::setMicLedHandler(MicLedHandler handler) {
    editHandlers([&handler](Handlers& h) { h.micLed = std::move(handler); });
}

void SatelliteClient::setPointerRefusedHandler(PointerRefusedHandler handler) {
    editHandlers([&handler](Handlers& h) { h.pointerRefused = std::move(handler); });
}

void SatelliteClient::setScreenStateHandler(ScreenStateHandler handler) {
    editHandlers([&handler](Handlers& h) { h.screenState = std::move(handler); });
}

void SatelliteClient::setClipboardHandler(ClipboardHandler handler) {
    editHandlers([&handler](Handlers& h) { h.clipboard = std::move(handler); });
}

void SatelliteClient::setSessionModeHandler(SessionModeHandler handler) {
    editHandlers([&handler](Handlers& h) { h.sessionMode = std::move(handler); });
}

void SatelliteClient::setHeartbeatAckHandler(HeartbeatAckHandler handler) {
    editHandlers([&handler](Handlers& h) { h.ack = std::move(handler); });
}

void SatelliteClient::setCloseHandler(CloseHandler handler) {
    editHandlers([&handler](Handlers& h) { h.close = std::move(handler); });
}

SatelliteClient::LatencySnapshot SatelliteClient::latencySnapshot() const {
    std::lock_guard<thread::TrackedMutex> lock(latencyMtx_);
    drainLatencySamplesLocked();
    return {latencyWindow_.oneWayP50Ms(), latencyWindow_.count()};
}

reducer::LatencySummary SatelliteClient::latencySummary() const {
    std::lock_guard<thread::TrackedMutex> lock(latencyMtx_);
    drainLatencySamplesLocked();
    return latencyWindow_.summary();
}

std::optional<SatelliteClient::PointerRefusedMessage>
SatelliteClient::parsePointerRefusedMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < kPointerRefusedPayloadLen) { return std::nullopt; }
    if (payload[0] == proto::kPointerRefusedCleared) { return PointerRefusedMessage{false}; }
    if (payload[0] == proto::kPointerRefusedBlocked) { return PointerRefusedMessage{true}; }
    return std::nullopt;
}

std::optional<SatelliteClient::ScreenStateMessage>
SatelliteClient::parseScreenStateMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len != kScreenStatePayloadLen) { return std::nullopt; }
    return ScreenStateMessage{bits::loadBe32(payload)};
}

std::optional<SatelliteClient::ClipboardMessage>
SatelliteClient::parseClipboardMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < static_cast<std::size_t>(proto::kClipboardHeaderBytes)) {
        return std::nullopt;
    }
    const std::size_t utf8Len = len - static_cast<std::size_t>(proto::kClipboardHeaderBytes);
    if (utf8Len > proto::kClipboardMaxChunkBytes) { return std::nullopt; }
    ClipboardMessage msg;
    msg.transferId = bits::loadBe32(payload + 0);
    msg.chunkIdx = readU16Be(payload + 4);
    msg.chunkTotal = readU16Be(payload + 6);
    msg.flags = payload[8];
    msg.mimeType = payload[9];
    msg.utf8 = utf8Len > 0U ? (payload + 10) : nullptr;
    msg.utf8Len = utf8Len;
    return msg;
}

std::optional<SatelliteClient::SessionModeMessage>
SatelliteClient::parseSessionModeMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len != kSessionModePayloadLen) { return std::nullopt; }
    SessionModeMessage msg;
    msg.mode = payload[0];
    msg.reason = payload[1];
    msg.flags = readU16Be(payload + 2);
    msg.screenEpoch = bits::loadBe32(payload + 4);
    return msg;
}

std::optional<SatelliteClient::HeartbeatAck>
SatelliteClient::parseHeartbeatAck(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < proto::kHeartbeatAckPayloadBytes) { return std::nullopt; }
    HeartbeatAck a;
    a.backendAvailable = payload[0] != 0;
    a.totalActiveControllers = payload[1];
    a.epoch = readU16Be(payload + 2);
    a.activeBitmap = readU16Be(payload + 4);
    return a;
}

std::optional<SatelliteClient::LightbarMessage>
SatelliteClient::parseLightbarMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < 4) { return std::nullopt; }
    LightbarMessage lm;
    lm.controllerIndex = payload[0];
    lm.r = payload[1];
    lm.g = payload[2];
    lm.b = payload[3];
    return lm;
}

std::optional<SatelliteClient::TriggerEffectsMessage>
SatelliteClient::parseTriggerEffectsMessage(const std::uint8_t* payload, std::size_t len) {
    // Exact length, not a floor: the blocks are replayed verbatim into the pad,
    // so a short frame would ship uninitialised bytes to firmware.
    if (payload == nullptr || len < kTriggerEffectsPayloadLen) { return std::nullopt; }
    TriggerEffectsMessage tm;
    tm.controllerIndex = payload[0];
    constexpr auto kBlock = static_cast<std::size_t>(proto::kTriggerEffectBlockBytes);
    std::memcpy(tm.left.data(), payload + 1, kBlock);
    std::memcpy(tm.right.data(), payload + 1 + kBlock, kBlock);
    return tm;
}

std::optional<SatelliteClient::PlayerLedsMessage>
SatelliteClient::parsePlayerLedsMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < kPlayerLedsPayloadLen) { return std::nullopt; }
    PlayerLedsMessage pm;
    pm.controllerIndex = payload[0];
    pm.ledMask = payload[1];
    return pm;
}

std::optional<SatelliteClient::SpeakerAudioMessage>
SatelliteClient::parseSpeakerAudioMessage(const std::uint8_t* payload, std::size_t len) {
    // Floor, not exact: everything after the 3-byte header IS the Opus packet
    // (Opus packets are self-delimiting), and a header with no Opus byte behind
    // it is malformed — a silence frame is a 1-byte DTX packet, never an empty
    // one.
    if (payload == nullptr || len < kAudioWireMinPayloadLen) { return std::nullopt; }
    SpeakerAudioMessage sm;
    sm.controllerIndex = payload[0];
    sm.seq = readU16Be(payload + 1);
    sm.opus = payload + proto::kAudioWireHeaderBytes;
    sm.opusLen = len - static_cast<std::size_t>(proto::kAudioWireHeaderBytes);
    return sm;
}

std::optional<SatelliteClient::MicLedMessage>
SatelliteClient::parseMicLedMessage(const std::uint8_t* payload, std::size_t len) {
    // Exact length, unlike the floor rules above: the message is a coalesced
    // last-value-wins state, so a longer frame is not a newer server appending
    // fields but a frame this client does not understand at all.
    if (payload == nullptr || len != kMicLedPayloadLen) { return std::nullopt; }
    // An unknown state byte is dropped rather than clamped: rendering "some
    // lamp mode" the game never asked for would be a guess at firmware.
    if (payload[1] >= proto::kMicLedStateCount) { return std::nullopt; }
    MicLedMessage mm;
    mm.controllerIndex = payload[0];
    mm.state = payload[1];
    return mm;
}

std::optional<SatelliteClient::RumbleMessage>
SatelliteClient::parseRumbleMessage(const std::uint8_t* payload, std::size_t len) {
    if (payload == nullptr || len < kRumblePayloadLen) { return std::nullopt; }
    RumbleMessage rm;
    rm.controllerIndex = payload[0];
    rm.strongMagnitude = readU16Be(payload + 1);
    rm.weakMagnitude = readU16Be(payload + 3);
    rm.durationMs = readU16Be(payload + 5);
    return rm;
}

} // namespace dish::net
