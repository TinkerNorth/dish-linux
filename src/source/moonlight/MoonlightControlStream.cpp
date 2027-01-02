// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightControlStream.h"

#include "architecture/TrackedMutex.h"
#include "core/thread/FixedSlabPool.h"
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
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <utility>

namespace dish::source::moon {
namespace {

constexpr std::size_t kEnetSlabBlockBytes = 128U;
constexpr std::size_t kEnetSlabCapacity = 2048U;
using EnetSlabPool = thread::FixedSlabPool<kEnetSlabBlockBytes, kEnetSlabCapacity>;

// Every hot-path ENet control struct fits inside one 128-byte slab block so
// direct sends and receives never touch the system heap in steady state.
static_assert(sizeof(ENetPacket) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetOutgoingCommand) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetIncomingCommand) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetAcknowledgement) <= EnetSlabPool::kBlockSize);
static_assert(sizeof(ENetChannel) <= EnetSlabPool::kBlockSize);

// Process-wide pool demanded by C libenet's context-free ENetCallbacks API
// (enet_initialize_with_callbacks carries no userData pointer). Must stay
// trivially destructible so process exit never tears down backing storage
// while ENet callbacks remain registered.
static_assert(std::is_trivially_destructible_v<EnetSlabPool>);

EnetSlabPool& enetSlabPool() noexcept {
    static EnetSlabPool pool;
    return pool;
}

void* enetSlabMalloc(std::size_t size) noexcept { return enetSlabPool().allocate(size); }

void enetSlabFree(void* ptr) noexcept { enetSlabPool().deallocate(ptr); }

void enetNoMemory() noexcept { std::abort(); }

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

constexpr std::int64_t kPingIntervalMs = 500;
constexpr std::int64_t kConnectTimeoutMs = 5000;
constexpr std::int64_t kTerminationAckTimeoutMs = 200;
constexpr std::uint8_t kChannel = 0;
constexpr std::size_t kChannelCount = 1;
constexpr int kServicePollMs = 2;
constexpr int kIdlePollMaxMs = 50;
constexpr std::size_t kDiscardBatch = 32;
constexpr std::size_t kMaxReceivedPacketBytes = 320U;
constexpr std::size_t kMaxPendingRx = 16U;

struct PendingRxPacket {
    std::array<std::uint8_t, kMaxReceivedPacketBytes> data{};
    std::size_t len = 0U;
};

struct ServiceStepResult {
    bool justConnected = false;
    bool linkDown = false;
    bool awaitingAck = false;
    bool moreServiceWork = false;
    std::size_t rxCount = 0U;
    std::array<PendingRxPacket, kMaxPendingRx> rxPackets{};
};

// ENet 1.3.18's enet_peer_has_outgoing_commands, which the 1.3.17 fork vendored here predates: a
// reliable command queued, or sent and not yet acknowledged.
bool hasOutgoingCommands(const ENetPeer* peer) noexcept {
    return !enet_list_empty(&peer->outgoingCommands) ||
           !enet_list_empty(&peer->sentReliableCommands);
}

} // namespace

bool ensureEnetInitialized() {
    static std::once_flag once;
    static bool initialized = false;
    std::call_once(once, [] {
        // Construct the pool before registering callbacks so its storage is live first.
        enetSlabPool().resetFallbackCount();
        ENetCallbacks callbacks{};
        callbacks.malloc = &enetSlabMalloc;
        callbacks.free = &enetSlabFree;
        callbacks.no_memory = &enetNoMemory;
        const ENetVersion enetVersion = (static_cast<ENetVersion>(ENET_VERSION_MAJOR) << 16U) |
                                        (static_cast<ENetVersion>(ENET_VERSION_MINOR) << 8U) |
                                        static_cast<ENetVersion>(ENET_VERSION_PATCH);
        initialized = enet_initialize_with_callbacks(enetVersion, &callbacks) == 0;
    });
    return initialized;
}

std::uint64_t enetSlabFallbackAllocations() noexcept {
    return enetSlabPool().fallbackAllocations();
}

std::size_t enetSlabInUse() noexcept { return enetSlabPool().inUse(); }

