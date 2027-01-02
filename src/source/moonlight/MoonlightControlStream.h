// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight control-stream link: an ENet client connection carrying
// AES-GCM-sealed control messages both ways.
//
// Hot path: TurnQueue's turn token guards the bidirectional ENet engine
// (ENetHost, ENetPeer, seal cipher context, sequence counter, and preallocated
// NO_ALLOCATE slots) with zero locks, zero heap allocations (via a lock-free
// slab allocator installed on ENetCallbacks), and zero waiting:
//   - Elevated input threads (SdlInput, UsbReader) leave a command in the
//     bounded MPSC ring and call takeTurn(kMostPerCall). When the turn is free
//     they seal, queue, and issue one enet_host_flush() on the calling thread
//     without waking MoonlightRx; when another thread holds the turn they
//     return immediately with zero syscalls and the holder drains their item.
//   - Cold / low-priority callers (battery, arrival, replug, IDR/FEC control)
//     defer via leave() + wakeFd_ without taking the turn ahead of input.
//   - MoonlightRx sleeps in poll() strictly outside the turn, takes the turn
//     via alone() to pump enet_host_service(..., 0) and drain outbound items,
//     and runs inbound decryption (dedicated decCtx_) plus eventHandler_ /
//     linkHandler_ strictly outside the turn.

#pragma once

#include "core/moonlight/MoonlightControlCipher.h"
#include "core/moonlight/MoonlightWire.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/TurnQueue.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace dish::source {
class PriorityRequester;
}

namespace dish::source::moon {

// Process-wide ENet initialization with the lock-free hot-path slab allocator
// callbacks installed via std::call_once. Safe to call from any thread before
// creating an ENetHost (including test fixtures).
bool ensureEnetInitialized();

// Diagnostic counters for the process-wide ENet slab allocator (used by zero-
// allocation law tests to prove zero fallback mallocs on the hot path).
std::uint64_t enetSlabFallbackAllocations() noexcept;
std::size_t enetSlabInUse() noexcept;

class MoonlightControlStream {
  public:
    // Maximum weighted commands drained by one calling thread per turn before
    // handing the remainder off to MoonlightRx via wakeFd_.
    static constexpr std::size_t kMostPerCall = 8U;

    // Both handlers run on the service thread outside the turn; marshal in the owner.
    using EventHandler = std::function<void(const moonwire::HostEvent&)>;
    // true once the ENet connect completes; false when the link is lost (a
    // failed connect, a disconnect event, or a service error).
    using LinkHandler = std::function<void(bool connected)>;

    explicit MoonlightControlStream(const PriorityRequester* priority = nullptr);
    ~MoonlightControlStream();

    MoonlightControlStream(const MoonlightControlStream&) = delete;
    MoonlightControlStream& operator=(const MoonlightControlStream&) = delete;
    MoonlightControlStream(MoonlightControlStream&&) = delete;
    MoonlightControlStream& operator=(MoonlightControlStream&&) = delete;

    // Install before start(); not thread-safe against a running stream.
    void setEventHandler(EventHandler handler) { eventHandler_ = std::move(handler); }
    void setLinkHandler(LinkHandler handler) { linkHandler_ = std::move(handler); }

    // Dials `hostAddress:port`, passing `connectData` (the RTSP SETUP
    // X-SS-Connect-Data) in the connect packet, keyed with the launch rikey.
    // False when ENet setup fails outright; connect success/failure is then
    // reported through the link handler.
    bool start(const std::string& hostAddress, std::uint16_t port, std::uint32_t connectData,
               const std::array<std::uint8_t, 16>& rikey);

    // Graceful teardown: drains queued items, optionally sends TERMINATION,
    // disconnects, joins MoonlightRx, destroys ENetHost, and wipes cipher keys.
    // Idempotent.
    void stop(bool sendTermination);

    // Optional non-blocking UDP sockets (RTP video/audio hole-punch sockets) to
    // drain and discard on MoonlightRx instead of waking the Qt GUI thread.
    // Call stop() before closing fds passed here.
    void setDiscardSockets(int fd0, int fd1) noexcept;

    bool isConnected() const noexcept { return connected_.load(std::memory_order_acquire); }

