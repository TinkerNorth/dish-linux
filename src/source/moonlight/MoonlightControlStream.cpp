// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightControlStream.h"

#include "architecture/TrackedMutex.h"
#include "source/system/ThreadPriority.h"

#include <enet/enet.h>

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>

namespace dish::source::moon {
namespace {

std::int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// One process-wide ENet runtime, alive from first use to exit. False when it
// never came up, which every start then reports as its own failure.
bool ensureEnetInitialized() {
    static const bool initialized = [] { return enet_initialize() == 0; }();
    return initialized;
}

constexpr std::int64_t kPingIntervalMs = 500;
constexpr std::int64_t kConnectTimeoutMs = 5000;
constexpr std::uint8_t kChannel = 0;
constexpr std::size_t kChannelCount = 1;
constexpr int kServicePollMs = 2;
constexpr int kIdlePollMaxMs = 50;
constexpr std::size_t kDiscardBatch = 32;

// ENet 1.3.18's enet_peer_has_outgoing_commands, which the 1.3.17 fork vendored here predates: a
// reliable command queued, or sent and not yet acknowledged.
bool hasOutgoingCommands(const ENetPeer* peer) {
    return !enet_list_empty(&peer->outgoingCommands) ||
           !enet_list_empty(&peer->sentReliableCommands);
}

} // namespace

// Exclusively owned by MoonlightRx while thread_ is live; see the header for
// why the ENet types stay out of it.
struct MoonlightControlStream::Link {
    ENetHost* host = nullptr;
    ENetPeer* peer = nullptr;
};

MoonlightControlStream::MoonlightControlStream(const PriorityRequester* priority)
    : priority_(priority), link_(std::make_unique<Link>()),
      wakeFd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}