// Guarded by outbound_'s turn while live; see the header for why ENet types
// stay out of it.
struct MoonlightControlStream::Link {
    ENetHost* host = nullptr;
    ENetPeer* peer = nullptr;
};

MoonlightControlStream::MoonlightControlStream(const PriorityRequester* priority)
    : priority_(priority), link_(std::make_unique<Link>()),
      wakeFd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {
    if (!ensureEnetInitialized()) { return; }
}

MoonlightControlStream::~MoonlightControlStream() {
    stop(false);
    if (wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

template <typename Change> void MoonlightControlStream::betweenCommands(Change&& change) {
    bool queuedAny = false;
    const bool drained = outbound_->alone(
        std::forward<Change>(change), kMostPerCall,
        [this, &queuedAny](const QueuedCmd& item) noexcept -> std::size_t {
            return encodeAndQueue(item, queuedAny);
        },
        [this, &queuedAny]() noexcept {
            if (queuedAny) {
                flushLink();
                queuedAny = false;
            }
        });
    if (!drained) { signalWake(); }
}

bool MoonlightControlStream::start(const std::string& hostAddress, std::uint16_t port,
                                   std::uint32_t connectData,
                                   const std::array<std::uint8_t, 16>& rikey) {
    stop(false);
    if (!ensureEnetInitialized()) { return false; }

    ENetAddress address{};
    if (enet_address_set_host(&address, hostAddress.c_str()) != 0) { return false; }
    enet_address_set_port(&address, port);

    int socket = -1;
    bool started = false;
    betweenCommands([&](OutboundRing& ring) {
        discardAllThatIsIn(ring);
        if (!cipher_.setKey(rikey)) {
            cipher_.clearKey();
            return;
        }
        seq_ = 0U;
        for (auto& slot : slots_) { slot.inUse = false; }
        nextSlot_ = 0U;

        link_->host = enet_host_create(address.address.ss_family, nullptr, 1, kChannelCount, 0, 0);
        if (link_->host == nullptr) {
            cipher_.clearKey();
            return;
        }
        link_->peer = enet_host_connect(link_->host, &address, kChannelCount, connectData);
        if (link_->peer == nullptr) {
            enet_host_destroy(link_->host);
            link_->host = nullptr;
            cipher_.clearKey();
            return;
        }
        socket = link_->host->socket;
        lastPingMs_ = steadyNowMs();
        connectDeadlineMs_ = lastPingMs_ + kConnectTimeoutMs;

        const std::uint32_t next = nextSession_;
        ++nextSession_;
        if (nextSession_ == 0U) { nextSession_ = 1U; }
        session_.store(next, std::memory_order_release);
        started = true;
    });
    if (!started) { return false; }

    drainWakeFd();
    stopRequested_.store(false, std::memory_order_release);
    connected_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    // The socket stays open until stop() destroys the host, after joining this thread.
    thread_ = std::thread(&MoonlightControlStream::serviceLoop, this, socket);
    return true;
}

void MoonlightControlStream::stop(bool sendTermination) {
    connected_.store(false, std::memory_order_release);
    stopRequested_.store(true, std::memory_order_release);
    running_.store(false, std::memory_order_release);
    signalWake();

    betweenCommands([this, sendTermination](OutboundRing& ring) {
        connected_.store(false, std::memory_order_release);
        drainAllInRing(ring);
        if (sendTermination && canSendOnLink()) {
            std::uint8_t plaintext[moonwire::kMaxPlaintextSize];
            const std::size_t len = moonwire::encodeTermination(plaintext);
            if (sealAndQueue(plaintext, len)) {
                flushLink();
                // Wait briefly for the peer to acknowledge queued reliable packets and
                // TERMINATION before sending an unsequenced DISCONNECT, which otherwise causes
                // ENet on the peer to reset its receive queue if read in the same poll batch.
                const std::int64_t ackDeadline = steadyNowMs() + kTerminationAckTimeoutMs;
                thread::blockingRegion("enet.teardown");
                while (link_->host != nullptr && link_->peer != nullptr &&
                       hasOutgoingCommands(link_->peer)) {
                    const std::int64_t remaining = ackDeadline - steadyNowMs();
                    if (remaining <= 0) { break; }
                    pollfd pfd{};
                    pfd.fd = link_->host->socket;
                    pfd.events = POLLIN;
                    const int waitMs = static_cast<int>(std::min<std::int64_t>(remaining, 5));
                    const int ready = ::poll(&pfd, 1, waitMs);
                    if (ready < 0 && errno != EINTR) { break; }
                    ENetEvent ev{};
                    while (enet_host_service(link_->host, &ev, 0) > 0) {
                        if (ev.type == ENET_EVENT_TYPE_RECEIVE && ev.packet != nullptr) {
                            enet_packet_destroy(ev.packet);
                        }
                    }
                }
            }
        }
        if (link_->peer != nullptr) {
            thread::blockingRegion("enet.teardown");
            enet_peer_disconnect_now(link_->peer, 0);
            link_->peer = nullptr;
        }
        session_.store(0U, std::memory_order_release);
        discardAllThatIsIn(ring);
    });

    signalWake();
    if (thread_.joinable()) { thread_.join(); }

    betweenCommands([this](OutboundRing& ring) {
        discardAllThatIsIn(ring);
        if (link_->host != nullptr) {
            thread::blockingRegion("enet.teardown");
            enet_host_destroy(link_->host);
            link_->host = nullptr;
        }
        link_->peer = nullptr;
        for (auto& slot : slots_) { slot.inUse = false; }
        nextSlot_ = 0U;
        seq_ = 0U;
        cipher_.clearKey();
    });
    drainWakeFd();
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
    for (std::size_t i = 0U; i < kDiscardBatch; ++i) {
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

bool MoonlightControlStream::leaveWithSession(std::uint32_t session,
                                              const OutboundCmd& cmd) noexcept {
    return outbound_->leave([session, &cmd](QueuedCmd& slot) noexcept {
        slot.session = session;
        slot.cmd = cmd;
    });
}

void MoonlightControlStream::enqueueDirect(const OutboundCmd& cmd) noexcept {
    const std::uint32_t session = session_.load(std::memory_order_acquire);
    if (session == 0U || !connected_.load(std::memory_order_acquire)) { return; }
    if (!leaveWithSession(session, cmd)) { return; }
    if (!takeOutboundTurn()) { signalWake(); }
}

void MoonlightControlStream::enqueueDeferred(const OutboundCmd& cmd) noexcept {
    const std::uint32_t session = session_.load(std::memory_order_acquire);
    if (session == 0U || !connected_.load(std::memory_order_acquire)) { return; }
    if (!leaveWithSession(session, cmd)) { return; }
    signalWake();
}

bool MoonlightControlStream::takeOutboundTurn() noexcept {
    bool queuedAny = false;
    return outbound_->takeTurn(
        kMostPerCall,
        [this, &queuedAny](const QueuedCmd& item) noexcept -> std::size_t {
            return encodeAndQueue(item, queuedAny);
        },
        [this, &queuedAny]() noexcept {
            if (queuedAny) {
                flushLink();
                queuedAny = false;
            }
        });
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

bool MoonlightControlStream::canSendOnLink() const noexcept {
    return link_->host != nullptr && link_->peer != nullptr &&
           link_->peer->state == ENET_PEER_STATE_CONNECTED && cipher_.hasKey();
}

void MoonlightControlStream::flushLink() noexcept {
    if (flushHook_ != nullptr) { flushHook_(flushHookCtx_); }
    if (link_->host == nullptr) { return; }
    enet_host_flush(link_->host);
}

bool MoonlightControlStream::queuePacket(const std::uint8_t* sealed, std::size_t sealedLen,
                                         Slot* slot) noexcept {
    ENetPacket* packet = nullptr;
    if (slot != nullptr) {
        packet = enet_packet_create(nullptr, 0,
                                    static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE) |
                                        static_cast<enet_uint32>(ENET_PACKET_FLAG_NO_ALLOCATE));
        if (packet != nullptr) {
            packet->data = slot->buffer.data();
            packet->dataLength = sealedLen;
            packet->userData = slot;
            // Every ENet call (including ACK freeCallback inside enet_host_service
            // and disconnect/destroy teardown) executes under outbound_'s turn, so
            // slot->inUse is strictly serialized across all threads.
            packet->freeCallback = [](ENetPacket* freed) {
                auto* released = static_cast<Slot*>(freed->userData);
                if (released != nullptr) { released->inUse = false; }
            };
            slot->inUse = true;
        }
    } else {
        // Ring exhausted (deep unacked backlog): fall back to a copying send
        // served by the 128-byte ENet slab pool rather than dropping input.
        packet = enet_packet_create(sealed, sealedLen,
                                    static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE));
    }
    if (packet == nullptr) { return false; }
    if (enet_peer_send(link_->peer, kChannel, packet) < 0) {
        enet_packet_destroy(packet);
        return false;
    }
    return true;
}

bool MoonlightControlStream::sealAndQueue(const std::uint8_t* plaintext, std::size_t len) noexcept {
    if (!canSendOnLink()) { return false; }
    Slot* slot = nullptr;
    for (std::size_t i = 0U; i < kSlotCount; ++i) {
        Slot& candidate = slots_[(nextSlot_ + i) % kSlotCount];
        if (!candidate.inUse) {
            slot = &candidate;
            nextSlot_ = ((nextSlot_ + i) % kSlotCount) + 1U;
            break;
        }
    }

    if (slot != nullptr) {
        const std::size_t sealedLen = cipher_.seal(seq_, plaintext, len, slot->buffer.data());
        if (sealedLen == 0U) { return false; }
        ++seq_;
        return queuePacket(slot->buffer.data(), sealedLen, slot);
    }

    std::uint8_t fallback[moonwire::kMaxPlaintextSize + mooncrypto::ControlCipher::kOverhead];
    const std::size_t sealedLen = cipher_.seal(seq_, plaintext, len, fallback);
    if (sealedLen == 0U) { return false; }
    ++seq_;
    return queuePacket(fallback, sealedLen, nullptr);
}

std::size_t MoonlightControlStream::encodeAndQueue(const QueuedCmd& item,
                                                   bool& queuedAny) noexcept {
    const std::uint32_t current = session_.load(std::memory_order_relaxed);
    if (current == 0U || item.session != current || !canSendOnLink()) { return 1U; }

    const OutboundCmd& cmd = item.cmd;
    std::uint8_t plaintext[moonwire::kMaxPlaintextSize];
    switch (cmd.kind) {
    case CmdKind::Multi: {
        const std::size_t len = moonwire::encodeControllerMulti(
            plaintext, cmd.controllerNumber, cmd.activeMask, cmd.flags, cmd.extraByte,
            cmd.rightTrigger, cmd.lx, cmd.ly, cmd.rx, cmd.ry);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::Arrival: {
        const std::size_t len = moonwire::encodeControllerArrival(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.extraByte, cmd.flags);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::Replug: {
        const std::size_t unplugLen = moonwire::encodeControllerMulti(
            plaintext, cmd.controllerNumber, cmd.activeMask, 0, 0, 0, 0, 0, 0, 0);
        if (sealAndQueue(plaintext, unplugLen)) { queuedAny = true; }
        const std::size_t arrivalLen = moonwire::encodeControllerArrival(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.extraByte, cmd.flags);
        if (sealAndQueue(plaintext, arrivalLen)) { queuedAny = true; }
        return 2U;
    }
    case CmdKind::Motion: {
        const std::size_t len = moonwire::encodeControllerMotion(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.fx, cmd.fy, cmd.fz);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::Battery: {
        const std::size_t len = moonwire::encodeControllerBattery(plaintext, cmd.controllerNumber,
                                                                  cmd.subType, cmd.extraByte);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::Touch: {
        const std::size_t len = moonwire::encodeControllerTouch(
            plaintext, cmd.controllerNumber, cmd.subType, cmd.flags, cmd.fx, cmd.fy, cmd.fz);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::Keyboard: {
        const std::size_t len = moonwire::encodeKeyboard(plaintext, cmd.extraByte != 0U,
                                                         cmd.activeMask, cmd.rightTrigger);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::MouseMoveAbs: {
        const std::size_t len =
            moonwire::encodeMouseMoveAbs(plaintext, cmd.lx, cmd.ly, cmd.rx, cmd.ry);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::MouseMoveRel: {
        const std::size_t len = moonwire::encodeMouseMoveRel(plaintext, cmd.lx, cmd.ly);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::MouseButton: {
        const std::size_t len =
            moonwire::encodeMouseButton(plaintext, cmd.extraByte != 0U, cmd.subType);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::MouseScroll: {
        const std::size_t len = moonwire::encodeMouseScroll(plaintext, cmd.lx);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::MouseHScroll: {
        const std::size_t len = moonwire::encodeMouseHScroll(plaintext, cmd.lx);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::Utf8Text: {
        const std::size_t len = moonwire::encodeUtf8Text(plaintext, cmd.text.data(), cmd.textLen);
        if (len > 0U && sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::RequestIdr: {
        const std::size_t len = moonwire::encodeRequestIdr(plaintext);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::InvalidateRefFrames: {
        const std::size_t len = moonwire::encodeInvalidateRefFrames(
            plaintext, static_cast<std::int64_t>(cmd.flags), static_cast<std::int64_t>(cmd.u32b));
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    case CmdKind::FrameFecStatus: {
        const std::size_t len = moonwire::encodeFrameFecStatus(
            plaintext, cmd.flags, static_cast<std::uint16_t>(cmd.lx),
            static_cast<std::uint16_t>(cmd.ly), static_cast<std::uint16_t>(cmd.rx), cmd.u16a,
            cmd.u16b, cmd.u16c, cmd.u16d, cmd.rightTrigger, cmd.subType, cmd.extraByte);
        if (sealAndQueue(plaintext, len)) { queuedAny = true; }
        return 1U;
    }
    }
    return 1U;
}

void MoonlightControlStream::drainAllInRing(OutboundRing& ring) noexcept {
    bool queuedAny = false;
    std::size_t drained = 0U;
    const auto sendOne = [this, &queuedAny, &drained](const QueuedCmd& item) noexcept {
        drained += encodeAndQueue(item, queuedAny);
    };
    for (std::size_t n = 0U; n < kOutboundQueueCapacity && ring.consume(sendOne); ++n) {}
    if (queuedAny && drained > 0U) { flushLink(); }
}

void MoonlightControlStream::discardAllThatIsIn(OutboundRing& ring) noexcept {
    for (std::size_t n = 0U;
         n < kOutboundQueueCapacity && ring.consume([](const QueuedCmd&) noexcept {}); ++n) {}
}

void MoonlightControlStream::pingIfDue() noexcept {
    if (!canSendOnLink()) { return; }
    const std::int64_t now = steadyNowMs();
    if (now - lastPingMs_ < kPingIntervalMs) { return; }
    lastPingMs_ = now;
    std::uint8_t plaintext[moonwire::kMaxPlaintextSize];
    const std::size_t len = moonwire::encodePeriodicPing(plaintext);
    if (sealAndQueue(plaintext, len)) { flushLink(); }
}

// Runs strictly outside outbound_'s turn on MoonlightRx (uses ControlCipher's
// dedicated inbound decCtx_). A packet that will not open, or opens into an
// event this version does not model, is dropped: the host is entitled to send
// events a client need not understand.
void MoonlightControlStream::dispatchReceived(const std::uint8_t* data, std::size_t len) {
    if (data == nullptr || len == 0U) { return; }
    std::uint8_t plaintext[kMaxReceivedPacketBytes];
    const auto opened = cipher_.open(data, len, plaintext, sizeof(plaintext));
    if (!opened) { return; }
    const auto decoded = moonwire::decodeHostEvent(plaintext, *opened);
    if (decoded && eventHandler_) { eventHandler_(*decoded); }
}

void MoonlightControlStream::waitForWork(int socket, bool awaitingAck) const noexcept {
    int timeoutMs = kServicePollMs;
    if (connected_.load(std::memory_order_acquire) && !awaitingAck) {
        const std::int64_t elapsed = steadyNowMs() - lastPingMs_;
        const std::int64_t remaining = std::max<std::int64_t>(1, kPingIntervalMs - elapsed);
        timeoutMs = static_cast<int>(std::min<std::int64_t>(remaining, kIdlePollMaxMs));
    }

    pollfd fds[4]{};
    fds[0].fd = socket;
    fds[0].events = POLLIN;
    nfds_t nfds = 1;
    if (wakeFd_ >= 0) {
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
    if (ready > 0) { drainDiscardSockets(); }
}

void MoonlightControlStream::serviceLoop(int socket) {
    const thread::ScopedThreadRole role(thread::ThreadRole::MoonlightRx);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::MoonlightRx); }

    bool announcedConnect = false;

    while (running_.load(std::memory_order_acquire)) {
        // Drain wakeFd_ BEFORE taking the turn: any overflow/deferred/stop
        // write(wakeFd_) that arrives after this point leaves wakeFd_ POLLIN
        // so poll() returns immediately on this iteration with zero lost wakes.
        drainWakeFd();
        drainDiscardSockets();
        if (!running_.load(std::memory_order_acquire)) { break; }

        ServiceStepResult step{};
        bool queuedInTurn = false;
        bool flushedInTurn = false;
        const bool outboundDrained = outbound_->alone(
            [&](OutboundRing& ring) {
                if (!running_.load(std::memory_order_acquire) || link_->host == nullptr) { return; }
                pingIfDue();
                for (;;) {
                    if (step.rxCount >= kMaxPendingRx) {
                        step.moreServiceWork = true;
                        break;
                    }
                    ENetEvent event{};
                    const int status = enet_host_service(link_->host, &event, 0);
                    if (status <= 0) { break; }
                    switch (event.type) {
                    case ENET_EVENT_TYPE_CONNECT:
                        if (running_.load(std::memory_order_acquire) &&
                            !stopRequested_.load(std::memory_order_acquire)) {
                            connected_.store(true, std::memory_order_release);
                            if (!announcedConnect) {
                                announcedConnect = true;
                                step.justConnected = true;
                            }
                        }
                        break;
                    case ENET_EVENT_TYPE_DISCONNECT:
                        connected_.store(false, std::memory_order_release);
                        session_.store(0U, std::memory_order_release);
                        discardAllThatIsIn(ring);
                        step.linkDown = true;
                        break;
                    case ENET_EVENT_TYPE_RECEIVE:
                        if (event.packet != nullptr) {
                            if (event.packet->data != nullptr && event.packet->dataLength > 0U &&
                                event.packet->dataLength <= kMaxReceivedPacketBytes) {
                                auto& dst = step.rxPackets[step.rxCount++];
                                std::memcpy(dst.data.data(), event.packet->data,
                                            event.packet->dataLength);
                                dst.len = event.packet->dataLength;
                            }
                            enet_packet_destroy(event.packet);
                        }
                        break;
                    case ENET_EVENT_TYPE_NONE:
                    default:
                        break;
                    }
                    if (step.linkDown || !running_.load(std::memory_order_acquire)) { break; }
                }
                step.awaitingAck = link_->peer != nullptr && hasOutgoingCommands(link_->peer);
            },
            kMostPerCall,
            [this, &queuedInTurn](const QueuedCmd& item) noexcept -> std::size_t {
                return encodeAndQueue(item, queuedInTurn);
            },
            [this, &queuedInTurn, &flushedInTurn]() noexcept {
                if (queuedInTurn) {
                    flushLink();
                    queuedInTurn = false;
                    flushedInTurn = true;
                }
            });

        // Inbound decryption and user callbacks run strictly outside the turn.
        if (step.justConnected && !stopRequested_.load(std::memory_order_acquire)) {
            notifyLink(true);
        }
        for (std::size_t i = 0U; i < step.rxCount; ++i) {
            if (!running_.load(std::memory_order_acquire)) { break; }
            dispatchReceived(step.rxPackets[i].data.data(), step.rxPackets[i].len);
        }

        const bool connectTimedOut = !connected_.load(std::memory_order_acquire) &&
                                     !step.linkDown && steadyNowMs() > connectDeadlineMs_;
        if (step.linkDown || connectTimedOut) {
            if (!stopRequested_.load(std::memory_order_acquire)) { notifyLink(false); }
            running_.store(false, std::memory_order_release);
            break;
        }
        if (!running_.load(std::memory_order_acquire)) { break; }

        if (!outboundDrained || step.moreServiceWork) { continue; }

        waitForWork(socket, step.awaitingAck || flushedInTurn);
    }

    // Disconnect peer on spontaneous link drop / connect timeout only; when
    // stop() requested shutdown, stop() owns the final ring drain, optional
    // TERMINATION send, and peer disconnect under the turn.
    if (!stopRequested_.load(std::memory_order_acquire)) {
        betweenCommands([this](OutboundRing& ring) {
            if (stopRequested_.load(std::memory_order_acquire)) { return; }
            connected_.store(false, std::memory_order_release);
            session_.store(0U, std::memory_order_release);
            discardAllThatIsIn(ring);
            if (link_->peer != nullptr) {
                thread::blockingRegion("enet.teardown");
                enet_peer_disconnect_now(link_->peer, 0);
                link_->peer = nullptr;
            }
        });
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
    enqueueDirect(cmd);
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
    enqueueDeferred(cmd);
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
    enqueueDeferred(cmd);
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
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendControllerBattery(std::uint8_t controllerNumber,
                                                   std::uint8_t state, std::uint8_t percentage) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Battery;
    cmd.controllerNumber = controllerNumber;
    cmd.subType = state;
    cmd.extraByte = percentage;
    enqueueDeferred(cmd);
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
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendKeyboard(bool pressed, std::uint16_t winVk,
                                          std::uint8_t modifiers) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::Keyboard;
    cmd.extraByte = pressed ? 1U : 0U;
    cmd.activeMask = winVk;
    cmd.rightTrigger = modifiers;
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendMouseMoveAbs(std::int16_t x, std::int16_t y, std::int16_t refWidth,
                                              std::int16_t refHeight) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseMoveAbs;
    cmd.lx = x;
    cmd.ly = y;
    cmd.rx = refWidth;
    cmd.ry = refHeight;
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendMouseMoveRel(std::int16_t dx, std::int16_t dy) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseMoveRel;
    cmd.lx = dx;
    cmd.ly = dy;
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendMouseButton(bool pressed, std::uint8_t button) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseButton;
    cmd.extraByte = pressed ? 1U : 0U;
    cmd.subType = button;
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendMouseScroll(std::int16_t amount) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseScroll;
    cmd.lx = amount;
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendMouseHScroll(std::int16_t amount) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::MouseHScroll;
    cmd.lx = amount;
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendUtf8Text(const char* utf8, std::size_t utf8Len) {
    if (utf8 == nullptr || utf8Len == 0U) { return; }
    OutboundCmd cmd;
    cmd.kind = CmdKind::Utf8Text;
    const std::size_t clamped = std::min(utf8Len, moonwire::kUtf8TextMaxBytes);
    cmd.textLen = static_cast<std::uint8_t>(clamped);
    std::memcpy(cmd.text.data(), utf8, clamped);
    enqueueDirect(cmd);
}

void MoonlightControlStream::sendRequestIdr() {
    OutboundCmd cmd;
    cmd.kind = CmdKind::RequestIdr;
    enqueueDeferred(cmd);
}

void MoonlightControlStream::sendInvalidateRefFrames(std::int64_t firstFrame,
                                                     std::int64_t lastFrame) {
    OutboundCmd cmd;
    cmd.kind = CmdKind::InvalidateRefFrames;
    cmd.flags = static_cast<std::uint32_t>(firstFrame);
    cmd.u32b = static_cast<std::uint32_t>(lastFrame);
    enqueueDeferred(cmd);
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
    enqueueDeferred(cmd);
}

} // namespace dish::source::moon