    // ── Hot input senders (direct via TurnQueue; zero wait, zero alloc) ─────
    void sendControllerMulti(std::uint8_t controllerNumber, std::uint16_t activeMask,
                             std::uint32_t buttonFlags, std::uint8_t leftTrigger,
                             std::uint8_t rightTrigger, std::int16_t leftX, std::int16_t leftY,
                             std::int16_t rightX, std::int16_t rightY);
    void sendControllerMotion(std::uint8_t controllerNumber, std::uint8_t motionType, float x,
                              float y, float z);
    // One CONTROLLER_TOUCH event. Already diffed by the caller: the wire wants
    // transitions, not the pad's full-state frame.
    void sendControllerTouch(std::uint8_t controllerNumber, std::uint8_t eventType,
                             std::uint32_t pointerId, float x, float y, float pressure);
    void sendKeyboard(bool pressed, std::uint16_t winVk, std::uint8_t modifiers);
    void sendMouseMoveAbs(std::int16_t x, std::int16_t y, std::int16_t refWidth,
                          std::int16_t refHeight);
    void sendMouseMoveRel(std::int16_t dx, std::int16_t dy);
    void sendMouseButton(bool pressed, std::uint8_t button);
    void sendMouseScroll(std::int16_t amount);
    void sendMouseHScroll(std::int16_t amount);
    void sendUtf8Text(const char* utf8, std::size_t utf8Len);

    // ── Cold / control senders (deferred to MoonlightRx; never steal turn) ──
    void sendControllerArrival(std::uint8_t controllerNumber, std::uint8_t controllerType,
                               std::uint8_t capabilities, std::uint32_t supportedButtons);
    // The CONTROLLER_MULTI that names `controllerNumber` with its bit cleared (the unplug), then
    // the arrival that plugs it back in as another pad. Processed atomically as one command inside
    // a single turn step (weight 2) so nothing can be sealed between them.
    void sendControllerReplug(std::uint8_t controllerNumber, std::uint16_t otherPadsMask,
                              std::uint8_t controllerType, std::uint8_t capabilities,
                              std::uint32_t supportedButtons);
    void sendControllerBattery(std::uint8_t controllerNumber, std::uint8_t state,
                               std::uint8_t percentage);
    void sendRequestIdr();
    void sendInvalidateRefFrames(std::int64_t firstFrame, std::int64_t lastFrame);
    void sendFrameFecStatus(std::uint32_t frameIndex, std::uint16_t highestRcvdSeq,
                            std::uint16_t nextContiguousSeq, std::uint16_t missingBeforeHighest,
                            std::uint16_t totalData, std::uint16_t totalParity,
                            std::uint16_t receivedData, std::uint16_t receivedParity,
                            std::uint8_t fecPct, std::uint8_t blockIdx, std::uint8_t blockCount);

  private:
    friend class MoonlightControlStreamTestAccess;

    enum class CmdKind : std::uint8_t {
        Multi,
        Arrival,
        Replug,
        Motion,
        Battery,
        Touch,
        Keyboard,
        MouseMoveAbs,
        MouseMoveRel,
        MouseButton,
        MouseScroll,
        MouseHScroll,
        Utf8Text,
        RequestIdr,
        InvalidateRefFrames,
        FrameFecStatus,
    };

    struct OutboundCmd {
        CmdKind kind = CmdKind::Multi;
        std::uint8_t controllerNumber = 0;
        std::uint8_t subType = 0;      // controllerType / motionType / batteryState / touchEvent
        std::uint8_t extraByte = 0;    // capabilities / batteryPercentage / leftTrigger / pressed
        std::uint8_t rightTrigger = 0; // Multi / modifiers / fecPct
        std::uint16_t activeMask = 0;  // Multi / Replug otherPadsMask / winVk
        std::uint32_t flags =
            0; // Multi buttonFlags / Arrival supportedButtons / pointerId / frameIndex
        std::int16_t lx = 0;
        std::int16_t ly = 0;
        std::int16_t rx = 0;
        std::int16_t ry = 0;
        float fx = 0.0F;
        float fy = 0.0F;
        float fz = 0.0F; // motion z / touch pressure
        std::uint16_t u16a = 0;
        std::uint16_t u16b = 0;
        std::uint16_t u16c = 0;
        std::uint16_t u16d = 0;
        std::uint32_t u32b = 0;
        std::uint8_t textLen = 0;
        std::array<char, moonwire::kUtf8TextMaxBytes> text{};
    };