MoonlightControlStream::~MoonlightControlStream() {
    stop(false);
    if (wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

bool MoonlightControlStream::start(const std::string& hostAddress, std::uint16_t port,
                                   std::uint32_t connectData,
                                   const std::array<std::uint8_t, 16>& rikey) {
    stop(false);
    if (!ensureEnetInitialized()) { return false; }

    ENetAddress address{};
    if (enet_address_set_host(&address, hostAddress.c_str()) != 0) { return false; }
    enet_address_set_port(&address, port);

    if (!cipher_.setKey(rikey)) { return false; }
    seq_ = 0;
    for (auto& slot : slots_) { slot.inUse = false; }
    nextSlot_ = 0;
    OutboundCmd stale;
    while (outbound_.pop(stale)) {}
    drainWakeFd();

    link_->host = enet_host_create(address.address.ss_family, nullptr, 1, kChannelCount, 0, 0);
    if (link_->host == nullptr) { return false; }
    link_->peer = enet_host_connect(link_->host, &address, kChannelCount, connectData);
    if (link_->peer == nullptr) {
        enet_host_destroy(link_->host);
        link_->host = nullptr;
        return false;
    }
    const int socket = link_->host->socket;

    lastPingMs_ = steadyNowMs();
    connectDeadlineMs_ = steadyNowMs() + kConnectTimeoutMs;
    awaitingAck_ = false;

    sendTerminationOnStop_.store(false, std::memory_order_relaxed);
    stopRequested_.store(false, std::memory_order_relaxed);
    connected_.store(false, std::memory_order_release);
    waiting_.store(false, std::memory_order_relaxed);
    running_.store(true, std::memory_order_release);
    // The socket stays open until stop() destroys the host, after joining this thread.
    thread_ = std::thread([this, socket] { serviceLoop(socket); });
    return true;
}

void MoonlightControlStream::stop(bool sendTermination) {
    if (thread_.joinable()) {
        sendTerminationOnStop_.store(sendTermination, std::memory_order_release);
        stopRequested_.store(true, std::memory_order_seq_cst);
        running_.store(false, std::memory_order_seq_cst);
        signalWake();
        thread_.join();
    }
    if (link_->host != nullptr) {
        thread::blockingRegion("enet.teardown");
        enet_host_destroy(link_->host);
        link_->host = nullptr;
    }
    link_->peer = nullptr;
    connected_.store(false, std::memory_order_release);
}

void MoonlightControlStream::setDiscardSockets(int fd0, int fd1) noexcept {
    discardFd0_.store(fd0, std::memory_order_release);
    discardFd1_.store(fd1, std::memory_order_release);
    signalWake();
}

void MoonlightControlStream::drainDiscardSockets() const noexcept {
    const std::array<int, 2> fds = {
        discardFd0_.load(std::memory_order_acquire),
        discardFd1_.load(std::memory_order_acquire),
    };
    std::array<std::uint8_t, kDiscardBatch> sink{};
    std::array<iovec, kDiscardBatch> iovs{};
    std::array<mmsghdr, kDiscardBatch> msgs{};
    for (std::size_t i = 0; i < kDiscardBatch; ++i) {
        iovs[i].iov_base = &sink[i];
        iovs[i].iov_len = 1;
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }
    for (const int fd : fds) {
        if (fd < 0) { continue; }
        for (;;) {
            const int got = ::recvmmsg(fd, msgs.data(), static_cast<unsigned int>(kDiscardBatch),
                                       MSG_DONTWAIT | MSG_TRUNC, nullptr);
            if (got < static_cast<int>(kDiscardBatch)) { break; }
        }
    }
}

void MoonlightControlStream::enqueue(const OutboundCmd& cmd) {
    if (!connected_.load(std::memory_order_acquire)) { return; }
    if (!outbound_.push([&cmd](OutboundCmd& slot) { slot = cmd; })) { return; }
    outboundSeq_.fetch_add(1, std::memory_order_seq_cst);
    if (waiting_.load(std::memory_order_seq_cst)) { signalWake(); }
}

void MoonlightControlStream::signalWake() const noexcept {
    if (wakeFd_ < 0) { return; }
    constexpr std::uint64_t kOne = 1;
    // EAGAIN means the counter is already non-zero and poll() will wake.
    ssize_t n = ::write(wakeFd_, &kOne, sizeof(kOne));
    while (n < 0 && errno == EINTR) { n = ::write(wakeFd_, &kOne, sizeof(kOne)); }
}

void MoonlightControlStream::drainWakeFd() const noexcept {
    if (wakeFd_ < 0) { return; }
    std::uint64_t count = 0;
    // EAGAIN means nothing is queued on the eventfd.
    ssize_t n = ::read(wakeFd_, &count, sizeof(count));
    while (n < 0 && errno == EINTR) { n = ::read(wakeFd_, &count, sizeof(count)); }
}

void MoonlightControlStream::notifyLink(bool connected) {
    if (linkHandler_) { linkHandler_(connected); }
}

bool MoonlightControlStream::linkUp() const {
    return link_->host != nullptr && link_->peer != nullptr &&
           connected_.load(std::memory_order_relaxed);
}

void MoonlightControlStream::flushLink() {
    if (link_->host == nullptr) { return; }
    thread::blockingRegion("enet.flush");
    enet_host_flush(link_->host);
}

bool MoonlightControlStream::queuePacket(const std::uint8_t* sealed, std::size_t sealedLen,
                                         Slot* slot) {
    ENetPacket* packet = nullptr;
    if (slot != nullptr) {
        packet = enet_packet_create(nullptr, 0,
                                    static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE) |
                                        static_cast<enet_uint32>(ENET_PACKET_FLAG_NO_ALLOCATE));
        if (packet != nullptr) {
            packet->data = slot->buffer.data();
            packet->dataLength = sealedLen;
            packet->userData = slot;
            // MoonlightRx exclusively runs ENet while live, and stop() destroys
            // the host only after thread_.join(), so inUse is single-threaded.
            packet->freeCallback = [](ENetPacket* freed) {
                auto* released = static_cast<Slot*>(freed->userData);
                if (released != nullptr) { released->inUse = false; }
            };
            slot->inUse = true;
        }
    } else {
        // Ring exhausted (deep unacked backlog): fall back to a copying send
        // rather than dropping input.
        packet = enet_packet_create(sealed, sealedLen,
                                    static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE));
    }
    if (packet == nullptr) { return false; }
    if (enet_peer_send(link_->peer, kChannel, packet) < 0) {
        enet_packet_destroy(packet);
        return false;
    }
    awaitingAck_ = true;
    return true;
}

