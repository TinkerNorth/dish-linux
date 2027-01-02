// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-Qt loopback ENet host for MoonlightControlStream unit tests, allocation
// laws, seccomp syscall laws, and the input-path latency benchmark. Performs
// zero steady-state heap allocations on its service thread so it can run inside
// ProcessZeroAllocScope alongside MoonlightControlStream.

#pragma once

#include "core/Bits.h"
#include "core/moonlight/MoonlightControlCipher.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightWire.h"
#include "source/moonlight/MoonlightControlStream.h"

#include <enet/enet.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <thread>
#include <utility>

namespace dish::test {

class MoonlightLoopbackPeer {
  public:
    using Clock = std::chrono::steady_clock;
    using InputHandler = std::function<void(std::uint32_t seq, std::uint32_t inputType,
                                            const std::uint8_t* plaintext, std::size_t plaintextLen,
                                            Clock::time_point arrived)>;

    explicit MoonlightLoopbackPeer(const std::array<std::uint8_t, 16>& rikey,
                                   InputHandler onInput = {}, std::size_t maxPeers = 4U)
        : onInput_(std::move(onInput)) {
        if (!source::moon::ensureEnetInitialized()) { return; }
        if (!cipher_.setKey(rikey)) { return; }
        ENetAddress address{};
        if (enet_address_set_host(&address, "127.0.0.1") != 0) { return; }
        enet_address_set_port(&address, 0);
        host_ = enet_host_create(address.address.ss_family, &address, maxPeers, 1, 0, 0);
        if (host_ == nullptr) { return; }
        host_->intercept = &MoonlightLoopbackPeer::interceptStamp;
        const auto* bound = reinterpret_cast<const sockaddr_in*>(&host_->address.address);
        port_ = ntohs(bound->sin_port);
        if (port_ == 0U) {
            enet_host_destroy(host_);
            host_ = nullptr;
            return;
        }
        running_.store(true, std::memory_order_release);
        thread_ = std::thread(&MoonlightLoopbackPeer::serviceLoop, this);
    }

    ~MoonlightLoopbackPeer() { stop(); }

    MoonlightLoopbackPeer(const MoonlightLoopbackPeer&) = delete;
    MoonlightLoopbackPeer& operator=(const MoonlightLoopbackPeer&) = delete;
    MoonlightLoopbackPeer(MoonlightLoopbackPeer&&) = delete;
    MoonlightLoopbackPeer& operator=(MoonlightLoopbackPeer&&) = delete;

    bool listening() const noexcept { return host_ != nullptr && port_ > 0U; }
    std::uint16_t port() const noexcept { return port_; }
    bool connected() const noexcept { return connected_.load(std::memory_order_acquire); }

    std::uint64_t receivedInput() const noexcept {
        return receivedInput_.load(std::memory_order_acquire);
    }
    std::uint64_t rejected() const noexcept { return rejected_.load(std::memory_order_acquire); }
    std::uint64_t keepalives() const noexcept {
        return keepalives_.load(std::memory_order_acquire);
    }
    std::uint64_t terminations() const noexcept {
        return terminations_.load(std::memory_order_acquire);
    }

    void resetCounters() noexcept {
        receivedInput_.store(0U, std::memory_order_release);
        rejected_.store(0U, std::memory_order_release);
        keepalives_.store(0U, std::memory_order_release);
        terminations_.store(0U, std::memory_order_release);
    }

    void setSpinning(bool spinning) noexcept {
        spinning_.store(spinning, std::memory_order_release);
    }

    // Pauses enet_host_service() so tests can hold ACKs briefly without
    // disconnecting, then resume cleanly.
    void setPaused(bool paused) noexcept {
        pauseRequested_.store(paused, std::memory_order_release);
        if (paused) {
            while (!inPause_.load(std::memory_order_acquire) &&
                   running_.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
        }
    }

    void sendRumble(std::uint16_t controllerNumber, std::uint16_t low,
                    std::uint16_t high) noexcept {
        const std::uint64_t packed = (static_cast<std::uint64_t>(controllerNumber) << 32U) |
                                     (static_cast<std::uint64_t>(low) << 16U) |
                                     static_cast<std::uint64_t>(high);
        rumbleWords_.store(packed, std::memory_order_relaxed);
        rumbleRequested_.store(true, std::memory_order_release);
    }

    void dropPeer() noexcept { dropRequested_.store(true, std::memory_order_release); }

    void stop() {
        pauseRequested_.store(false, std::memory_order_release);
        running_.store(false, std::memory_order_release);
        if (thread_.joinable()) { thread_.join(); }
        if (host_ != nullptr) {
            enet_host_destroy(host_);
            host_ = nullptr;
        }
        peer_ = nullptr;
    }

  private:
    static Clock::time_point& lastRecvStamp() noexcept {
        thread_local Clock::time_point stamp{};
        return stamp;
    }

    static int ENET_CALLBACK interceptStamp(ENetHost*, ENetEvent*) noexcept {
        lastRecvStamp() = Clock::now();
        return 0;
    }

    static void spinHint() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#else
        std::this_thread::yield();
#endif
    }

