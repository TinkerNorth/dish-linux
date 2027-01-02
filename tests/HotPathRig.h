// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Network/SatelliteClient.h"

#include "app/FeatureSettings.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "app/LightbarRouting.h"
#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "app/SlotRouter.h"
#include "core/audio/PadAudioMatcher.h"
#include "core/controllerdb/PadModel.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/model/Protocol.h"
#include "core/reducer/BindingPresence.h"
#include "core/reducer/FeedbackRouting.h"
#include "core/reducer/RumbleRouting.h"
#include "core/reducer/SlotPathFields.h"
#include "core/reducer/TouchpadRouting.h"
#include "architecture/TrackedMutex.h"
#include "core/wire/SessionCrypto.h"
#include "repository/MotionPreferenceRepository.h"
#include "repository/RumblePreferenceRepository.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"
#include "source/usb/UsbDeviceGateway.h"
#include "source/usb/UsbGamepadManager.h"

#include "FakeAudioGateway.h"
#include "PinnedModels.h"
#include "FakePairingListener.h"
#include "QSettingsFixture.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonObject>
#include <QSettings>
#include <QString>
#include <QStringList>

#include <SDL.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dish::test::hotpath {

using Clock = std::chrono::steady_clock;
using SessionKey = std::array<std::uint8_t, wire::kCryptoKeySize>;

inline constexpr std::uint8_t kPairingKeyByte = 0x11;
inline constexpr std::array<std::uint8_t, wire::kSessionSaltSize> kSessionSalt{1, 2, 3, 4,
                                                                               5, 6, 7, 8};
inline constexpr std::array<std::uint8_t, 4> kToken{0, 0, 0, 1};
inline constexpr std::uint32_t kTokenBe = 1;
inline constexpr int kSettleMs = 10'000;
inline constexpr std::size_t kHeaderBytes = 8;
inline constexpr std::size_t kInnerHeaderBytes = 4;
inline constexpr std::size_t kTagBytes = 16;
inline constexpr std::uint16_t kAckEpoch = 1;
inline constexpr std::uint16_t kFirstControllerOnly = 1;

inline QString sessionsPath() { return QStringLiteral("/api/connections"); }
inline QString controllersPath() { return QStringLiteral("/api/connections/conn_1/controllers/"); }

inline QJsonObject grantJson() {
    return QJsonObject{{QStringLiteral("connectionId"), QStringLiteral("conn_1")},
                       {QStringLiteral("token"), QStringLiteral("00000001")},
                       {QStringLiteral("sessionSalt"), QStringLiteral("0102030405060708")},
                       {QStringLiteral("epoch"), 1},
                       {QStringLiteral("protocolVersion"), proto::kProtocolVersion}};
}

inline QJsonObject controllerAppliedJson(int index) {
    return QJsonObject{{QStringLiteral("epoch"), 1},
                       {QStringLiteral("controller"),
                        QJsonObject{{QStringLiteral("ctrlIdx"), index},
                                    {QStringLiteral("result"), QStringLiteral("ok")}}}};
}

// The satellite's REST API as the rig scripts it: every session PUT is granted, the controller
// slot is applied, and anything else (a release, a controller DELETE) is acknowledged.
inline PairingAnswer answerRest(const SeenRequest& request) {
    if (request.method == "PUT" && request.path == sessionsPath()) {
        return PairingAnswer{200, grantJson()};
    }
    if (request.method == "PUT" && request.path.startsWith(controllersPath())) {
        const int index = request.path.mid(controllersPath().size()).toInt();
        return PairingAnswer{200, controllerAppliedJson(index)};
    }
    return PairingAnswer{200, QJsonObject{}};
}

// The key both ends derive from the grant above and the pairing key every rig session is paired
// with, exactly as WifiConnectionManager derives it.
inline SessionKey derivedSessionKey() {
    std::array<std::uint8_t, wire::kCryptoKeySize> pairingKey{};
    pairingKey.fill(kPairingKeyByte);
    SessionKey out{};
    wire::deriveSessionKey(pairingKey.data(), kSessionSalt.data(), kTokenBe, out.data());
    return out;
}

inline std::uint16_t readBe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<unsigned>(p[0]) << 8) | p[1]);
}