bool MoonlightControlStream::sealAndQueue(const std::uint8_t* plaintext, std::size_t len) {
    if (!linkUp()) { return false; }
    Slot* slot = nullptr;
    for (std::size_t i = 0; i < kSlotCount; ++i) {
        Slot& candidate = slots_[(nextSlot_ + i) % kSlotCount];
        if (!candidate.inUse) {
            slot = &candidate;
            nextSlot_ = ((nextSlot_ + i) % kSlotCount) + 1;
            break;
        }
    }

    if (slot != nullptr) {
        const std::size_t sealedLen = cipher_.seal(seq_, plaintext, len, slot->buffer.data());
        if (sealedLen == 0) { return false; }
        ++seq_;
        return queuePacket(slot->buffer.data(), sealedLen, slot);
    }

    std::uint8_t fallback[moonwire::kMaxPlaintextSize + mooncrypto::ControlCipher::kOverhead];
    const std::size_t sealedLen = cipher_.seal(seq_, plaintext, len, fallback);
    if (sealedLen == 0) { return false; }
    ++seq_;
    return queuePacket(fallback, sealedLen, nullptr);
}

void MoonlightControlStream::encodeAndQueue(const OutboundCmd& cmd, bool& queuedAny) {
    std::uint8_t plaintext[moonwire::kMaxPlaintextSize];
    switch (cmd.kind) {
    case CmdKind::Multi: {
        const std::size_t len = moonwire::encodeControllerMulti(
            plaintext, cmd.controllerNumber, cmd.activeMask, cmd.flags, cmd.extraByte,
            cmd.rightTrigger, cmd.lx, cmd.ly, cmd.rx, cmd.ry);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::Arrival: {
        const std::size_t len = moonwire::encodeControllerArrival(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.extraByte, cmd.flags);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::Replug: {
        const std::size_t unplugLen = moonwire::encodeControllerMulti(
            plaintext, cmd.controllerNumber, cmd.activeMask, 0, 0, 0, 0, 0, 0, 0);
        if (sealAndQueue(plaintext, unplugLen)) { queuedAny = true; }
        const std::size_t arrivalLen = moonwire::encodeControllerArrival(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.extraByte, cmd.flags);
        if (sealAndQueue(plaintext, arrivalLen)) { queuedAny = true; }
        return;
    }
    case CmdKind::Motion: {
        const std::size_t len = moonwire::encodeControllerMotion(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.fx, cmd.fy, cmd.fz);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::Battery: {
        const std::size_t len = moonwire::encodeControllerBattery(plaintext, cmd.controllerNumber,
                                                                  cmd.subType, cmd.extraByte);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::Touch: {
        const std::size_t len = moonwire::encodeControllerTouch(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.flags, cmd.fx, cmd.fy, cmd.fz);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::Keyboard: {
        const std::size_t len = moonwire::encodeKeyboard(plaintext, cmd.extraByte != 0U,
                                                         cmd.activeMask, cmd.rightTrigger);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::MouseMoveAbs: {
        const std::size_t len =
            moonwire::encodeMouseMoveAbs(plaintext, cmd.lx, cmd.ly, cmd.rx, cmd.ry);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::MouseMoveRel: {
        const std::size_t len = moonwire::encodeMouseMoveRel(plaintext, cmd.lx, cmd.ly);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::MouseButton: {
        const std::size_t len =
            moonwire::encodeMouseButton(plaintext, cmd.extraByte != 0U, cmd.subType);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::MouseScroll: {
        const std::size_t len = moonwire::encodeMouseScroll(plaintext, cmd.lx);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::MouseHScroll: {
        const std::size_t len = moonwire::encodeMouseHScroll(plaintext, cmd.lx);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::Utf8Text: {
        const std::size_t len = moonwire::encodeUtf8Text(plaintext, cmd.text.data(), cmd.textLen);
        if (len > 0U && sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::RequestIdr: {
        const std::size_t len = moonwire::encodeRequestIdr(plaintext);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::InvalidateRefFrames: {
        const std::size_t len = moonwire::encodeInvalidateRefFrames(
            plaintext, static_cast<std::int64_t>(cmd.flags), static_cast<std::int64_t>(cmd.u32b));
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    case CmdKind::FrameFecStatus: {
        const std::size_t len = moonwire::encodeFrameFecStatus(
            plaintext, cmd.flags, static_cast<std::uint16_t>(cmd.lx),
            static_cast<std::uint16_t>(cmd.ly), static_cast<std::uint16_t>(cmd.rx), cmd.u16a,
            cmd.u16b, cmd.u16c, cmd.u16d, cmd.rightTrigger, cmd.subType, cmd.extraByte);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return;
    }
    }
}

void MoonlightControlStream::drainOutbound() {
    if (!linkUp()) { return; }
    bool queuedAny = false;
    OutboundCmd cmd;
    while (outbound_.pop(cmd)) { encodeAndQueue(cmd, queuedAny); }
    if (queuedAny) { flushLink(); }
}

void MoonlightControlStream::pingIfDue() {
    if (!linkUp()) { return; }
    const std::int64_t now = steadyNowMs();
    if (now - lastPingMs_ < kPingIntervalMs) { return; }
    lastPingMs_ = now;
    std::uint8_t plaintext[moonwire::kMaxPlaintextSize];
    const std::size_t len = moonwire::encodePeriodicPing(plaintext);
    if (sealAndQueue(plaintext, len)) { flushLink(); }
}

// A packet that will not open, or opens into an event this version does not model, is dropped: the
// host is entitled to send events a client need not understand.
void MoonlightControlStream::dispatchReceived(const std::uint8_t* data, std::size_t len) {
    if (data == nullptr || len == 0) { return; }
    std::uint8_t plaintext[256];
    const auto opened = cipher_.open(data, len, plaintext, sizeof(plaintext));
    if (!opened) { return; }
    const auto decoded = moonwire::decodeHostEvent(plaintext, *opened);
    if (decoded && eventHandler_) { eventHandler_(*decoded); }
}

void MoonlightControlStream::waitForWork(int socket, std::uint64_t seenSeq) {
    waiting_.store(true, std::memory_order_seq_cst);
    if (outboundSeq_.load(std::memory_order_seq_cst) != seenSeq || !outbound_.empty() ||
        stopRequested_.load(std::memory_order_seq_cst) ||
        !running_.load(std::memory_order_seq_cst)) {
        waiting_.store(false, std::memory_order_relaxed);
        return;
    }

    int timeoutMs = kServicePollMs;
    if (connected_.load(std::memory_order_relaxed) && !awaitingAck_) {
        const std::int64_t elapsed = steadyNowMs() - lastPingMs_;
        const std::int64_t remaining = std::max<std::int64_t>(1, kPingIntervalMs - elapsed);
        timeoutMs = static_cast<int>(std::min<std::int64_t>(remaining, kIdlePollMaxMs));
    }

    pollfd fds[4]{};
    fds[0].fd = socket;
    fds[0].events = POLLIN;
    nfds_t nfds = 1;
    nfds_t wakeIdx = 0;
    if (wakeFd_ >= 0) {
        wakeIdx = nfds;
        fds[nfds].fd = wakeFd_;
        fds[nfds].events = POLLIN;
        ++nfds;
    }
    const int d0 = discardFd0_.load(std::memory_order_acquire);
    if (d0 >= 0) {
        fds[nfds].fd = d0;
        fds[nfds].events = POLLIN;
        ++nfds;
    }
    const int d1 = discardFd1_.load(std::memory_order_acquire);
    if (d1 >= 0) {
        fds[nfds].fd = d1;
        fds[nfds].events = POLLIN;
        ++nfds;
    }

    thread::blockingRegion("enet.wait");
    const int ready = ::poll(fds, nfds, timeoutMs);
    waiting_.store(false, std::memory_order_relaxed);
    if (ready > 0) {
        if (wakeIdx > 0 && (static_cast<unsigned int>(fds[wakeIdx].revents) &
                            static_cast<unsigned int>(POLLIN)) != 0U) {
            drainWakeFd();
        }
        drainDiscardSockets();
    }
}

void MoonlightControlStream::serviceLoop(int socket) {
    const thread::ScopedThreadRole role(thread::ThreadRole::MoonlightRx);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::MoonlightRx); }

    bool announcedConnect = false;

    while (running_.load(std::memory_order_acquire)) {
        const std::uint64_t seenSeq = outboundSeq_.load(std::memory_order_seq_cst);
        drainOutbound();
        drainDiscardSockets();
        pingIfDue();

        if (link_->host == nullptr) { break; }

        bool linkDown = false;
        for (;;) {
            ENetEvent event{};
            int status = 0;
            {
                thread::blockingRegion("enet.service");
                status = enet_host_service(link_->host, &event, 0);
            }
            awaitingAck_ = link_->peer != nullptr && hasOutgoingCommands(link_->peer);
            if (status <= 0) { break; }

            switch (event.type) {
            case ENET_EVENT_TYPE_CONNECT:
                connected_.store(true, std::memory_order_release);
                if (!announcedConnect) {
                    announcedConnect = true;
                    notifyLink(true);
                }
                break;
            case ENET_EVENT_TYPE_DISCONNECT:
                connected_.store(false, std::memory_order_release);
                linkDown = true;
                break;
            case ENET_EVENT_TYPE_RECEIVE:
                dispatchReceived(event.packet->data, event.packet->dataLength);
                enet_packet_destroy(event.packet);
                break;
            case ENET_EVENT_TYPE_NONE:
            default:
                break;
            }
            if (linkDown || !running_.load(std::memory_order_acquire)) { break; }
            // Drain any outbound packets enqueued while handling inbound events.
            drainOutbound();
        }

        const bool connectTimedOut = !connected_.load(std::memory_order_relaxed) && !linkDown &&
                                     steadyNowMs() > connectDeadlineMs_;
        if (linkDown || connectTimedOut) {
            if (!stopRequested_.load(std::memory_order_seq_cst)) { notifyLink(false); }
            running_.store(false, std::memory_order_release);
            break;
        }
        if (!running_.load(std::memory_order_acquire)) { break; }

        waitForWork(socket, seenSeq);
    }

    // Teardown on MoonlightRx so ENet never crosses threads while active.
    drainOutbound();
    if (sendTerminationOnStop_.load(std::memory_order_acquire) && linkUp()) {
        std::uint8_t plaintext[moonwire::kMaxPlaintextSize];
        const std::size_t len = moonwire::encodeTermination(plaintext);
        if (sealAndQueue(plaintext, len)) { flushLink(); }
    }
    if (link_->peer != nullptr) {
        thread::blockingRegion("enet.teardown");
        enet_peer_disconnect_now(link_->peer, 0);
        link_->peer = nullptr;
    }
}

void MoonlightControlStream::sendControllerMulti(
    std::uint8_t controllerNumber, std::uint16_t activeMask, std::uint32_t buttonFlags,
    std::uint8_t leftTrigger, std::uint8_t rightTrigger, std::int16_t leftX, std::int16_t leftY,
    std::int16_t rightX, std::int16_t rightY) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Multi;
    cmd.controllerNumber = controllerNumber;
    cmd.activeMask = activeMask;
    cmd.flags = buttonFlags;
    cmd.extraByte = leftTrigger;
    cmd.rightTrigger = rightTrigger;
    cmd.lx = leftX;
    cmd.ly = leftY;
    cmd.rx = rightX;
    cmd.ry = rightY;
    enqueue(cmd);
}

void MoonlightControlStream::sendControllerArrival(std::uint8_t controllerNumber,
                                                   std::uint8_t controllerType,
                                                   std::uint8_t capabilities,
                                                   std::uint32_t supportedButtons) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Arrival;
    cmd.controllerNumber = controllerNumber;
    cmd.subType = controllerType;
    cmd.extraByte = capabilities;
    cmd.flags = supportedButtons;
    enqueue(cmd);
}

void MoonlightControlStream::sendControllerReplug(std::uint8_t controllerNumber,
                                                  std::uint16_t otherPadsMask,
                                                  std::uint8_t controllerType,
                                                  std::uint8_t capabilities,
                                                  std::uint32_t supportedButtons) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Replug;
    cmd.controllerNumber = controllerNumber;
    cmd.activeMask = otherPadsMask;
    cmd.subType = controllerType;
    cmd.extraByte = capabilities;
    cmd.flags = supportedButtons;
    enqueue(cmd);
}

void MoonlightControlStream::sendControllerMotion(std::uint8_t controllerNumber,
                                                  std::uint8_t motionType, float x, float y,
                                                  float z) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Motion;
    cmd.controllerNumber = controllerNumber;
    cmd.subType = motionType;
    cmd.fx = x;
    cmd.fy = y;
    cmd.fz = z;
    enqueue(cmd);
}

void MoonlightControlStream::sendControllerBattery(std::uint8_t controllerNumber,
                                                   std::uint8_t state, std::uint8_t percentage) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Battery;
    cmd.controllerNumber = controllerNumber;
    cmd.subType = state;
    cmd.extraByte = percentage;
    enqueue(cmd);
}

void MoonlightControlStream::sendControllerTouch(std::uint8_t controllerNumber,
                                                 std::uint8_t eventType, std::uint32_t pointerId,
                                                 float x, float y, float pressure) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Touch;
    cmd.controllerNumber = controllerNumber;
    cmd.subType = eventType;
    cmd.flags = pointerId;
    cmd.fx = x;
    cmd.fy = y;
    cmd.fz = pressure;
    enqueue(cmd);
}

void MoonlightControlStream::sendKeyboard(bool pressed, std::uint16_t winVk,
                                          std::uint8_t modifiers) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Keyboard;
    cmd.extraByte = pressed ? 1U : 0U;
    cmd.activeMask = winVk;
    cmd.rightTrigger = modifiers;
    enqueue(cmd);
}

void MoonlightControlStream::sendMouseMoveAbs(std::int16_t x, std::int16_t y, std::int16_t refWidth,
                                              std::int16_t refHeight) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseMoveAbs;
    cmd.lx = x;
    cmd.ly = y;
    cmd.rx = refWidth;
    cmd.ry = refHeight;
    enqueue(cmd);
}

void MoonlightControlStream::sendMouseMoveRel(std::int16_t dx, std::int16_t dy) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseMoveRel;
    cmd.lx = dx;
    cmd.ly = dy;
    enqueue(cmd);
}

void MoonlightControlStream::sendMouseButton(bool pressed, std::uint8_t button) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseButton;
    cmd.extraByte = pressed ? 1U : 0U;
    cmd.subType = button;
    enqueue(cmd);
}

void MoonlightControlStream::sendMouseScroll(std::int16_t amount) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseScroll;
    cmd.lx = amount;
    enqueue(cmd);
}

void MoonlightControlStream::sendMouseHScroll(std::int16_t amount) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseHScroll;
    cmd.lx = amount;
    enqueue(cmd);
}

void MoonlightControlStream::sendUtf8Text(const char* utf8, std::size_t utf8Len) {
    if (utf8 == nullptr || utf8Len == 0U) { return; }
    OutboundCmd cmd;
    cmd.kind = CmdKind::Utf8Text;
    const std::size_t clamped = std::min(utf8Len, moonwire::kUtf8TextMaxBytes);
    cmd.textLen = static_cast<std::uint8_t>(clamped);
    std::memcpy(cmd.text.data(), utf8, clamped);
    enqueue(cmd);
}

void MoonlightControlStream::sendRequestIdr() {
    OutboundCmd cmd;
    cmd.kind = CmdKind::RequestIdr;
    enqueue(cmd);
}

void MoonlightControlStream::sendInvalidateRefFrames(std::int64_t firstFrame,
                                                     std::int64_t lastFrame) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::InvalidateRefFrames;
    cmd.flags = static_cast<std::uint32_t>(firstFrame);
    cmd.u32b = static_cast<std::uint32_t>(lastFrame);
    enqueue(cmd);
}

void MoonlightControlStream::sendFrameFecStatus(
    std::uint32_t frameIndex, std::uint16_t highestRcvdSeq, std::uint16_t nextContiguousSeq,
    std::uint16_t missingBeforeHighest, std::uint16_t totalData, std::uint16_t totalParity,
    std::uint16_t receivedData, std::uint16_t receivedParity, std::uint8_t fecPct,
    std::uint8_t blockIdx, std::uint8_t blockCount) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::FrameFecStatus;
    cmd.flags = frameIndex;
    cmd.lx = static_cast<std::int16_t>(highestRcvdSeq);
    cmd.ly = static_cast<std::int16_t>(nextContiguousSeq);
    cmd.rx = static_cast<std::int16_t>(missingBeforeHighest);
    cmd.u16a = totalData;
    cmd.u16b = totalParity;
    cmd.u16c = receivedData;
    cmd.u16d = receivedParity;
    cmd.rightTrigger = fecPct;
    cmd.subType = blockIdx;
    cmd.extraByte = blockCount;
    enqueue(cmd);
}

} // namespace dish::source::moon
