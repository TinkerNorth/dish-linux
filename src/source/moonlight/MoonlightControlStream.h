// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Moonlight control-stream link: an ENet client connection carrying
// AES-GCM-sealed control messages both ways. Owns the service thread that
// waits for the host, pumps ENet, decrypts host events (rumble, trigger rumble,
// motion requests, RGB LED, termination) and sends the periodic keep-alive ping.
//
// Hot path: sendControllerMulti / Motion / Battery / Touch run on the SDL or
// raw-HID input threads without acquiring ANY mutex or calling ENet/sendto.
// They push a compact command into a bounded lock-free MPSC ring and signal
// an eventfd only when the MoonlightRx transport thread is asleep in poll().
// The MoonlightRx thread exclusively owns ENetHost, ENetPeer, the AES-GCM seal
// context, sequence counter, and preallocated NO_ALLOCATE ring slots, sealing
// and flushing every outbound batch alongside inbound host events.

#pragma once

#include "core/moonlight/MoonlightControlCipher.h"
#include "core/moonlight/MoonlightWire.h"
#include "core/thread/MpscQueue.h"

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

class MoonlightControlStream {
  public:
    // Both handlers run on the service thread; marshal in the owner.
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

    // Graceful teardown: optionally sends TERMINATION, then disconnects and
    // joins the service thread. Idempotent.
    void stop(bool sendTermination);

    // Optional non-blocking UDP sockets (RTP video/audio hole-punch sockets) to
    // drain and discard on MoonlightRx instead of waking the Qt GUI thread.
    // Call stop() before closing fds passed here.
    void setDiscardSockets(int fd0, int fd1) noexcept;

    bool isConnected() const { return connected_.load(std::memory_order_acquire); }

    // ── Senders (any thread; lock-free; dropped silently while unconnected) ─
    void sendControllerMulti(std::uint8_t controllerNumber, std::uint16_t activeMask,
                             std::uint32_t buttonFlags, std::uint8_t leftTrigger,
                             std::uint8_t rightTrigger, std::int16_t leftX, std::int16_t leftY,
                             std::int16_t rightX, std::int16_t rightY);
    void sendControllerArrival(std::uint8_t controllerNumber, std::uint8_t controllerType,
                               std::uint8_t capabilities, std::uint32_t supportedButtons);
    // The CONTROLLER_MULTI that names `controllerNumber` with its bit cleared (the unplug), then
    // the arrival that plugs it back in as another pad. Processed atomically as one command on
    // MoonlightRx so nothing can be sealed between them.
    void sendControllerReplug(std::uint8_t controllerNumber, std::uint16_t otherPadsMask,
                              std::uint8_t controllerType, std::uint8_t capabilities,
                              std::uint32_t supportedButtons);
    void sendControllerMotion(std::uint8_t controllerNumber, std::uint8_t motionType, float x,
                              float y, float z);
    void sendControllerBattery(std::uint8_t controllerNumber, std::uint8_t state,
                               std::uint8_t percentage);
    // One CONTROLLER_TOUCH event. Already diffed by the caller: the wire wants
    // transitions, not the pad's full-state frame.
    void sendControllerTouch(std::uint8_t controllerNumber, std::uint8_t eventType,
                             std::uint32_t pointerId, float x, float y, float pressure);

    // ── Desktop input, touch/pen, and video FEC/IDR control (lock-free) ──────
    void sendKeyboard(bool pressed, std::uint16_t winVk, std::uint8_t modifiers);
    void sendMouseMoveAbs(std::int16_t x, std::int16_t y, std::int16_t refWidth,
                          std::int16_t refHeight);
    void sendMouseMoveRel(std::int16_t dx, std::int16_t dy);
    void sendMouseButton(bool pressed, std::uint8_t button);
    void sendMouseScroll(std::int16_t amount);
    void sendMouseHScroll(std::int16_t amount);
    void sendUtf8Text(const char* utf8, std::size_t utf8Len);
    void sendRequestIdr();
    void sendInvalidateRefFrames(std::int64_t firstFrame, std::int64_t lastFrame);
    void sendFrameFecStatus(std::uint32_t frameIndex, std::uint16_t highestRcvdSeq,
                            std::uint16_t nextContiguousSeq, std::uint16_t missingBeforeHighest,
                            std::uint16_t totalData, std::uint16_t totalParity,
                            std::uint16_t receivedData, std::uint16_t receivedParity,
                            std::uint8_t fecPct, std::uint8_t blockIdx, std::uint8_t blockCount);

  private:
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
    static constexpr std::size_t kOutboundQueueCapacity = 512;

    // A sealed-packet slot ENet borrows until delivery. Sized for the largest
    // plaintext plus the GCM framing.
    struct Slot {
        std::array<std::uint8_t, 128> buffer{};
        bool inUse = false;
    };
    static constexpr std::size_t kSlotCount = 128;

    // The ENet host and peer handles. Defined in the .cpp so <enet/enet.h>
    // stays out of this header: dish_enet is linked PRIVATE to dish_core.
    struct Link;

    void enqueue(const OutboundCmd& cmd);
    void signalWake() const noexcept;
    void drainWakeFd() const noexcept;
    void drainDiscardSockets() const noexcept;

    void serviceLoop(int socket);
    void drainOutbound();
    void encodeAndQueue(const OutboundCmd& cmd, bool& queuedAny);
    void waitForWork(int socket, std::uint64_t seenSeq);
    void pingIfDue();
    void dispatchReceived(const std::uint8_t* data, std::size_t len);
    void notifyLink(bool connected);
    bool linkUp() const;
    bool sealAndQueue(const std::uint8_t* plaintext, std::size_t len);
    bool queuePacket(const std::uint8_t* sealed, std::size_t sealedLen, Slot* slot);
    void flushLink();

    const PriorityRequester* const priority_;
    EventHandler eventHandler_;
    LinkHandler linkHandler_;

    // Exclusively accessed by MoonlightRx while thread_ is running; initialized
    // before thread_ starts and destroyed only after thread_.join().
    std::unique_ptr<Link> link_;
    mooncrypto::ControlCipher cipher_;
    std::uint32_t seq_ = 0;
    std::array<Slot, kSlotCount> slots_{};
    std::size_t nextSlot_ = 0;

    // Lock-free outbound command channel from input/GUI threads to MoonlightRx.
    thread::MpscQueue<OutboundCmd, kOutboundQueueCapacity> outbound_;
    std::atomic<std::uint64_t> outboundSeq_{0};
    std::atomic<bool> waiting_{false};
    int wakeFd_ = -1;
    std::atomic<int> discardFd0_{-1};
    std::atomic<int> discardFd1_{-1};

    // The service thread's own once start() has set them.
    std::int64_t lastPingMs_ = 0;
    std::int64_t connectDeadlineMs_ = 0;

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> sendTerminationOnStop_{false};
    bool awaitingAck_ = false;
};

} // namespace dish::source::moon