    struct QueuedCmd {
        std::uint32_t session = 0;
        OutboundCmd cmd{};
    };

    static constexpr std::size_t kOutboundQueueCapacity = 512U;
    using OutboundRing = thread::MpscQueue<QueuedCmd, kOutboundQueueCapacity>;

    // A sealed-packet slot ENet borrows until delivery. Sized for the largest
    // plaintext plus the GCM framing.
    struct Slot {
        std::array<std::uint8_t, 128> buffer{};
        bool inUse = false;
    };
    static_assert(moonwire::kMaxPlaintextSize + mooncrypto::ControlCipher::kOverhead <=
                  sizeof(Slot::buffer));
    static constexpr std::size_t kSlotCount = 256U;

    // The ENet host and peer handles. Defined in the .cpp so <enet/enet.h>
    // stays out of this header: dish_enet is linked PRIVATE to dish_io.
    struct Link;

    using FlushHookFn = void (*)(void*) noexcept;

    void enqueueDirect(const OutboundCmd& cmd) noexcept;
    void enqueueDeferred(const OutboundCmd& cmd) noexcept;
    bool leaveWithSession(std::uint32_t session, const OutboundCmd& cmd) noexcept;
    [[nodiscard]] bool takeOutboundTurn() noexcept;
    template <typename Change> void betweenCommands(Change&& change);
    void signalWake() const noexcept;
    void drainWakeFd() const noexcept;
    void drainDiscardSockets() const noexcept;

    void serviceLoop(int socket);
    void waitForWork(int socket, bool awaitingAck) const noexcept;
    void drainAllInRing(OutboundRing& ring) noexcept;
    static void discardAllThatIsIn(OutboundRing& ring) noexcept;
    std::size_t encodeAndQueue(const QueuedCmd& item, bool& queuedAny) noexcept;
    void pingIfDue() noexcept;
    void dispatchReceived(const std::uint8_t* data, std::size_t len);
    void notifyLink(bool connected);
    bool canSendOnLink() const noexcept;
    bool sealAndQueue(const std::uint8_t* plaintext, std::size_t len) noexcept;
    bool queuePacket(const std::uint8_t* sealed, std::size_t sealedLen, Slot* slot) noexcept;
    void flushLink() noexcept;

    const PriorityRequester* const priority_;
    EventHandler eventHandler_;
    LinkHandler linkHandler_;

    // TurnQueue guards the bidirectional ENet engine (link_, cipher_ encCtx_,
    // seq_, slots_, nextSlot_) across input producers and MoonlightRx.
    const std::unique_ptr<thread::TurnQueue<OutboundRing>> outbound_ =
        std::make_unique<thread::TurnQueue<OutboundRing>>();

    std::unique_ptr<Link> link_;
    mooncrypto::ControlCipher cipher_;
    std::uint32_t seq_ = 0U;
    std::array<Slot, kSlotCount> slots_{};
    std::size_t nextSlot_ = 0U;

    // Session generation stamped on every queued command (0 while unkeyed or
    // stopped). Advances strictly monotonically across start() calls so no
    // straggler from an earlier session can ever transmit on a later one.
    std::uint32_t nextSession_ = 1U;
    std::atomic<std::uint32_t> session_{0U};

    // Overflow / deferred / stop wakeup descriptor polled by MoonlightRx.
    int wakeFd_ = -1;
    std::atomic<int> discardFd0_{-1};
    std::atomic<int> discardFd1_{-1};

    // Service-thread timing state (written under turn in start(), read/updated
    // on MoonlightRx).
    std::int64_t lastPingMs_ = 0;
    std::int64_t connectDeadlineMs_ = 0;

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> stopRequested_{false};

    // Test-only seam installed before start(); nullptr in production.
    FlushHookFn flushHook_ = nullptr;
    void* flushHookCtx_ = nullptr;
};

} // namespace dish::source::moon
