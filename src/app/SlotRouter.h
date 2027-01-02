// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Input/GamepadInputProcessor.h"
#include "Network/SatelliteClient.h"
#include "core/audio/PadAudioMatcher.h"
#include "core/diagnostics/PadLanes.h"
#include "core/input/UsbReportParsers.h"
#include "composer/BenchActuators.h"
#include "core/reducer/BenchSurfaces.h"
#include "core/reducer/FeedbackBench.h"
#include "core/reducer/FeedbackRouting.h"
#include "core/thread/GraceEpoch.h"
#include "architecture/TrackedMutex.h"
#include "source/usb/UsbGamepadManager.h"

#include <QHash>
#include <QString>
#include <QStringList>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish {

class FeatureSettings;

namespace input {
class SDLGamepadBridge;
}

namespace net {
class ConnectionHub;
class WifiConnection;
class WifiConnectionManager;
} // namespace net

namespace source {
class MotionEnabledStore;
class RumbleEnabledStore;
namespace audio {
class SpeakerPlayoutEngine;
}
} // namespace source

// Where every pad's reports and mic frames go and where every session's feedback lands, as one
// immutable table the GUI thread builds and publishes and every input, receive and capture thread
// reads without a lock. A reader brackets each use in a grace epoch on a participant of its own (a
// device's index for the thread that publishes that device, a session's own for its receive
// thread, a mic sender's own for its capture thread), so the GUI can retire the table it replaced
// once no bracket holds it. AppModel and the hot-path harness use it alike.
class SlotRouter final : public input::GamepadInputProcessor::InputSink,
                         public composer::BenchActuators {
  public:
    using DeviceIndex = input::GamepadInputProcessor::DeviceIndex;
    using DeviceId = input::GamepadInputProcessor::DeviceId;
    using DeviceState = input::GamepadInputProcessor::DeviceState;
    using MotionSample = input::GamepadInputProcessor::MotionSample;
    using BatterySample = input::GamepadInputProcessor::BatterySample;
    using TouchpadSample = input::GamepadInputProcessor::TouchpadSample;

    struct Dependencies {
        const net::ConnectionHub* hub = nullptr;
        net::WifiConnectionManager* wifi = nullptr;
        input::GamepadInputProcessor* processor = nullptr;
        input::SDLGamepadBridge* bridge = nullptr;
        source::usb::UsbGamepadManager* usbManager = nullptr;
        source::MotionEnabledStore* motionEnabled = nullptr;
        source::RumbleEnabledStore* rumbleEnabled = nullptr;
        FeatureSettings* features = nullptr;
        source::audio::SpeakerPlayoutEngine* speaker = nullptr;
    };

    // What the pad behind a slot can do, by the path it is on.
    struct SlotHardware {
        bool usbDirect = false;
        bool hasMotion = false;
        bool hasLightbar = false;
        bool hasTouchpad = false;
        bool hasRumble = false;
        // SDL drives the trigger motors; no Direct family's writer has them.
        bool hasTriggerRumble = false;
        bool hasTriggerEffects = false;
        bool hasPlayerLeds = false;
        bool hasMicLed = false;
        // SDL_GameControllerSendEffect lands only in SDL's own HIDAPI drivers.
        bool sdlEffects = false;
        // The pad sources the protocol 4 extended-buttons word: the model table
        // for a Direct pad, SDL's mapping for a Standard one.
        bool hasExtendedButtons = false;
        // A Steam Controller's trackpads, which the per-slot pick routes; the model
        // table for a Direct pad, none for a Standard one.
        input::usbparse::SteamTrackpads steamTrackpads = input::usbparse::SteamTrackpads::None;
    };

    // Where a slot bound to a Moonlight host sends, its pad number resolved when it bound, and the
    // host and number its feedback names the pad by.
    struct MoonlightRoutes {
        std::function<void(const DeviceState&)> report;
        std::function<void(const MotionSample&)> motion;
        std::function<void(const BatterySample&)> battery;
        std::function<void(const TouchpadSample&)> touch;
        std::string hostUuid;
        std::uint8_t controllerNumber = 0;
        // True while the host's Moonlight session is live; when omitted, defaults to report !=
        // null.
        std::function<bool()> isLive;
    };

    explicit SlotRouter(const Dependencies& deps);
    ~SlotRouter() override;

    SlotRouter(const SlotRouter&) = delete;
    SlotRouter& operator=(const SlotRouter&) = delete;
    SlotRouter(SlotRouter&&) = delete;
    SlotRouter& operator=(SlotRouter&&) = delete;

    // GUI thread, before any input thread starts: the processor's reports leave through here.
    void attach();
    // GUI thread: a fresh table for the slots on screen; each hot thread reads it from its next
    // report or message on.
    void republish(const QStringList& slotIds);
    // GUI thread, once per session: the handlers its receive thread calls.
    void installFeedbackHandlers(net::WifiConnection& conn, const QString& connectionId);
    // GUI thread: a slot's Moonlight senders, or none (empty routes) to take them away. A slot
    // with a session route sends there and never here.
    void setMoonlightRoutes(const QString& slotId, MoonlightRoutes routes);
    // A Moonlight host's feedback for the pad it calls `controllerNumber`, on the host's control
    // stream thread: routed to the pad's mailbox or its Direct worker, with the user's rumble
    // switch and light-bar setting applied, and no hop through the GUI thread.
    void moonlightRumble(std::string_view hostUuid, std::uint8_t controllerNumber,
                         std::uint16_t strong, std::uint16_t weak);
    void moonlightLightbar(std::string_view hostUuid, std::uint8_t controllerNumber, std::uint8_t r,
                           std::uint8_t g, std::uint8_t b);
    void
    moonlightTriggerEffects(std::string_view hostUuid, std::uint8_t controllerNumber,
                            const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
                            const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right);
    void moonlightPlayerLeds(std::string_view hostUuid, std::uint8_t controllerNumber,
                             std::uint8_t ledMask);

    // seq, the Opus packet and its length; true when the frame was sent.
    using MicSender = std::function<bool(std::uint16_t, const std::uint8_t*, std::size_t)>;
    // One participant per bit of the word that hands them out.
    static constexpr std::size_t kMicSenders = std::numeric_limits<std::uint64_t>::digits;
    // GUI thread: how one slot's mic frames leave its capture thread. Each frame goes where the
    // table the GUI last published routes the slot, read inside a bracket on a participant the
    // sender owns, so one thread at a time calls a sender; the participant comes back when the
    // sender's last copy goes. Empty while kMicSenders are alive. Kept past the router, a sender
    // sends nothing.
    MicSender micSenderForSlot(const QString& slotId) const;

    // GUI thread, answered live: the descriptor's caps and the actuation the GUI starts itself.
    SlotHardware slotHardware(const QString& slotId) const;
    reducer::SlotFeedbackInputs feedbackInputs(const QString& slotId) const;
    audio::PadAudioRoute audioRouteForSlot(const QString& slotId) const;
    // True when the routes changed.
    bool setPadAudioRoutes(std::map<int, audio::PadAudioRoute> routes);
    // With the user's rumble switch applied.
    void deliverRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                       std::uint16_t durationMs);
    void actuateRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                       std::uint16_t durationMs);
    void actuateLightbar(const QString& slotId, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    void
    actuateTriggerEffects(const QString& slotId,
                          const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
                          const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right);
    void actuatePlayerLeds(const QString& slotId, std::uint8_t ledMask);
    void actuateMicLed(const QString& slotId, std::uint8_t state);

    // BenchActuators, GUI thread: the Diagnostics bench's own writes, which go straight to the pad
    // and are never remembered as the owner's. A held surface keeps the owner's values in the
    // slot's ledger until the bench gives it back (core/reducer/BenchSurfaces.h).
    void buzz(const QString& slotId, const reducer::TestBuzz& buzz) override;
    void triggerBuzz(const QString& slotId, const reducer::TestTriggerBuzz& buzz) override;
    void holdSurface(const QString& slotId, reducer::BenchSurface surface) override;
    void writeSurface(const QString& slotId, const reducer::SurfaceWrite& write) override;
    void giveBackSurface(const QString& slotId, reducer::BenchSurface surface) override;
    audio::PadAudioRoute audioRouteFor(const QString& slotId) const override {
        return audioRouteForSlot(slotId);
    }
    // GUI thread: a battery heartbeat for a slot whose reports another thread publishes (a Direct
    // pad's routed battery), sent from the published table under the publishers' lock.
    void sendBattery(const QString& slotId, std::uint8_t level, std::uint8_t status);

    // GUI thread: what came out of one slot's pad, lane by lane, for the support report: every
    // host message the router handed it, whatever the lane's target, one held back by a bench
    // test included. The bench's own writes are not the game's and are not counted.
    // Kept for the router's lifetime, so a route table may point at it.
    diagnostics::LaneSample laneSample(const QString& slotId, diagnostics::OutputLane lane) const;

    // Feedback the receive threads routed to a pad, for the harness.
    std::uint64_t rumblesRouted() const { return rumblesRouted_.load(std::memory_order_relaxed); }
    std::uint64_t lightbarsRouted() const {
        return lightbarsRouted_.load(std::memory_order_relaxed);
    }

    // InputSink, on each device's own thread.
    void report(DeviceIndex index, const DeviceId& id, const DeviceState& state) override;
    void motion(DeviceIndex index, const DeviceId& id, const MotionSample& sample,
                std::uint32_t timestampDeltaUs) override;
    void battery(DeviceIndex index, const DeviceId& id, const BatterySample& sample) override;
    void touchpad(DeviceIndex index, const DeviceId& id, const TouchpadSample& sample) override;
    void zeroAll() override;

  private:
    static constexpr std::size_t kFeedbackKinds = 5;
    static constexpr std::size_t kDeviceParticipants = input::GamepadInputProcessor::kMaxDevices;
    static constexpr std::size_t kSessionParticipants = 64;
    static constexpr std::size_t kMoonlightParticipants = 32;
    static constexpr std::size_t kMoonlightOffset = kDeviceParticipants + kSessionParticipants;
    using Grace =
        thread::GraceEpoch<kDeviceParticipants + kSessionParticipants + kMoonlightParticipants>;

    struct InputRoute {
        std::shared_ptr<net::SatelliteClient> client;
        int controllerIndex = 0;
        bool motion = false;
        bool touchpad = true;
        MoonlightRoutes moonlight;
    };
    struct FeedbackRoute {
        QString connectionId;
        int controllerIndex = -1;
        QString slotId;
        std::array<reducer::FeedbackTarget, kFeedbackKinds> targets{};
        std::optional<source::usb::UsbGamepadManager::DirectTarget> direct;
        // The SDL pad's mailbox, for the Standard path.
        std::optional<DeviceIndex> padIndex;
        bool live = false;
        bool rumbleOn = true;
        bool lightbarOn = true;
        // The slot's lane counters, which outlive every table: recorded on the receive thread.
        diagnostics::PadOutputCounters* counters = nullptr;
        // The slot's ledger of the owner's state surfaces, which outlives every table too.
        reducer::SurfaceLedger* ledger = nullptr;

        reducer::FeedbackTarget target(reducer::FeedbackKind kind) const {
            return targets[static_cast<std::size_t>(kind)];
        }
    };
    struct MoonlightFeedback {
        std::string hostUuid;
        std::uint8_t controllerNumber = 0;
        FeedbackRoute route;
    };
    struct MicRoute {
        std::string slotId;
        std::shared_ptr<net::SatelliteClient> client;
        int controllerIndex = 0;
    };
    struct RouteTable {
        std::array<InputRoute, kDeviceParticipants> inputs;
        std::vector<MicRoute> mics;
        std::vector<FeedbackRoute> feedback;
        std::vector<MoonlightFeedback> moonlightFeedback;
        const FeedbackRoute* feedbackFor(const QString& connectionId,
                                         int controllerIndex = -1) const;
        const FeedbackRoute* moonlightFeedbackFor(std::string_view hostUuid,
                                                  std::uint8_t controllerNumber) const;
        const MicRoute* micFor(const std::string& slotId) const;
    };
    // What the mic senders share with the router and keep past it: the published table's address
    // and the brackets that guard it, with a participant taken for each sender alive.
    struct MicShare {
        thread::GraceEpoch<kMicSenders> grace;
        std::atomic<const RouteTable*> table{nullptr};
        std::atomic<std::uint64_t> taken{0};
    };
    class MicLease;
    struct SessionParticipantShare {
        std::atomic<std::uint64_t> taken{0};
    };
    class SessionParticipantLease;
    class MoonlightReadGuard;

    std::unique_ptr<const RouteTable> build(const QStringList& slotIds) const;
    SlotHardware syntheticHardware(const reducer::DirectPadKey& pad) const;
    SlotHardware sdlHardware(const QString& slotId) const;

    // The receive thread's half: the session's route, read inside a bracket on its participant.
    template <typename Deliver>
    void withFeedbackRoute(std::size_t participant, const QString& connectionId,
                           int controllerIndex, Deliver&& deliver);
    void reclaimStaleSessionParticipants();
    // MoonlightRx's half: the pad's feedback route, read lock-free inside an RCU grace bracket.
    template <typename Deliver>
    void withMoonlightFeedback(std::string_view hostUuid, std::uint8_t controllerNumber,
                               Deliver&& deliver);
    void routeRumble(const FeedbackRoute& route, std::uint16_t strong, std::uint16_t weak,
                     std::uint16_t durationMs);
    void writeRumble(const FeedbackRoute& route, std::uint16_t strong, std::uint16_t weak,
                     std::uint16_t durationMs);
    void stopRouteMotors(const FeedbackRoute& route, bool releaseTriggers);
    void stopLostFeedbackRoutes(const RouteTable& retired, const RouteTable& next);
    void routeLightbar(const FeedbackRoute& route, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    void
    routeTriggerEffects(const FeedbackRoute& route,
                        const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
                        const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right);
    void routePlayerLeds(const FeedbackRoute& route, std::uint8_t ledMask);
    void routeMicLed(const FeedbackRoute& route, std::uint8_t state);
    // The pad's half of each surface, for the owner's value the ledger lets through and for the
    // bench's own: no remembering here.
    void writeLightbar(const FeedbackRoute& route, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    void
    writeTriggerEffects(const FeedbackRoute& route,
                        const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
                        const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right);
    void writePlayerLeds(const FeedbackRoute& route, std::uint8_t ledMask);
    void writeMicLed(const FeedbackRoute& route, std::uint8_t state);
    void writeSurfaceTo(const FeedbackRoute& route, const reducer::SurfaceWrite& write);
    // The GUI's own actuation: the same routing over a route built live for the one slot.
    FeedbackRoute liveRoute(const QString& slotId) const;
    // GUI thread: the slot's counters, made on first use and never dropped.
    diagnostics::PadOutputCounters* countersFor(const QString& slotId) const;
    // GUI thread: the slot's ledger, made on first use and never dropped, like its counters.
    reducer::SurfaceLedger* ledgerFor(const QString& slotId) const;
    // Hot path: one relaxed add and two relaxed stores, never a lock or an allocation.
    static void recordLane(const FeedbackRoute& route, diagnostics::OutputLane lane,
                           std::uint64_t packedValue);

    const Dependencies deps_;
    Grace grace_;
    // Taken by publishers only: the GUI's republish and its battery heartbeat.
    thread::TrackedMutex routesMtx_{"app.routes"};
    std::unique_ptr<const RouteTable> published_;
    std::atomic<const RouteTable*> table_{nullptr};
    const std::shared_ptr<MicShare> mics_ = std::make_shared<MicShare>();
    // GUI thread only: active session leases; each SatelliteClient feedback
    // handler also holds a shared_ptr to its lease so the GraceEpoch bit is
    // only released after ClientReaper finishes destroying the retired
    // SatelliteClient and joining its receive thread.
    const std::shared_ptr<SessionParticipantShare> sessionShare_ =
        std::make_shared<SessionParticipantShare>();
    QHash<QString, std::shared_ptr<const SessionParticipantLease>> sessionParticipants_;
    // The matcher's answer, written and read on the GUI thread.
    mutable thread::TrackedMutex audioRoutesMtx_{"app.audioRoutes"};
    std::map<int, audio::PadAudioRoute> padAudioRoutes_;
    // GUI thread only, like the tables it fills, so no lock: the receive threads reach a slot's
    // counters through the route they already hold, and an entry is never dropped while the router
    // lives, so that pointer cannot dangle.
    mutable std::map<QString, std::unique_ptr<diagnostics::PadOutputCounters>> padCounters_;
    mutable std::map<QString, std::unique_ptr<reducer::SurfaceLedger>> padLedgers_;
    std::atomic<std::uint64_t> rumblesRouted_{0};
    std::atomic<std::uint64_t> lightbarsRouted_{0};
    // GUI thread only: copied into every published RouteTable so input and
    // MoonlightRx threads read both input senders and feedback routes lock-free
    // under GraceEpoch.
    QStringList lastSlotIds_;
    std::map<std::string, MoonlightRoutes, std::less<>> moonlightRoutes_;
    std::atomic<std::uint64_t> moonlightTaken_{0};
};

} // namespace dish
