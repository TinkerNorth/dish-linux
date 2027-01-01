// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "SatelliteSender.h"

#include "architecture/TrackedMutex.h"
#include "core/Bits.h"
#include "core/wire/SessionCrypto.h"
#include "source/system/ThreadPriority.h"

#include <QtGlobal>

#include <sys/socket.h>

#include <cstring>
#include <utility>

namespace dish::net {

namespace {

constexpr std::size_t kTokenSize = 4;
constexpr std::size_t kHeaderSize = 8;      // token(4) + counter(4)
constexpr std::size_t kInnerHeaderSize = 4; // type(2) + payload length(2)

// MSG_DONTWAIT: a blocking sendto was observed to stall 1.5 s across a Wi-Fi power-save transition.
ssize_t sendToSystem(int socket, const std::uint8_t* datagram, std::size_t size,
                     const sockaddr_in& to) {
    return ::sendto(socket, datagram, size, MSG_NOSIGNAL | MSG_DONTWAIT,
                    reinterpret_cast<const sockaddr*>(&to), sizeof(to));
}

} // namespace

SatelliteSender::SatelliteSender(diagnostics::WireCounters& counters)
    : SatelliteSender(counters, &sendToSystem) {}

SatelliteSender::SatelliteSender(diagnostics::WireCounters& counters, SendDatagram sendDatagram)
    : counters_(counters), sendDatagram_(std::move(sendDatagram)) {}

SatelliteSender::~SatelliteSender() { close(); }

void SatelliteSender::open(int socket, const sockaddr_in& to) {
    close();
    betweenDatagrams([this, socket, &to](Ring&) {
        socket_ = socket;
        to_ = to;
    });
    stopping_.store(false, std::memory_order_relaxed);
    thread_ = std::thread(&SatelliteSender::runSenderThread, this);
    open_.store(true, std::memory_order_release);
}

void SatelliteSender::close() {
    open_.store(false, std::memory_order_release);
    betweenDatagrams([this](Ring& ring) {
        sendAllThatIsIn(ring);
        socket_ = -1;
    });
    if (!thread_.joinable()) { return; }
    stopping_.store(true, std::memory_order_relaxed);
    handedOver_.release();
    thread_.join();
}

void SatelliteSender::rekey(const std::array<std::uint8_t, 4>& token,
                            const std::array<std::uint8_t, 32>& key) {
    betweenDatagrams([this, &token, &key](Ring&) {
        token_ = token;
        key_ = key;
        // Safe to restart only because the key rotated with the token.
        nextCounter_.store(1, std::memory_order_relaxed);
        session_.fetch_add(1, std::memory_order_relaxed);
    });
}

template <typename Change> void SatelliteSender::betweenDatagrams(Change&& change) {
    if (!outbound_->alone(std::forward<Change>(change), kMostPerCall,
                          [this](Datagram& datagram) { sealAndSend(datagram); })) {
        handedOver_.release();
    }
}

// No more than it can hold, as others may go on leaving some.
void SatelliteSender::sendAllThatIsIn(Ring& ring) {
    const auto send = [this](Datagram& datagram) { sealAndSend(datagram); };
    for (std::size_t n = 0; n < kRingCapacity && ring.consume(send); ++n) {}
}

// Nothing legitimate approaches the ceiling: everything but audio sits under 30 bytes, and a real
// 20 ms Opus packet is about 80 to 240. An oversize payload is a caller's bug, refused here rather
// than sent as a fragmented datagram the satellite would truncate and fail the AEAD on. Logged once
// per session, since a caller that does it does it 50 times a second. Compared without a sum that
// could overflow.
bool SatelliteSender::fits(std::uint16_t msgType, std::size_t headSize, std::size_t bodySize) {
    const bool headFits = headSize <= proto::kUdpMaxInnerPayloadBytes;
    if (headFits && bodySize <= proto::kUdpMaxInnerPayloadBytes - headSize) { return true; }
    if (!oversizeLogged_.exchange(true, std::memory_order_relaxed)) {
        qWarning("SatelliteSender: refusing oversize payload (%zu+%zu > %zu bytes, "
                 "msgType 0x%04X)",
                 headSize, bodySize, proto::kUdpMaxInnerPayloadBytes, msgType);
    }
    return false;
}

bool SatelliteSender::send(std::uint32_t session, std::uint16_t msgType, const std::uint8_t* head,
                           std::size_t headSize, const std::uint8_t* body, std::size_t bodySize) {
    if (!open_.load(std::memory_order_acquire)) { return false; }
    if ((head == nullptr && headSize > 0) || (body == nullptr && bodySize > 0)) { return false; }
    if (!fits(msgType, headSize, bodySize)) { return false; }
    const std::uint64_t next = nextCounter_.load(std::memory_order_relaxed);
    if (!reducer::wireSendCounter(next).has_value()) { return false; }

    const std::size_t payloadSize = headSize + bodySize;
    const bool left = outbound_->leave([&](Datagram& datagram) {
        datagram.msgType = msgType;
        datagram.innerSize = static_cast<std::uint16_t>(kInnerHeaderSize + payloadSize);
        datagram.session = session;
        std::uint8_t* const inner = datagram.bytes.data() + kHeaderSize;
        bits::storeBe16(inner, msgType);
        bits::storeBe16(inner + 2, static_cast<std::uint16_t>(payloadSize));
        if (headSize > 0) { std::memcpy(inner + kInnerHeaderSize, head, headSize); }
        if (bodySize > 0) { std::memcpy(inner + kInnerHeaderSize + headSize, body, bodySize); }
    });
    if (!left) { return false; }
    sendOnThisThread();
    return true;
}

bool SatelliteSender::sendWhatIsLeft() {
    return outbound_->takeTurn(kMostPerCall, [this](Datagram& datagram) { sealAndSend(datagram); });
}

void SatelliteSender::sendOnThisThread() {
    if (!sendWhatIsLeft()) { handedOver_.release(); }
}

// With the turn. A counter value is spent on every attempt, whether or not the datagram leaves: a
// value used twice would repeat a nonce under the key.
void SatelliteSender::sealAndSend(Datagram& datagram) {
    const bool isOfThisSession = datagram.session == session_.load(std::memory_order_relaxed);
    if (socket_ < 0 || !isOfThisSession) { return; }
    const std::uint64_t next = nextCounter_.load(std::memory_order_relaxed);
    const auto counter = reducer::wireSendCounter(next);
    if (!counter.has_value()) { return; }
    nextCounter_.store(next + 1, std::memory_order_relaxed);

    std::uint8_t* const bytes = datagram.bytes.data();
    std::uint8_t* const inner = bytes + kHeaderSize;
    std::memcpy(bytes, token_.data(), kTokenSize);
    bits::storeBe32(bytes + kTokenSize, *counter);
    unsigned long long sealedSize = 0;
    const bool sealed = wire::encryptPacket(key_.data(), wire::kDirClientToServer, *counter,
                                            bits::loadBe32(token_.data()), inner,
                                            datagram.innerSize, inner, &sealedSize);
    if (!sealed) { return; }

    const std::size_t size = kHeaderSize + static_cast<std::size_t>(sealedSize);
    const ssize_t sent = sendDatagram_(socket_, bytes, size, to_);
    if (sent == static_cast<ssize_t>(size)) { counters_.countSent(datagram.msgType); }
}

// It carries reports past a holder's bound, so it asks for the priority the input threads have.
void SatelliteSender::runSenderThread() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Receive);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::Receive); }
    for (;;) {
        handedOver_.acquire();
        if (stopping_.load(std::memory_order_relaxed)) { return; }
        while (!sendWhatIsLeft()) {}
    }
}

} // namespace dish::net