inline void writeBe16(std::uint8_t* p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v >> 8);
    p[1] = static_cast<std::uint8_t>(v & 0xFFU);
}

inline std::uint32_t readBe32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

inline void writeBe32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v >> 24);
    p[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFU);
    p[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFU);
    p[3] = static_cast<std::uint8_t>(v & 0xFFU);
}

// The spin-wait hint: x86's pause, which Windows spells YieldProcessor; elsewhere a yield.
inline void spinPause() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#else
    std::this_thread::yield();
#endif
}

// Runs the Qt loop of the calling (owner) thread until `done` or the timeout.
inline bool pumpUntil(const std::function<bool()>& done, int timeoutMs = kSettleMs) {
    const QDeadlineTimer deadline(timeoutMs);
    while (!done()) {
        if (deadline.hasExpired()) { return false; }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    return true;
}

struct BoundSocket {
    int fd = -1;
    std::uint16_t port = 0;
};

inline BoundSocket bindLoopbackUdp() {
    BoundSocket bound;
    bound.fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
    if (bound.fd < 0) { return bound; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    socklen_t len = sizeof(addr);
    if (::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) != 1 ||
        ::bind(bound.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::getsockname(bound.fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        ::close(bound.fd);
        return BoundSocket{};
    }
    // Bounds the blocking receive so the loop sees its stop and spin flags.
    timeval timeout{};
    timeout.tv_sec = 0;
    timeout.tv_usec = 10'000;
    ::setsockopt(bound.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    bound.port = ntohs(addr.sin_port);
    return bound;
}

// The satellite end of one session on 127.0.0.1: decrypts what the dish sends and hands each inner
// message to `handler` on its own receive thread, answers every heartbeat ping with an ack, and
// sends feedback back to the address the dish last sent from: a session that replaces its client
// sends from a new port, and the satellite answers it there, as the real one does.
class LoopbackSatellite {
  public:
    using Handler = std::function<void(std::uint16_t msgType, const std::uint8_t* body,
                                       std::size_t len, Clock::time_point arrived)>;

    LoopbackSatellite(const SessionKey& key, Handler handler)
        : key_(key), handler_(std::move(handler)), bound_(bindLoopbackUdp()) {
        running_.store(bound_.fd >= 0);
        if (running_.load()) {
            thread_ = std::thread([this] { receiveLoop(); });
        }
    }

    ~LoopbackSatellite() {
        running_.store(false);
        if (thread_.joinable()) { thread_.join(); }
        if (bound_.fd >= 0) { ::close(bound_.fd); }
    }

    LoopbackSatellite(const LoopbackSatellite&) = delete;
    LoopbackSatellite& operator=(const LoopbackSatellite&) = delete;
    LoopbackSatellite(LoopbackSatellite&&) = delete;
    LoopbackSatellite& operator=(LoopbackSatellite&&) = delete;

    bool ok() const { return bound_.fd >= 0; }

    // Spinning on a non-blocking receive, as the satellite's own receive loop does, keeps this
    // thread's wake-up out of what a datagram's arrival stamp measures.
    void setSpinning(bool spinning) { spinning_.store(spinning, std::memory_order_relaxed); }

    // The controllers its acks report, a bit each: one the dish registered and does not find there
    // it applies again.
    void setActiveControllers(std::uint16_t bitmap) {
        activeControllers_.store(bitmap, std::memory_order_relaxed);
    }
    std::uint16_t port() const { return bound_.port; }
    bool knowsDish() const { return dish_.load(std::memory_order_acquire) != 0; }
    std::uint64_t rejected() const { return rejected_.load(std::memory_order_relaxed); }
    std::uint64_t acksSent() const { return acksSent_.load(std::memory_order_relaxed); }

    // False until the dish has sent something, since that is how the dish's address is learned.
    bool sendToDish(std::uint16_t msgType, const std::uint8_t* body, std::size_t len) {
        if (!knowsDish() || len > proto::kUdpMaxInnerPayloadBytes) { return false; }
        std::array<std::uint8_t, kInnerHeaderBytes + proto::kUdpMaxInnerPayloadBytes> inner{};
        writeBe16(inner.data(), msgType);
        writeBe16(inner.data() + 2, static_cast<std::uint16_t>(len));
        if (len > 0) { std::memcpy(inner.data() + kInnerHeaderBytes, body, len); }
        std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> packet{};
        // One sender at a time keeps the counters on the wire in order, as the dish's replay guard
        // requires; the satellite's own sender is single-threaded the same way.
        const std::lock_guard<std::mutex> lock(sendMtx_);
        const std::uint32_t counter = ++sendCounter_;
        std::memcpy(packet.data(), kToken.data(), kToken.size());
        writeBe32(packet.data() + kToken.size(), counter);
        unsigned long long cipherLen = 0;
        if (!wire::encryptPacket(key_.data(), wire::kDirServerToClient, counter, kTokenBe,
                                 inner.data(), kInnerHeaderBytes + len,
                                 packet.data() + kHeaderBytes, &cipherLen)) {
            return false;
        }
        const sockaddr_in to = unpackAddress(dish_.load(std::memory_order_acquire));
        const ssize_t sent =
            ::sendto(bound_.fd, packet.data(), static_cast<std::size_t>(kHeaderBytes + cipherLen),
                     0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
        return sent > 0;
    }

  private:
    void receiveLoop() {
        std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> buf{};
        std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> plain{};
        while (running_.load(std::memory_order_relaxed)) {
            const bool spin = spinning_.load(std::memory_order_relaxed);
            const int flags = spin ? static_cast<int>(MSG_DONTWAIT) : 0;
            sockaddr_in from{};
            socklen_t fromLen = sizeof(from);
            const ssize_t n = ::recvfrom(bound_.fd, buf.data(), buf.size(), flags,
                                         reinterpret_cast<sockaddr*>(&from), &fromLen);
            const auto arrived = Clock::now();
            if (n <= 0) {
                if (spin) { spinPause(); }
                continue;
            }
            dish_.store(packAddress(from), std::memory_order_release);
            handleDatagram(buf.data(), static_cast<std::size_t>(n), plain, arrived);
        }
    }

    void handleDatagram(const std::uint8_t* buf, std::size_t n,
                        std::array<std::uint8_t, proto::kUdpDatagramMaxBytes>& plain,
                        Clock::time_point arrived) {
        if (n < kHeaderBytes + kInnerHeaderBytes + kTagBytes ||
            std::memcmp(buf, kToken.data(), kToken.size()) != 0) {
            rejected_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const std::uint32_t counter = readBe32(buf + kToken.size());
        unsigned long long plainLen = 0;
        if (!wire::decryptPacket(key_.data(), wire::kDirClientToServer, counter, kTokenBe,
                                 buf + kHeaderBytes, n - kHeaderBytes, plain.data(), &plainLen) ||
            plainLen < kInnerHeaderBytes) {
            rejected_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const std::uint16_t msgType = readBe16(plain.data());
        const std::size_t len = readBe16(plain.data() + 2);
        if (kInnerHeaderBytes + len > plainLen) {
            rejected_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        handler_(msgType, plain.data() + kInnerHeaderBytes, len, arrived);
        if (msgType == proto::kMsgHeartbeat) { sendAck(); }
    }

    void sendAck() {
        const std::uint16_t active = activeControllers_.load(std::memory_order_relaxed);
        std::array<std::uint8_t, proto::kHeartbeatAckPayloadBytes> ack{};
        ack[0] = 1;
        ack[1] = static_cast<std::uint8_t>(std::popcount(active));
        writeBe16(ack.data() + 2, kAckEpoch);
        writeBe16(ack.data() + 4, active);
        if (sendToDish(proto::kMsgHeartbeatAck, ack.data(), ack.size())) {
            acksSent_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // An IPv4 address and port as one word, network order kept, so the receive thread can move it
    // while a sender reads it.
    static std::uint64_t packAddress(const sockaddr_in& a) {
        return (std::uint64_t{a.sin_addr.s_addr} << 16) | a.sin_port;
    }
    static sockaddr_in unpackAddress(std::uint64_t packed) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = static_cast<in_addr_t>(packed >> 16);
        a.sin_port = static_cast<in_port_t>(packed & 0xFFFFU);
        return a;
    }

    const SessionKey key_;
    const Handler handler_;
    const BoundSocket bound_;
    // The address the dish last sent from, packed; 0 until it has sent anything.
    std::atomic<std::uint64_t> dish_{0};
    std::atomic<std::uint64_t> rejected_{0};
    std::atomic<std::uint64_t> acksSent_{0};
    std::atomic<std::uint16_t> activeControllers_{kFirstControllerOnly};
    std::mutex sendMtx_;
    std::uint32_t sendCounter_ = 0;
    std::atomic<bool> spinning_{false};
    std::atomic<bool> running_{false};
    std::thread thread_;
};

// What UsbGamepadManager drives for one claimed DualSense, with the hidraw read thread played by
// whoever calls deliver(): it keeps the report sink the manager hands to claim().
class FakeDualSenseGateway : public source::usb::UsbDeviceGateway {
  public:
    static constexpr int kVendorId = 0x054C;
    static constexpr int kProductId = 0x0CE6;

    static QString slotId() { return QString::number((kVendorId << 16) | (kProductId & 0xFFFF)); }

    std::vector<source::usb::UsbDeviceInfo> enumerate() override {
        source::usb::UsbDeviceInfo d;
        d.vendorId = kVendorId;
        d.productId = kProductId;
        d.name = "DualSense Wireless Controller";
        d.hasOutEndpoint = true;
        d.hasImu = true;
        return dish::test::pinnedWithoutDatabase({d}, true);
    }

    source::usb::ClaimResult
    claim(const source::usb::UsbDeviceInfo& /*device*/,
          std::function<void(const source::usb::UsbReport&)> onReport) override {
        onReport_ = std::move(onReport);
        return source::usb::ClaimResult::success(nextSyntheticId_--);
    }

    void releaseClaim(int /*syntheticId*/) override {}
    bool isClaimAlive(int /*syntheticId*/) const override { return true; }
    std::int64_t completionCount(int /*syntheticId*/) const override { return 0; }
    std::int64_t decodedCount(int /*syntheticId*/) const override { return 0; }

    bool writeOutputReport(int /*syntheticId*/, const std::uint8_t* data,
                           std::size_t len) override {
        if (data != nullptr && len >= 23U) {
            // DualSense USB OUT report 0x02: weak=3, strong=4, rightTriggerMode=11,
            // leftTriggerMode=22.
            const std::uint32_t packed = (static_cast<std::uint32_t>(data[4]) << 24) |
                                         (static_cast<std::uint32_t>(data[3]) << 16) |
                                         (static_cast<std::uint32_t>(data[22]) << 8) |
                                         static_cast<std::uint32_t>(data[11]);
            lastDs5Output_.store(packed, std::memory_order_release);
        }
        writes_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    bool claimed() const { return static_cast<bool>(onReport_); }
    void deliver(const source::usb::UsbReport& report) const { onReport_(report); }
    std::uint64_t writes() const { return writes_.load(std::memory_order_relaxed); }
    std::uint32_t lastDs5Output() const { return lastDs5Output_.load(std::memory_order_acquire); }

  private:
    std::function<void(const source::usb::UsbReport&)> onReport_;
    int nextSyntheticId_ = -1000;
    std::atomic<std::uint64_t> writes_{0};
    std::atomic<std::uint32_t> lastDs5Output_{0};
};

// A full USB DualSense report as the decoder leaves it: input, IMU, touchpad and battery valid.
inline source::usb::UsbReport dualSenseReport(std::int16_t rx) {
    source::usb::UsbReport r;
    r.wButtons = 0x1000;
    r.lt = 40;
    r.rt = 80;
    r.lx = 9000;
    r.ly = -9000;
    r.rx = rx;
    r.ry = 12000;
    r.motionValid = true;
    r.gyroX = 10;
    r.gyroY = -20;
    r.gyroZ = 30;
    r.accelX = 100;
    r.accelY = 8192;
    r.accelZ = -100;
    r.touchpadValid = true;
    r.finger0Active = true;
    r.finger0Id = 3;
    r.finger0X = 1000;
    r.finger0Y = 2000;
    r.batteryValid = true;
    r.batteryLevel = 80;
    r.batteryStatus = 1;
    return r;
}

// How SDL meets a virtual pad: as a game controller it maps from the descriptor, or as a raw
// joystick it has no mapping for.
enum class VirtualKind : std::uint8_t { GameController, RawJoystick };

// An SDL virtual pad with rumble, an LED and trigger motors. As a game controller SDL maps it from
// its descriptor, so the real bridge opens it as a pad with rumble and an LED, and every axis move
// becomes a controller event on the SDL thread. As a raw joystick it carries ids no mapping names
// and a type SDL builds no mapping for, so the bridge opens it on its joystick path.
class VirtualPad {
  public:
    static constexpr Uint16 kVendorId = 0x045E;
    static constexpr Uint16 kProductId = 0x028E;
    static constexpr Uint16 kRawVendorId = 0x1209;
    static constexpr Uint16 kRawProductId = 0x0D15;

    explicit VirtualPad(const char* name, VirtualKind kind = VirtualKind::GameController)
        : name_(name) {
        const bool isRaw = kind == VirtualKind::RawJoystick;
        SDL_VirtualJoystickDesc desc{};
        desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
        desc.type = isRaw ? SDL_JOYSTICK_TYPE_UNKNOWN : SDL_JOYSTICK_TYPE_GAMECONTROLLER;
        desc.naxes = SDL_CONTROLLER_AXIS_MAX;
        desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
        desc.vendor_id = isRaw ? kRawVendorId : kVendorId;
        desc.product_id = isRaw ? kRawProductId : kProductId;
        desc.name = name_;
        desc.userdata = this;
        desc.Rumble = &VirtualPad::onRumble;
        desc.SetLED = &VirtualPad::onLed;
        desc.RumbleTriggers = &VirtualPad::onRumbleTriggers;
        const int index = SDL_JoystickAttachVirtualEx(&desc);
        if (index >= 0) {
            instanceId_ = SDL_JoystickGetDeviceInstanceID(index);
            joystick_ = SDL_JoystickOpen(index);
        }
    }

    ~VirtualPad() {
        if (joystick_ != nullptr) { SDL_JoystickClose(joystick_); }
        for (int i = 0; i < SDL_NumJoysticks(); ++i) {
            if (SDL_JoystickGetDeviceInstanceID(i) == instanceId_) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        }
    }

    VirtualPad(const VirtualPad&) = delete;
    VirtualPad& operator=(const VirtualPad&) = delete;
    VirtualPad(VirtualPad&&) = delete;
    VirtualPad& operator=(VirtualPad&&) = delete;

    bool ok() const { return joystick_ != nullptr; }
    // SDL's own answer for the device, the one the bridge's attach asks.
    bool isGameController() const {
        for (int i = 0; i < SDL_NumJoysticks(); ++i) {
            if (SDL_JoystickGetDeviceInstanceID(i) == instanceId_) {
                return SDL_IsGameController(i) == SDL_TRUE;
            }
        }
        return false;
    }
    QString deviceId() const { return QStringLiteral("sdl:%1").arg(instanceId_); }
    void setRightX(std::int16_t value) const {
        SDL_JoystickSetVirtualAxis(joystick_, SDL_CONTROLLER_AXIS_RIGHTX, value);
    }
    std::uint64_t rumbles() const { return rumbles_.load(std::memory_order_relaxed); }
    // The last rumble SDL handed the pad, low motor in the high half.
    std::uint32_t lastRumble() const { return lastRumble_.load(std::memory_order_relaxed); }
    std::uint64_t leds() const { return leds_.load(std::memory_order_relaxed); }
    // The last colour SDL handed the pad, red in the high byte of the three.
    std::uint32_t lastLed() const { return lastLed_.load(std::memory_order_relaxed); }
    // The last trigger rumble SDL handed the pad, the left motor in the high half.
    std::uint32_t lastTriggerRumble() const {
        return lastTriggerRumble_.load(std::memory_order_relaxed);
    }
    std::uint64_t triggerRumbles() const { return triggerRumbles_.load(std::memory_order_relaxed); }

  private:
    static int SDLCALL onRumble(void* self, Uint16 low, Uint16 high) {
        auto* pad = static_cast<VirtualPad*>(self);
        pad->lastRumble_.store((static_cast<std::uint32_t>(low) << 16) | high,
                               std::memory_order_relaxed);
        pad->rumbles_.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }

    static int SDLCALL onLed(void* self, Uint8 red, Uint8 green, Uint8 blue) {
        auto* pad = static_cast<VirtualPad*>(self);
        pad->lastLed_.store((static_cast<std::uint32_t>(red) << 16) |
                                (static_cast<std::uint32_t>(green) << 8) | blue,
                            std::memory_order_relaxed);
        pad->leds_.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }

    static int SDLCALL onRumbleTriggers(void* self, Uint16 left, Uint16 right) {
        auto* pad = static_cast<VirtualPad*>(self);
        pad->lastTriggerRumble_.store((static_cast<std::uint32_t>(left) << 16) | right,
                                      std::memory_order_relaxed);
        pad->triggerRumbles_.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }

    const char* name_;
    SDL_JoystickID instanceId_ = -1;
    SDL_Joystick* joystick_ = nullptr;
    std::atomic<std::uint64_t> rumbles_{0};
    std::atomic<std::uint32_t> lastRumble_{0};
    std::atomic<std::uint64_t> leds_{0};
    std::atomic<std::uint32_t> lastLed_{0};
    std::atomic<std::uint32_t> lastTriggerRumble_{0};
    std::atomic<std::uint64_t> triggerRumbles_{0};
};

// The objects AppModel owns for the input and feedback paths, wired as AppModel wires them, over
// in-memory settings, the satellite's REST API on a loopback TLS listener and one loopback
// satellite per session.
class HotPathRig {
  public:
    using HandlerFor = std::function<LoopbackSatellite::Handler(int session)>;

    HotPathRig(int sessions, const HandlerFor& handlerFor)
        : settings_(makeSharedSettings()), sessionKey_(derivedSessionKey()), motionRepo_(settings_),
          rumbleRepo_(settings_), motionEnabledStore_(&motionRepo_),
          rumbleEnabledStore_(&rumbleRepo_), featureSettings_(settingsFile(settings_)),
          speakerEngine_(&audioGateway_), bridge_(&processor_, padModels_),
          usbManager_(&usbGateway_, &processor_, nullptr, nullptr),
          store_(std::make_unique<net::ConnectionStore>(settingsFile(settings_))),
          manager_(std::make_unique<net::WifiConnectionManager>(store_.get())),
          hub_(std::make_unique<net::ConnectionHub>(manager_.get(), store_.get())),
          router_(SlotRouter::Dependencies{hub_.get(), manager_.get(), &processor_, &bridge_,
                                           &usbManager_, &motionEnabledStore_, &rumbleEnabledStore_,
                                           &featureSettings_, &speakerEngine_}) {
        bridge_.setAllowSdlVirtualDevicesForTest(true);
        rest_.respond = answerRest;
        for (int i = 0; i < sessions; ++i) {
            satellites_.push_back(std::make_unique<LoopbackSatellite>(sessionKey_, handlerFor(i)));
            models::DiscoveredServer s;
            s.machineId = QStringLiteral("hotpath-%1").arg(i);
            s.ip = QStringLiteral("127.0.0.1");
            s.name = QStringLiteral("Hot path %1").arg(i);
            s.udpPort = satellites_.back()->port();
            s.pairPort = rest_.port();
            s.httpPort = rest_.port();
            store_->setSharedKey(
                QString(static_cast<qsizetype>(wire::kCryptoKeySize * 2), QLatin1Char('1')),
                net::WifiConnection::idFor(s));
            servers_.push_back(s);
        }
        router_.attach();
    }

    // The SDL thread stops first, so no report reaches the router as it goes; then the manager,
    // as in AppModel: its sessions' receive threads read the hub.
    ~HotPathRig() {
        bridge_.stop();
        router_.republish({});
        manager_.reset();
        hub_.reset();
    }

    HotPathRig(const HotPathRig&) = delete;
    HotPathRig& operator=(const HotPathRig&) = delete;
    HotPathRig(HotPathRig&&) = delete;
    HotPathRig& operator=(HotPathRig&&) = delete;

    // Connects every session through the manager's real session PUT and waits until each is live
    // with the rig's feedback handlers installed.
    bool connectAll() {
        for (const auto& s : servers_) {
            manager_->connectTo(s, net::ConnectIntent::UserInitiated);
        }
        const bool live = pumpUntil([this] {
            for (int i = 0; i < sessionCount(); ++i) {
                const auto* conn = connection(i);
                if (conn == nullptr || conn->state() != net::SessionState::Live) { return false; }
            }
            return true;
        });
        if (!live) { return false; }
        for (int i = 0; i < sessionCount(); ++i) {
            router_.installFeedbackHandlers(*connection(i), connectionId(i));
        }
        return true;
    }

    // Binds a slot through the hub and waits for the satellite to have applied it.
    bool bind(const QString& slotId, int session) {
        hub_->bind(slotId, connectionId(session));
        return pumpUntil([this, &slotId, session] {
            return connection(session)->sendTarget(slotId).has_value();
        });
    }

    void unbind(const QString& slotId) { hub_->unbind(slotId); }

    // SDL_TicksInit marks the tick counter started before it reads the frequency, so two threads'
    // first SDL calls can divide by zero: it starts here, before the SDL thread exists.
    bool startBridge(input::pump::PumpPolicy policy = {}) {
        SDL_GetTicks64();
        bridge_.start(policy);
        return pumpUntil([this] { return bridge_.sdlReady(); });
    }

    bool claimDualSense() {
        usbManager_.reconcile();
        return usbGateway_.claimed() &&
               usbManager_.isDirectClaimed(FakeDualSenseGateway::kVendorId,
                                           FakeDualSenseGateway::kProductId);
    }

    int sessionCount() const { return static_cast<int>(servers_.size()); }
    QString connectionId(int session) const {
        return net::WifiConnection::idFor(servers_[static_cast<std::size_t>(session)]);
    }
    net::WifiConnection* connection(int session) const {
        return manager_->get(connectionId(session));
    }
    LoopbackSatellite& satellite(int session) const {
        return *satellites_[static_cast<std::size_t>(session)];
    }

    input::GamepadInputProcessor& processor() { return processor_; }
    input::SDLGamepadBridge& bridge() { return bridge_; }
    SlotRouter& router() { return router_; }
    source::MotionEnabledStore& motionSwitch() { return motionEnabledStore_; }
    source::RumbleEnabledStore& rumbleSwitch() { return rumbleEnabledStore_; }
    FeatureSettings& features() { return featureSettings_; }
    const SlotRouter& router() const { return router_; }
    net::ConnectionHub& hub() { return *hub_; }
    net::WifiConnectionManager& manager() { return *manager_; }
    const FakeDualSenseGateway& usbGateway() const { return usbGateway_; }

  private:
    static std::unique_ptr<QSettings> settingsFile(const std::shared_ptr<QSettings>& shared) {
        return std::make_unique<QSettings>(shared->fileName(), QSettings::IniFormat);
    }

    std::shared_ptr<QSettings> settings_;
    SessionKey sessionKey_;
    repository::MotionPreferenceRepository motionRepo_;
    repository::RumblePreferenceRepository rumbleRepo_;
    source::MotionEnabledStore motionEnabledStore_;
    source::RumbleEnabledStore rumbleEnabledStore_;
    FeatureSettings featureSettings_;
    FakeAudioGateway audioGateway_;
    source::audio::SpeakerPlayoutEngine speakerEngine_;
    input::GamepadInputProcessor processor_;
    controllerdb::PadModelResolver padModels_;
    input::SDLGamepadBridge bridge_;
    FakeDualSenseGateway usbGateway_;
    source::usb::UsbGamepadManager usbManager_;
    FakePairingListener rest_;
    std::unique_ptr<net::ConnectionStore> store_;
    std::unique_ptr<net::WifiConnectionManager> manager_;
    std::unique_ptr<net::ConnectionHub> hub_;
    SlotRouter router_;
    std::vector<std::unique_ptr<LoopbackSatellite>> satellites_;
    std::vector<models::DiscoveredServer> servers_;
};

} // namespace dish::test::hotpath