    void serviceLoop() {
        lastRecvStamp() = Clock::time_point{};
        while (running_.load(std::memory_order_acquire)) {
            if (pauseRequested_.load(std::memory_order_acquire)) {
                inPause_.store(true, std::memory_order_release);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            inPause_.store(false, std::memory_order_release);

            maybeSendRumble();
            if (peer_ != nullptr && dropRequested_.exchange(false, std::memory_order_acq_rel)) {
                enet_peer_disconnect_now(peer_, 0);
                peer_ = nullptr;
                connected_.store(false, std::memory_order_release);
            }

            const bool spin = spinning_.load(std::memory_order_acquire);
            ENetEvent event{};
            const int status = enet_host_service(host_, &event, 0U);
            if (status <= 0) {
                if (spin) {
                    spinHint();
                } else if (running_.load(std::memory_order_acquire) &&
                           !rumbleRequested_.load(std::memory_order_acquire) &&
                           !dropRequested_.load(std::memory_order_acquire)) {
                    pollfd pfd{};
                    pfd.fd = host_->socket;
                    pfd.events = POLLIN;
                    const int polled = ::poll(&pfd, 1, 1);
                    if (polled < 0 && errno != EINTR) { break; }
                }
                continue;
            }
            const auto stamp = lastRecvStamp();
            const auto arrived = (stamp != Clock::time_point{}) ? stamp : Clock::now();
            switch (event.type) {
            case ENET_EVENT_TYPE_CONNECT:
                peer_ = event.peer;
                connected_.store(true, std::memory_order_release);
                break;
            case ENET_EVENT_TYPE_DISCONNECT:
                peer_ = nullptr;
                connected_.store(false, std::memory_order_release);
                break;
            case ENET_EVENT_TYPE_RECEIVE:
                if (event.packet != nullptr) {
                    handlePacket(event.packet->data, event.packet->dataLength, arrived);
                    enet_packet_destroy(event.packet);
                }
                break;
            case ENET_EVENT_TYPE_NONE:
            default:
                break;
            }
        }
        inPause_.store(false, std::memory_order_release);
    }

    void handlePacket(const std::uint8_t* data, std::size_t len, Clock::time_point arrived) {
        if (data == nullptr || len < mooncrypto::ControlCipher::kOverhead) {
            rejected_.fetch_add(1U, std::memory_order_relaxed);
            return;
        }
        std::array<std::uint8_t, 256> plaintext{};
        const auto opened = cipher_.open(data, len, plaintext.data(), plaintext.size());
        if (!opened || *opened < 2U) {
            rejected_.fetch_add(1U, std::memory_order_relaxed);
            return;
        }
        const std::uint16_t pktType = bits::loadLe16(plaintext.data());
        if (pktType == moonproto::kPktPeriodicPing) {
            keepalives_.fetch_add(1U, std::memory_order_release);
            return;
        }
        if (pktType == moonproto::kPktTermination || pktType == moonproto::kPktTerminationLegacy) {
            terminations_.fetch_add(1U, std::memory_order_release);
            return;
        }
        if (pktType != moonproto::kPktInputData || *opened < 12U) { return; }

        const std::uint32_t seq = bits::loadLe32(data + mooncrypto::ControlCipher::kHeaderSize);
        const std::uint32_t inputType = bits::loadLe32(plaintext.data() + 8U);
        if (onInput_) { onInput_(seq, inputType, plaintext.data(), *opened, arrived); }
        receivedInput_.fetch_add(1U, std::memory_order_release);
    }

    void maybeSendRumble() {
        if (peer_ == nullptr || !rumbleRequested_.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        const std::uint64_t words = rumbleWords_.load(std::memory_order_relaxed);
        const auto byteOf = [words](unsigned shift) {
            return static_cast<std::uint8_t>((words >> shift) & 0xFFU);
        };
        const std::array<std::uint8_t, 14> plaintext = {
            0x0B, 0x01,       0x0A,       0x00,       0x00,       0x00,      0x00,
            0x00, byteOf(32), byteOf(40), byteOf(16), byteOf(24), byteOf(0), byteOf(8),
        };
        std::array<std::uint8_t, 64> sealed{};
        const std::size_t total =
            cipher_.seal(hostSeq_++, plaintext.data(), plaintext.size(), sealed.data());
        if (total == 0U) { return; }
        ENetPacket* pkt = enet_packet_create(sealed.data(), total, ENET_PACKET_FLAG_RELIABLE);
        if (pkt == nullptr) { return; }
        if (enet_peer_send(peer_, 0, pkt) < 0) {
            enet_packet_destroy(pkt);
            return;
        }
        enet_host_flush(host_);
    }

    InputHandler onInput_;
    mooncrypto::ControlCipher cipher_;
    ENetHost* host_ = nullptr;
    ENetPeer* peer_ = nullptr;
    std::uint16_t port_ = 0U;
    std::uint32_t hostSeq_ = 0U;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> spinning_{false};
    std::atomic<bool> pauseRequested_{false};
    std::atomic<bool> inPause_{false};
    std::atomic<bool> dropRequested_{false};
    std::atomic<bool> rumbleRequested_{false};
    std::atomic<std::uint64_t> rumbleWords_{0U};
    std::atomic<std::uint64_t> receivedInput_{0U};
    std::atomic<std::uint64_t> rejected_{0U};
    std::atomic<std::uint64_t> keepalives_{0U};
    std::atomic<std::uint64_t> terminations_{0U};
    std::thread thread_;
};

} // namespace dish::test
