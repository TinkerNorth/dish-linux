// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The laws count TrackedMutex only. The producers' turn flags in OutputMailbox and SurfaceLedger
// are not one and are not counted: CONTRIBUTING.md ("Touching the hot path") allows them and says
// what bounds them, and test_bench_surfaces pins that the ledger's readers take no turn.

#include "HotPathRig.h"
#include "MoonlightFakeHost.h"

#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightRtp.h"
#include "core/moonlight/MoonlightSessionMachine.h"
#include "core/moonlight/MoonlightTelemetry.h"
#include "core/moonlight/MoonlightTouchDiffer.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerLink.h"
#include "architecture/TrackedMutex.h"
#include "repository/MoonlightHostRepository.h"
#include "source/audio/AudioDeviceGateway.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/input/GamepadNavBridge.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/moonlight/MoonlightMediaReceiver.h"
#include "source/moonlight/MoonlightSession.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/ScreenMediaReceiver.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"

#include <catch2/catch_test_macros.hpp>

#include <opus/opus.h>
#include <sodium.h>
#include <unistd.h>

#include <QSslSocket>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace dt = dish::thread;
namespace hp = dish::test::hotpath;
namespace lockstats = dish::thread::lockstats;

using namespace std::chrono_literals;

enum class Allowance : std::uint8_t { ByDesign, Debt };

constexpr const char* allowanceName(Allowance why) {
    return why == Allowance::ByDesign ? "by design" : "debt";
}

struct LockName {
    const char* lock;
    Allowance why;
};

struct LockPair {
    const char* first;
    const char* second;
    Allowance why;
};

// The ratchet. Each list is exactly what today's code does: a lock that appears and is not listed
// fails, and so does a listed lock that no longer appears. The hot-path work deletes entries.

constexpr std::array<LockName, 0> kSdlInputMayAcquire{};

constexpr std::array<LockName, 0> kUsbReaderMayAcquire{};

constexpr std::array<LockName, 0> kReceiveMayAcquire{};

constexpr std::array<LockName, 0> kAudioCaptureMayAcquire{};

constexpr std::array<LockName, 0> kMoonlightRxMayAcquire{};

constexpr std::array<LockName, 0> kMediaReceiveMayAcquire{};

constexpr std::array<LockName, 0> kVideoDecodeMayAcquire{};

constexpr std::array<LockName, 0> kScreenAudioMayAcquire{};

constexpr std::array<LockName, 0> kPlayoutMayAcquire{};

// The Linux sendto is MSG_DONTWAIT and carries no marker, and a Direct pad's
// hidraw output writer is single-writer with zero locks across blocking I/O.
constexpr std::array<LockPair, 0> kBlockingMayHold{};

constexpr std::array<LockPair, 0> kOrderMayNest{};

constexpr auto kTick = 1ms;
constexpr auto kMicPeriod = 20ms;
constexpr auto kFeedbackPeriod = 10ms;
constexpr auto kGuiPeriod = 100ms;
constexpr auto kMinRun = 1s;
constexpr int kRunLimitMs = 30'000;
constexpr std::uint32_t kLightbarEvery = 10;
constexpr std::uint32_t kSpeakerEvery = 2;
constexpr std::uint64_t kEnoughInput = 300;
constexpr std::uint64_t kEnoughMotion = 30;
constexpr std::uint64_t kEnoughFeedback = 50;
constexpr std::uint64_t kEnoughLightbars = 5;
constexpr std::uint64_t kEnoughMic = 10;
constexpr std::uint64_t kEnoughPadRumbles = 5;
constexpr std::uint64_t kEnoughWrites = 20;
constexpr int kStickBase = 4096;
constexpr std::uint32_t kStickSteps = 1000;
constexpr int kStickStride = 16;
constexpr std::uint32_t kRumbleBase = 0x4000;
constexpr std::uint32_t kRumbleSteps = 64;
constexpr std::size_t kMicBytes = 60;
constexpr std::uint8_t kOpusFill = 0xF8;

using NameSet = std::set<std::string>;
using PairSet = std::set<std::pair<std::string, std::string>>;

// What the loopback satellite of one session saw, counted on its receive thread.
struct Tally {
    std::atomic<std::uint64_t> input{0};
    std::atomic<std::uint64_t> motion{0};
    std::atomic<std::uint64_t> touchpad{0};
    std::atomic<std::uint64_t> battery{0};
    std::atomic<std::uint64_t> mic{0};
    std::atomic<std::uint64_t> pings{0};
};

hp::LoopbackSatellite::Handler countInto(Tally& tally) {
    return [&tally](std::uint16_t msgType, const std::uint8_t* /*body*/, std::size_t /*len*/,
                    hp::Clock::time_point /*arrived*/) {
        switch (msgType) {
        case dish::proto::kMsgInput:
            tally.input.fetch_add(1);
            break;
        case dish::proto::kMsgMotion:
            tally.motion.fetch_add(1);
            break;
        case dish::proto::kMsgTouchpad:
            tally.touchpad.fetch_add(1);
            break;
        case dish::proto::kMsgBattery:
            tally.battery.fetch_add(1);
            break;
        case dish::proto::kMsgMicAudio:
            tally.mic.fetch_add(1);
            break;
        case dish::proto::kMsgHeartbeat:
            tally.pings.fetch_add(1);
            break;
        default:
            break;
        }
    };
}

// One thread, named for the role it plays, running `step` once per period until destroyed.
class Worker {
  public:
    Worker(dt::ThreadRole role, std::chrono::milliseconds period,
           std::function<void(std::uint32_t)> step)
        : thread_([this, role, period, work = std::move(step)] {
              const dt::ScopedThreadRole named(role);
              for (std::uint32_t tick = 0; !stop_.load(); ++tick) {
                  work(tick);
                  std::this_thread::sleep_for(period);
              }
          }) {}

    ~Worker() {
        stop_.store(true);
        if (thread_.joinable()) { thread_.join(); }
    }

    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    Worker(Worker&&) = delete;
    Worker& operator=(Worker&&) = delete;

  private:
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

std::int16_t stickValue(std::uint32_t tick) {
    return static_cast<std::int16_t>(kStickBase +
                                     static_cast<int>(tick % kStickSteps) * kStickStride);
}

dish::source::usb::UsbReport movingFingerReport(std::uint32_t tick) {
    auto report = hp::dualSenseReport(stickValue(tick));
    report.finger0X = stickValue(tick);
    return report;
}

bool padPresent(const dish::input::SDLGamepadBridge& bridge, const QString& id) {
    const auto devices = bridge.devices();
    return std::any_of(
        devices.begin(), devices.end(),
        [&id](const dish::input::SDLGamepadBridge::Device& d) { return d.id == id; });
}

// The satellite's side of every session at once: rumble each tick, a light-bar colour and a
// speaker frame every few, all addressed to the session's one controller. The strength moves each
// tick because SDL drops a rumble equal to the one in force and only resends it every 2 s.
void sendFeedback(hp::HotPathRig& rig, std::uint32_t tick) {
    std::array<std::uint8_t, 7> rumble{0, 0, 0, 0x20, 0x00, 0x00, 0x64};
    hp::writeBe16(rumble.data() + 1,
                  static_cast<std::uint16_t>(kRumbleBase + (tick % kRumbleSteps)));
    const std::array<std::uint8_t, 4> lightbar{0, static_cast<std::uint8_t>(tick), 0x10, 0x80};
    std::array<std::uint8_t, 4> speaker{0, 0, 0, kOpusFill};
    hp::writeBe16(speaker.data() + 1, static_cast<std::uint16_t>(tick));
    for (int s = 0; s < rig.sessionCount(); ++s) {
        hp::LoopbackSatellite& satellite = rig.satellite(s);
        satellite.sendToDish(dish::proto::kMsgRumble, rumble.data(), rumble.size());
        if (tick % kLightbarEvery == 0) {
            satellite.sendToDish(dish::proto::kMsgLightbar, lightbar.data(), lightbar.size());
        }
        if (tick % kSpeakerEvery == 0) {
            satellite.sendToDish(dish::proto::kMsgSpeakerAudio, speaker.data(), speaker.size());
        }
    }
}

// The GUI thread's share while a pad plays: the rebuild's routing republish and twin set, the
// device list, and the inspector's and the rate sampler's reads. Answers how much it read.
std::size_t guiTick(hp::HotPathRig& rig, const QStringList& slotIds) {
    rig.router().republish(slotIds);
    rig.bridge().setSuppressedDeviceIds({});
    auto read = static_cast<std::size_t>(rig.bridge().devices().size());
    for (const QString& slot : slotIds) {
        const std::string id = slot.toStdString();
        if (rig.processor().inspect(id).wire.has_value()) { ++read; }
        if (rig.processor().inputCounters(id).gamepadEvents > 0) { ++read; }
    }
    return read;
}

struct LawRun {
    lockstats::Snapshot snap;
    std::string failed;
};

struct Progress {
    const std::array<Tally, 2>& tallies;
    const hp::HotPathRig& rig;
    const hp::VirtualPad& pad;

    bool enough() const {
        return tallies[0].input.load() >= kEnoughInput && tallies[1].input.load() >= kEnoughInput &&
               tallies[1].motion.load() >= kEnoughMotion &&
               tallies[1].touchpad.load() >= kEnoughInput && tallies[0].mic.load() >= kEnoughMic &&
               tallies[0].pings.load() > 0 && tallies[1].pings.load() > 0 &&
               rig.satellite(0).acksSent() > 0 && rig.satellite(1).acksSent() > 0 &&
               pad.rumbles() >= kEnoughPadRumbles && rig.usbGateway().writes() >= kEnoughWrites &&
               rig.router().rumblesRouted() >= kEnoughFeedback &&
               rig.router().lightbarsRouted() >= kEnoughLightbars;
    }
};

// Every role at once over the real objects: the SDL thread on a virtual pad, a raw-HID read
// thread, two sessions' receive and heartbeat threads fed by loopback satellites, the mic, and the
// GUI's periodic reads. The snapshot covers the whole life: attach, steady state and teardown.
LawRun runTheHotPathsTogether() {
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    lockstats::reset();
    LawRun run;
    std::array<Tally, 2> tallies;
    {
        hp::HotPathRig rig(2, [&tallies](int session) {
            return countInto(tallies[static_cast<std::size_t>(session)]);
        });
        if (!rig.startBridge()) {
            run.failed = "the SDL thread never initialised SDL";
            return run;
        }
        QString padId;
        {
            const hp::VirtualPad pad("Lock law pad");
            padId = pad.deviceId();
            if (!pad.ok() || !hp::pumpUntil([&] { return padPresent(rig.bridge(), padId); })) {
                run.failed = "the bridge never opened the virtual pad";
                return run;
            }
            if (!rig.claimDualSense()) {
                run.failed = "the USB manager never claimed the DualSense";
                return run;
            }
            if (!rig.connectAll()) {
                run.failed = "a session never went live";
                return run;
            }
            const QString usbSlot = hp::FakeDualSenseGateway::slotId();
            if (!rig.bind(padId, 0) || !rig.bind(usbSlot, 1)) {
                run.failed = "a slot was never applied";
                return run;
            }
            const QStringList slotIds{padId, usbSlot};
            rig.router().republish(slotIds);
            const auto mic = rig.router().micSenderForSlot(padId);
            if (!mic) {
                run.failed = "the bound pad has no mic sender";
                return run;
            }
            const Progress progress{tallies, rig, pad};
            std::size_t guiReads = 0;
            {
                const Worker stimulus(dt::ThreadRole::Other, kTick, [&pad](std::uint32_t tick) {
                    pad.setRightX(stickValue(tick));
                });
                const Worker reader(dt::ThreadRole::UsbReader, kTick, [&rig](std::uint32_t tick) {
                    rig.usbGateway().deliver(movingFingerReport(tick));
                });
                const Worker capture(
                    dt::ThreadRole::AudioCapture, kMicPeriod, [&mic](std::uint32_t tick) {
                        const std::array<std::uint8_t, kMicBytes> opus{kOpusFill};
                        mic(static_cast<std::uint16_t>(tick), opus.data(), opus.size());
                    });
                const Worker satellites(dt::ThreadRole::Other, kFeedbackPeriod,
                                        [&rig](std::uint32_t tick) { sendFeedback(rig, tick); });
                const auto started = hp::Clock::now();
                const bool done = hp::pumpUntil(
                    [&] {
                        guiReads += guiTick(rig, slotIds);
                        std::this_thread::sleep_for(kGuiPeriod);
                        return hp::Clock::now() - started >= kMinRun && guiReads > 0 &&
                               progress.enough();
                    },
                    kRunLimitMs);
                if (!done) { run.failed = "the run never reached every path"; }
            }
        }
        if (!hp::pumpUntil([&] { return !padPresent(rig.bridge(), padId); })) {
            run.failed = "the bridge never closed the detached pad";
        }
    }
    run.snap = lockstats::snapshot();
    return run;
}

NameSet acquiredBy(const lockstats::Snapshot& snap, dt::ThreadRole role) {
    NameSet names;
    for (const lockstats::LockStats& lock : snap.locks) {
        if (lock.role(role).touched()) { names.insert(lock.name); }
    }
    return names;
}

PairSet pairsOf(const std::vector<lockstats::NamePair>& pairs) {
    PairSet out;
    for (const lockstats::NamePair& pair : pairs) { out.insert({pair.first, pair.second}); }
    return out;
}

std::string joined(const NameSet& names) {
    std::ostringstream out;
    for (const std::string& name : names) { out << name << ' '; }
    return out.str();
}

std::string joined(const std::vector<std::string>& names) {
    std::ostringstream out;
    for (const std::string& name : names) { out << name << ' '; }
    return out.str();
}

std::string joined(const PairSet& pairs) {
    std::ostringstream out;
    for (const auto& [first, second] : pairs) { out << '(' << first << ", " << second << ") "; }
    return out.str();
}

void expectExactly(const std::string& law, const NameSet& observed,
                   std::span<const LockName> listed) {
    INFO(law << " observed: " << joined(observed));
    NameSet names;
    for (const LockName& entry : listed) { names.insert(entry.lock); }
    for (const std::string& lock : observed) {
        if (names.count(lock) == 0) { FAIL_CHECK(law << ": " << lock << " is not on the list"); }
    }
    for (const LockName& entry : listed) {
        if (observed.count(entry.lock) == 0) {
            FAIL_CHECK(law << ": " << entry.lock << " (" << allowanceName(entry.why)
                           << ") is listed but no longer observed; delete it");
        }
    }
    CHECK(observed.size() == listed.size());
}

void expectExactly(const std::string& law, const PairSet& observed,
                   std::span<const LockPair> listed) {
    INFO(law << " observed: " << joined(observed));
    PairSet pairs;
    for (const LockPair& entry : listed) { pairs.insert({entry.first, entry.second}); }
    for (const auto& [first, second] : observed) {
        if (pairs.count({first, second}) == 0) {
            FAIL_CHECK(law << ": (" << first << ", " << second << ") is not on the list");
        }
    }
    for (const LockPair& entry : listed) {
        if (observed.count({entry.first, entry.second}) == 0) {
            FAIL_CHECK(law << ": (" << entry.first << ", " << entry.second << ") ("
                           << allowanceName(entry.why)
                           << ") is listed but no longer observed; delete it");
        }
    }
    CHECK(observed.size() == listed.size());
}

bool findCycle(const PairSet& edges, std::vector<std::string>& cycle) {
    std::map<std::string, std::vector<std::string>> next;
    for (const auto& [from, to] : edges) { next[from].push_back(to); }
    std::map<std::string, int> state;
    std::vector<std::string> path;
    std::function<bool(const std::string&)> visit = [&](const std::string& node) {
        state[node] = 1;
        path.push_back(node);
        for (const std::string& to : next[node]) {
            if (state[to] == 1) {
                cycle.assign(std::find(path.begin(), path.end(), to), path.end());
                cycle.push_back(to);
                return true;
            }
            if (state[to] == 0 && visit(to)) { return true; }
        }
        path.pop_back();
        state[node] = 2;
        return false;
    };
    for (const auto& [from, to] : edges) {
        if (state[from] == 0 && visit(from)) { return true; }
    }
    return false;
}

LawRun wiredRun() {
    LawRun run = runTheHotPathsTogether();
    INFO(run.failed);
    REQUIRE(run.failed.empty());
    REQUIRE(run.snap.overflows == 0U);
    return run;
}

dish::SlotRouter::MoonlightRoutes
moonlightRoutesForSession(dish::source::moon::MoonlightSession* session,
                          const std::string& hostUuid, std::uint8_t pad) {
    dish::SlotRouter::MoonlightRoutes routes;
    routes.hostUuid = hostUuid;
    routes.controllerNumber = pad;
    routes.report = [session, pad](const dish::input::GamepadInputProcessor::DeviceState& s) {
        session->sendControllerState(pad, s.wButtons, s.lt, s.rt, s.lx, s.ly, s.rx, s.ry);
    };
    routes.motion = [session, pad](const dish::input::GamepadInputProcessor::MotionSample& m) {
        session->sendMotion(pad, dish::moonproto::kMotionGyroscope,
                            dish::moonlight::gyroDegS(m.gyroX), dish::moonlight::gyroDegS(m.gyroY),
                            dish::moonlight::gyroDegS(m.gyroZ));
        session->sendMotion(
            pad, dish::moonproto::kMotionAcceleration, dish::moonlight::accelMs2(m.accelX),
            dish::moonlight::accelMs2(m.accelY), dish::moonlight::accelMs2(m.accelZ));
    };
    routes.battery = [session, pad](const dish::input::GamepadInputProcessor::BatterySample& b) {
        session->sendBattery(pad, dish::moonlight::batteryStateFromSatelliteStatus(b.status),
                             dish::moonlight::batteryPercentage(b.level));
    };
    routes.touch = [session, pad](const dish::input::GamepadInputProcessor::TouchpadSample& s) {
        dish::moonlight::TouchFinger f0;
        f0.active = s.finger0Active;
        f0.id = s.finger0Id;
        f0.x = dish::moonlight::touchNorm(s.finger0X);
        f0.y = dish::moonlight::touchNorm(s.finger0Y);
        dish::moonlight::TouchFinger f1;
        f1.active = s.finger1Active;
        f1.id = s.finger1Id;
        f1.x = dish::moonlight::touchNorm(s.finger1X);
        f1.y = dish::moonlight::touchNorm(s.finger1Y);
        session->sendTouchFrame(pad, f0, f1, s.buttonPressed);
    };
    return routes;
}

// Drives an SDL pad and a Direct DualSense over a real Moonlight session against
// FakeMoonlightHost while the host sends rumble feedback on MoonlightRx and the
// GUI republishes routes, proving zero hot-path locks on SdlInput, UsbReader,
// and MoonlightRx.
LawRun runMoonlightHotPathsTogether() {
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    lockstats::reset();
    LawRun run;
    {
        dish::test::FakeMoonlightHost host;
        const QString hostId = QStringLiteral("lock-law-moonlight-host");
        host.uniqueId = hostId;
        if (!host.listening()) {
            run.failed = "FakeMoonlightHost failed to bind loopback sockets";
            return run;
        }
        auto moonSettings = dish::test::makeSharedSettings();
        dish::test::seedClientIdentity(*moonSettings);
        dish::repository::MoonlightHostRepository repo(moonSettings);
        dish::repository::MoonlightHost stored;
        stored.uuid = hostId;
        stored.name = QStringLiteral("Lock Law Host");
        stored.address = QStringLiteral("127.0.0.1");
        stored.httpPort = host.httpPort();
        stored.httpsPort = host.httpsPort();
        stored.serverCertPem = host.certPem();
        repo.upsert(stored);

        hp::HotPathRig rig(0, [](int) { return hp::LoopbackSatellite::Handler{}; });
        dish::source::moon::MoonlightManager moonManager(moonSettings);
        moonManager.setRumbleSink([&rig](const std::string& uuid, std::uint8_t number,
                                         std::uint16_t strong, std::uint16_t weak) {
            rig.router().moonlightRumble(uuid, number, strong, weak);
        });
        moonManager.setLedSink(
            [&rig](const std::string& uuid, std::uint8_t number, std::uint8_t r, std::uint8_t g,
                   std::uint8_t b) { rig.router().moonlightLightbar(uuid, number, r, g, b); });
        if (!rig.startBridge()) {
            run.failed = "the SDL thread never initialised SDL";
            return run;
        }

        QString padId;
        {
            const hp::VirtualPad pad("Moonlight lock law pad");
            padId = pad.deviceId();
            if (!pad.ok() || !hp::pumpUntil([&] { return padPresent(rig.bridge(), padId); })) {
                run.failed = "the bridge never opened the Moonlight virtual pad";
                return run;
            }
            if (!rig.claimDualSense()) {
                run.failed = "the USB manager never claimed the Moonlight DualSense";
                return run;
            }
            const QString usbSlot = hp::FakeDualSenseGateway::slotId();
            dish::moonlight::SourceCapabilities caps;
            caps.rumble = true;
            caps.touchpad = true;
            caps.lightbar = true;
            caps.motion = true;
            caps.battery = true;
            const auto num0 = moonManager.bindController(
                padId, hostId, dish::moonproto::kControllerTypeXbox, caps);
            const auto num1 = moonManager.bindController(usbSlot, hostId,
                                                         dish::moonproto::kControllerTypePs, caps);
            if (!num0.has_value() || !num1.has_value()) {
                run.failed = "Moonlight manager refused controller bindings";
                return run;
            }
            auto* session = moonManager.session(hostId);
            if (session == nullptr || !hp::pumpUntil([&] {
                    const auto phase = session->machineState().phase;
                    return phase == dish::moonlight::SessionPhase::Streaming &&
                           host.padType(*num1) == dish::moonproto::kControllerTypePs &&
                           session->motionRequested(*num1, dish::moonproto::kMotionGyroscope);
                })) {
                run.failed = "Moonlight session never reached Streaming with motion subscription";
                return run;
            }

            const std::string hostIdStd = hostId.toStdString();
            rig.router().setMoonlightRoutes(padId,
                                            moonlightRoutesForSession(session, hostIdStd, *num0));
            rig.router().setMoonlightRoutes(usbSlot,
                                            moonlightRoutesForSession(session, hostIdStd, *num1));
            const QStringList slotIds{padId, usbSlot};
            rig.router().republish(slotIds);

            std::size_t guiReads = 0;
            {
                const Worker stimulus(dt::ThreadRole::Other, kTick, [&pad](std::uint32_t tick) {
                    pad.setRightX(stickValue(tick));
                });
                const Worker reader(dt::ThreadRole::UsbReader, kTick, [&rig](std::uint32_t tick) {
                    rig.usbGateway().deliver(movingFingerReport(tick));
                });
                const Worker hostFeedback(dt::ThreadRole::Other, kFeedbackPeriod,
                                          [&host, n0 = *num0, n1 = *num1](std::uint32_t tick) {
                                              const std::uint16_t target =
                                                  (tick % 2U == 0U) ? n0 : n1;
                                              const auto low = static_cast<std::uint16_t>(
                                                  kRumbleBase + (tick % kRumbleSteps));
                                              host.sendRumble(target, low, 0x2000);
                                          });

                const auto enoughMoonlight = [&] {
                    const auto packets = host.controlPackets();
                    std::uint64_t multi = 0;
                    std::uint64_t motion = 0;
                    std::uint64_t touch = 0;
                    for (const auto& pkt : packets) {
                        if (pkt.inputType == dish::moonproto::kInputControllerMulti) { ++multi; }
                        if (pkt.inputType == dish::moonproto::kInputControllerMotion) { ++motion; }
                        if (pkt.inputType == dish::moonproto::kInputControllerTouch) { ++touch; }
                    }
                    return multi >= kEnoughInput && motion >= kEnoughMotion &&
                           touch >= kEnoughFeedback && pad.rumbles() >= kEnoughPadRumbles &&
                           rig.usbGateway().writes() >= kEnoughWrites;
                };

                const auto started = hp::Clock::now();
                const bool done = hp::pumpUntil(
                    [&] {
                        guiReads += guiTick(rig, slotIds);
                        std::this_thread::sleep_for(kGuiPeriod);
                        return hp::Clock::now() - started >= kMinRun && guiReads > 0 &&
                               enoughMoonlight();
                    },
                    kRunLimitMs);
                if (!done) { run.failed = "the Moonlight run never reached every path"; }
            }

            rig.router().setMoonlightRoutes(padId, {});
            rig.router().setMoonlightRoutes(usbSlot, {});
            rig.router().republish({});
            moonManager.unbindController(padId);
            moonManager.unbindController(usbSlot);
        }
        if (!hp::pumpUntil([&] { return !padPresent(rig.bridge(), padId); })) {
            run.failed = "the bridge never closed the Moonlight virtual pad";
        }
    }
    run.snap = lockstats::snapshot();
    return run;
}

} // namespace

TEST_CASE("lock law 1: the SDL input thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("SdlInput law", acquiredBy(run.snap, dt::ThreadRole::SdlInput),
                  kSdlInputMayAcquire);
}

TEST_CASE("lock law 2: the raw-HID read thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("UsbReader law", acquiredBy(run.snap, dt::ThreadRole::UsbReader),
                  kUsbReaderMayAcquire);
}

TEST_CASE("lock law 3: the receive thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("Receive law", acquiredBy(run.snap, dt::ThreadRole::Receive), kReceiveMayAcquire);
}

TEST_CASE("lock law 4: the locks held across a blocking call are exactly today's",
          "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("blocking law", pairsOf(run.snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 5: every nesting edge is today's, and the order has no cycle",
          "[lockstats][laws]") {
    const LawRun run = wiredRun();
    const PairSet edges = pairsOf(run.snap.edges);
    std::vector<std::string> cycle;
    const bool cyclic = findCycle(edges, cycle);
    INFO("cycle: " << joined(cycle));
    CHECK_FALSE(cyclic);
    expectExactly("order law", edges, kOrderMayNest);
}

TEST_CASE("lock law 6: the mic capture thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("AudioCapture law", acquiredBy(run.snap, dt::ThreadRole::AudioCapture),
                  kAudioCaptureMayAcquire);
}

TEST_CASE("lock law 7: Moonlight hot paths take zero locks on SdlInput, UsbReader and MoonlightRx",
          "[lockstats][laws][moonlight]") {
    if (!QSslSocket::supportsSsl()) { SKIP("no TLS backend for the fixture host"); }
    const LawRun run = runMoonlightHotPathsTogether();
    INFO(run.failed);
    REQUIRE(run.failed.empty());
    REQUIRE(run.snap.overflows == 0U);
    expectExactly("Moonlight SdlInput law", acquiredBy(run.snap, dt::ThreadRole::SdlInput),
                  kSdlInputMayAcquire);
    expectExactly("Moonlight UsbReader law", acquiredBy(run.snap, dt::ThreadRole::UsbReader),
                  kUsbReaderMayAcquire);
    expectExactly("MoonlightRx law", acquiredBy(run.snap, dt::ThreadRole::MoonlightRx),
                  kMoonlightRxMayAcquire);
    expectExactly("Moonlight blocking law", pairsOf(run.snap.blocking), kBlockingMayHold);
    const PairSet edges = pairsOf(run.snap.edges);
    std::vector<std::string> cycle;
    const bool cyclic = findCycle(edges, cycle);
    INFO("cycle: " << joined(cycle));
    CHECK_FALSE(cyclic);
    expectExactly("Moonlight order law", edges, kOrderMayNest);
}

TEST_CASE("lock law 8: Protocol 6 media hot paths take zero locks on MediaReceive, VideoDecode and "
          "ScreenAudio",
          "[lockstats][laws][screen]") {
    namespace scr = dish::screen;
    namespace sscr = dish::source::screen;

    REQUIRE(sodium_init() >= 0);
    lockstats::reset();

    const int rxSock = sscr::openMediaSocket();
    const int txSock = sscr::openMediaSocket();
    REQUIRE(rxSock >= 0);
    REQUIRE(txSock >= 0);

    const auto txPeer = sscr::makeIpv4Peer("127.0.0.1", sscr::mediaSocketPort(txSock));
    const auto rxPeer = sscr::makeIpv4Peer("127.0.0.1", sscr::mediaSocketPort(rxSock));
    REQUIRE(txPeer.has_value());
    REQUIRE(rxPeer.has_value());

    scr::PairingKey pairing{};
    pairing.fill(0x19U);
    scr::StreamSalt streamSalt{};
    streamSalt.fill(0x28U);
    scr::ViewerSalt viewerSalt;
    std::fill_n(viewerSalt.data(), viewerSalt.size(), std::uint8_t{0x37U});
    constexpr std::uint32_t kStreamId = 0x51C00108U;

    scr::StreamKeys keys;
    keys.up = scr::deriveMediaKey(pairing, streamSalt, viewerSalt, scr::Direction::ClientToHost,
                                  kStreamId);
    keys.down = scr::deriveMediaKey(pairing, streamSalt, viewerSalt, scr::Direction::HostToClient,
                                    kStreamId);

    scr::StreamOffer offer;
    offer.streamId = kStreamId;
    offer.cipher = scr::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 65536U;
    offer.reportEveryFrames = 1U;
    offer.frameIntervalUs = 16'667U;

    scr::StreamClock clock;
    scr::DecoderLink decLink;
    decLink.takesKeyframe.store(true, std::memory_order_release);
    scr::SoundLink sndLink;
    scr::ViewerCounters counters;
    scr::ScreenTelemetryMailbox telemetryMailbox;
    sscr::VideoFrameExchange exchange;

    sscr::ScreenAudioOutput audioOut(sndLink);
    REQUIRE(audioOut.start(/*headlessManual=*/true));

    const sscr::VideoCapabilities caps = sscr::probeVideoCapabilities();
    const sscr::ProbedVideoCodec* h264 = caps.find(sscr::VideoCodecId::H264);
    const bool hasSwH264 =
        h264 != nullptr && std::find(h264->backends.begin(), h264->backends.end(),
                                     sscr::DecoderBackend::Software) != h264->backends.end();

    std::unique_ptr<sscr::ScreenVideoDecoder> decoder;
    if (hasSwH264) {
        sscr::ScreenVideoDecoder::Callbacks decCbs;
        decoder = std::make_unique<sscr::ScreenVideoDecoder>(
            sscr::VideoCodecId::H264,
            std::vector<sscr::DecoderBackend>{sscr::DecoderBackend::Software}, 60U, decLink, clock,
            exchange, decCbs);
        REQUIRE(decoder->start());
    }

    struct WakeCtx {
        sscr::ScreenVideoDecoder* dec;
        sscr::ScreenAudioOutput* aud;
    } wakeCtx{decoder.get(), &audioOut};

    sscr::ScreenMediaReceiver::Wakes wakes;
    wakes.context = &wakeCtx;
    wakes.frameReady = [](void* c) {
        auto* ctx = static_cast<WakeCtx*>(c);
        if (ctx->dec != nullptr) { ctx->dec->wake(); }
    };
    wakes.soundReady = [](void* c) { static_cast<WakeCtx*>(c)->aud->wake(); };

    sscr::ScreenMediaReceiver receiver(rxSock, *txPeer, offer, keys, clock, decLink, sndLink,
                                       counters, wakes);
    REQUIRE(receiver.start());

    scr::MediaSeal hostDown;
    REQUIRE(hostDown.arm(scr::MediaCipher::ChaCha20Poly1305, keys.down, kStreamId));

    int opusErr = 0;
    OpusEncoder* opusEnc = opus_encoder_create(static_cast<opus_int32>(scr::kSoundRateHz),
                                               static_cast<int>(scr::kSoundChannels),
                                               OPUS_APPLICATION_RESTRICTED_LOWDELAY, &opusErr);
    REQUIRE(opusEnc != nullptr);
    REQUIRE(opusErr == OPUS_OK);

    // Valid 16x16 H.264 Baseline Annex-B I_PCM IDR frame.
    std::vector<std::uint8_t> h264Frame = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x0A, 0xDD, 0xC4, 0x00, 0x00, 0x00, 0x01,
        0x68, 0xCE, 0x38, 0x80, 0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x86, 0x80,
    };
    h264Frame.insert(h264Frame.end(), 256U, 0x80U);
    h264Frame.insert(h264Frame.end(), 64U, 0x60U);
    h264Frame.insert(h264Frame.end(), 64U, 0xA0U);
    h264Frame.push_back(0x80U);

    std::array<std::int16_t, scr::kSoundPacketFrames * scr::kSoundChannels> silentPcm{};
    std::array<std::uint8_t, 256> opusPkt{};
    const int opusLen =
        opus_encode(opusEnc, silentPcm.data(), static_cast<int>(scr::kSoundPacketFrames),
                    opusPkt.data(), static_cast<opus_int32>(opusPkt.size()));
    REQUIRE(opusLen > 0);

    std::atomic<std::uint64_t> audioCallbacks{0};
    std::uint64_t framesConsumed = 0U;
    {
        const Worker audioPull(dt::ThreadRole::ScreenAudio, 5ms, [&](std::uint32_t) {
            std::array<std::int16_t, scr::kSoundPacketFrames * scr::kSoundChannels> outPcm{};
            audioOut.pullSamples(outPcm.data(), scr::kSoundPacketFrames);
            audioCallbacks.fetch_add(1, std::memory_order_relaxed);
        });

        std::uint64_t pktNo = 1ULL;
        std::array<std::uint8_t, 1500> inner{};
        std::array<std::uint8_t, 1600> dgram{};

        // Send a D-95 0x07 CURSOR downlink packet over the sealed lane.
        scr::CursorMessage cur;
        cur.visible = true;
        cur.shapeGen = 7U;
        cur.x = 640;
        cur.y = 360;
        const std::size_t cOff = scr::encodeCursor(cur, inner);
        REQUIRE(cOff == scr::kCursorHeaderBytes);
        const std::size_t cLen = hostDown.seal(pktNo++, inner.data(), cOff, dgram.data());
        const ssize_t cSent =
            ::sendto(txSock, dgram.data(), cLen, 0, reinterpret_cast<const sockaddr*>(&*rxPeer),
                     sizeof(*rxPeer));
        REQUIRE(cSent == static_cast<ssize_t>(cLen));

        for (std::uint32_t i = 1U; i <= 40U; ++i) {
            scr::VideoHeader vh;
            vh.flags = scr::kVideoFlagKeyframe | scr::kVideoFlagHdr10;
            vh.capture10us = 180U;
            vh.encode10us = 340U;
            vh.frame = i;
            vh.refFrame = 0U;
            vh.frameBytes = static_cast<std::uint32_t>(h264Frame.size());
            vh.dataShards = 1U;
            vh.parityShards = 0U;
            vh.shard = 0U;
            vh.sendTimeUs = static_cast<std::uint32_t>(clock.nowUs());
            vh.captureAgeUs = 7'000U;
            const std::size_t vOff = scr::encodeVideoHeader(vh, inner);
            std::memcpy(inner.data() + vOff, h264Frame.data(), h264Frame.size());
            const std::size_t vLen =
                hostDown.seal(pktNo++, inner.data(), vOff + h264Frame.size(), dgram.data());
            const ssize_t vSent =
                ::sendto(txSock, dgram.data(), vLen, 0, reinterpret_cast<const sockaddr*>(&*rxPeer),
                         sizeof(*rxPeer));
            REQUIRE(vSent == static_cast<ssize_t>(vLen));

            scr::AudioHeader ah;
            ah.seq = i;
            ah.sendTimeUs = static_cast<std::uint32_t>(clock.nowUs());
            ah.captureAgeUs = 0U;
            const std::span<const std::uint8_t> opusSpan(opusPkt.data(),
                                                         static_cast<std::size_t>(opusLen));
            const std::size_t aOff =
                scr::encodeAudio(ah, opusSpan, std::span<const std::uint8_t>{}, inner);
            const std::size_t aLen = hostDown.seal(pktNo++, inner.data(), aOff, dgram.data());
            const ssize_t aSent =
                ::sendto(txSock, dgram.data(), aLen, 0, reinterpret_cast<const sockaddr*>(&*rxPeer),
                         sizeof(*rxPeer));
            REQUIRE(aSent == static_cast<ssize_t>(aLen));

            if (!hasSwH264) {
                const dt::ScopedThreadRole decRole(dt::ThreadRole::VideoDecode);
                scr::ReadyFrame rf;
                if (decLink.ready.pop(&rf, 1U) == 1U) {
                    const std::uint8_t sl = rf.slot;
                    decLink.givenBack.push(&sl, 1U);
                }
            }
            {
                const dt::ScopedThreadRole decRole(dt::ThreadRole::VideoDecode);
                scr::ScreenTelemetryPod pod{};
                pod.captureUs = counters.captureUs.load(std::memory_order_relaxed);
                pod.encodeUs = counters.encodeUs.load(std::memory_order_relaxed);
                pod.hostQueueUs = counters.hostQueueUs.load(std::memory_order_relaxed);
                pod.hdrActive = counters.hdr10Active.load(std::memory_order_relaxed) ? 1U : 0U;
                telemetryMailbox.publish(pod);
                static_cast<void>(telemetryMailbox.readPod());
            }
            if (exchange.acquireLatest() != nullptr) { ++framesConsumed; }
            std::this_thread::sleep_for(5ms);
        }

        const auto deadline = hp::Clock::now() + 2s;
        while ((audioCallbacks.load() < 10U || (hasSwH264 && exchange.frameCount() < 5U)) &&
               hp::Clock::now() < deadline) {
            if (exchange.acquireLatest() != nullptr) { ++framesConsumed; }
            std::this_thread::sleep_for(5ms);
        }
    }

    receiver.stop();
    if (decoder != nullptr) { decoder->stop(); }
    audioOut.stop();
    opus_encoder_destroy(opusEnc);
    ::close(rxSock);
    ::close(txSock);

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    CHECK(audioCallbacks.load() >= 10U);
    CHECK(counters.captureUs.load(std::memory_order_relaxed) == 1'800U);
    CHECK(counters.encodeUs.load(std::memory_order_relaxed) == 3'400U);
    CHECK(counters.hostQueueUs.load(std::memory_order_relaxed) == 1'800U);
    CHECK(counters.hdr10Active.load(std::memory_order_relaxed));
    CHECK(counters.cursorVisible.load(std::memory_order_relaxed));
    CHECK(counters.cursorX.load(std::memory_order_relaxed) == 640);
    CHECK(counters.cursorY.load(std::memory_order_relaxed) == 360);
    CHECK(counters.cursorShapeGen.load(std::memory_order_relaxed) == 7U);
    if (hasSwH264) {
        CHECK(exchange.frameCount() >= 5U);
        CHECK(framesConsumed >= 1U);
    }

    expectExactly("MediaReceive law", acquiredBy(snap, dt::ThreadRole::MediaReceive),
                  kMediaReceiveMayAcquire);
    expectExactly("VideoDecode law", acquiredBy(snap, dt::ThreadRole::VideoDecode),
                  kVideoDecodeMayAcquire);
    expectExactly("ScreenAudio law", acquiredBy(snap, dt::ThreadRole::ScreenAudio),
                  kScreenAudioMayAcquire);
    expectExactly("Screen Playout law", acquiredBy(snap, dt::ThreadRole::Playout),
                  kScreenAudioMayAcquire);
    expectExactly("Screen blocking law", pairsOf(snap.blocking), kBlockingMayHold);
    const PairSet edges = pairsOf(snap.edges);
    std::vector<std::string> cycle;
    const bool cyclic = findCycle(edges, cycle);
    INFO("cycle: " << joined(cycle));
    CHECK_FALSE(cyclic);
    expectExactly("Screen order law", edges, kOrderMayNest);
}

TEST_CASE("lock law 9: SpeakerPlayoutEngine takes zero locks on Playout and Receive under "
          "concurrent reconcile and frame delivery",
          "[lockstats][laws][audio]") {
    using namespace dish::source::audio;

    class LockFreeTestGateway final : public AudioDeviceGateway {
      public:
        std::vector<std::string> captureDeviceNames() override { return {}; }
        std::vector<std::string> playbackDeviceNames() override { return {"DualSense Test"}; }
        int playbackDeviceChannels(const std::string&) override { return 4; }
        int openCapture(const std::string&,
                        std::function<void(const std::int16_t*, std::size_t)>) override {
            return kNoAudioDevice;
        }
        void closeCapture(int) override {}
        int openPlayback(const std::string&, int) override {
            return nextHandle_.fetch_add(1, std::memory_order_relaxed);
        }
        void closePlayback(int) override {}
        bool queuePlayback(int, const std::int16_t*, std::size_t) override {
            queued_.fetch_add(1U, std::memory_order_relaxed);
            return true;
        }
        std::size_t queuedPlaybackBytes(int) override { return 3840U; }
        void resumePlayback(int) override {}

        std::uint64_t queued() const noexcept { return queued_.load(std::memory_order_relaxed); }

      private:
        std::atomic<int> nextHandle_{1};
        std::atomic<std::uint64_t> queued_{0U};
    };

    class StubDecoder final : public dish::audio::IAudioDecoder {
      public:
        std::size_t decode(const std::uint8_t*, std::size_t, std::int16_t* pcmOut,
                           std::size_t maxFrames) override {
            const auto target = static_cast<std::size_t>(dish::proto::kAudioFrameSamples);
            const std::size_t frames = maxFrames < target ? maxFrames : target;
            std::memset(pcmOut, 0, frames * 2U * sizeof(std::int16_t));
            return frames;
        }
        std::size_t conceal(std::int16_t* pcmOut, std::size_t maxFrames) override {
            return decode(nullptr, 0U, pcmOut, maxFrames);
        }
        std::size_t decodeFec(const std::uint8_t* opus, std::size_t opusLen, std::int16_t* pcmOut,
                              std::size_t maxFrames) override {
            return decode(opus, opusLen, pcmOut, maxFrames);
        }
    };

    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    lockstats::reset();

    LockFreeTestGateway gw;
    {
        SpeakerPlayoutEngine engine(
            &gw,
            []() -> std::unique_ptr<dish::audio::IAudioDecoder> {
                return std::make_unique<StubDecoder>();
            },
            PlayoutDispatch::Worker);

        SpeakerVoiceTarget speaker;
        speaker.connectionId = "mid:playout-lock-law";
        speaker.controllerIndex = 0;
        speaker.slotId = "slot-0";
        speaker.playbackDeviceName = "DualSense Test";
        speaker.lane = PlayoutLane::Speaker;
        speaker.deviceChannels = 4;

        SpeakerVoiceTarget haptic = speaker;
        haptic.lane = PlayoutLane::Haptic;

        engine.reconcile({speaker, haptic});

        const std::array<std::uint8_t, 32> opus{0xF8U, 0x01U, 0x02U};
        {
            const Worker rx(dt::ThreadRole::Receive, 2ms, [&](std::uint32_t tick) {
                const auto seq = static_cast<std::uint16_t>(tick + 1U);
                engine.deliver(speaker.connectionId, 0, PlayoutLane::Speaker, seq, opus.data(),
                               opus.size());
                engine.deliver(speaker.connectionId, 0, PlayoutLane::Haptic, seq, opus.data(),
                               opus.size());
            });
            for (int i = 0; i < 8; ++i) {
                std::this_thread::sleep_for(15ms);
                if ((i % 2) == 0) {
                    engine.reconcile({speaker});
                } else {
                    engine.reconcile({speaker, haptic});
                }
            }
            const auto deadline = hp::Clock::now() + 2s;
            while (gw.queued() < 20U && hp::Clock::now() < deadline) {
                std::this_thread::sleep_for(5ms);
            }
        }
        engine.reconcile({});
    }

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    CHECK(gw.queued() >= 20U);
    expectExactly("Playout law", acquiredBy(snap, dt::ThreadRole::Playout), kPlayoutMayAcquire);
    expectExactly("Playout Receive law", acquiredBy(snap, dt::ThreadRole::Receive),
                  kReceiveMayAcquire);
    expectExactly("Playout blocking law", pairsOf(snap.blocking), kBlockingMayHold);
    expectExactly("Playout order law", pairsOf(snap.edges), kOrderMayNest);
}

TEST_CASE("lock law 10: VideoFrameExchange concurrent publishWrite, publishClear, and "
          "acquireLatest take zero locks and stay race-free",
          "[lockstats][laws][screen]") {
    namespace sscr = dish::source::screen;
    lockstats::reset();

    sscr::VideoFrameExchange exchange;
    std::atomic<bool> consumerReady{false};
    std::atomic<bool> stopConsumer{false};
    std::atomic<std::uint64_t> reads{0U};
    std::atomic<std::uint64_t> validFrames{0U};

    std::thread consumer([&] {
        const dt::ScopedThreadRole renderRole(dt::ThreadRole::Other);
        consumerReady.store(true, std::memory_order_release);
        while (!stopConsumer.load(std::memory_order_acquire)) {
            const sscr::VideoFrame* f = exchange.acquireLatest();
            reads.fetch_add(1U, std::memory_order_relaxed);
            if (f != nullptr) {
                // Verify frame integrity while live render thread holds consumerSlot_.
                if (f->width == 32U && f->height == 32U && f->yPlane.size() == 1024U) {
                    validFrames.fetch_add(1U, std::memory_order_relaxed);
                }
            }
            std::this_thread::yield();
        }
    });

    while (!consumerReady.load(std::memory_order_acquire)) { std::this_thread::yield(); }

    {
        const dt::ScopedThreadRole decRole(dt::ThreadRole::VideoDecode);
        for (int cycle = 0; cycle < 10; ++cycle) {
            for (std::uint32_t i = 1U; i <= 25U; ++i) {
                sscr::VideoFrame& dst = exchange.beginWrite();
                dst.frameId = i;
                dst.width = 32U;
                dst.height = 32U;
                dst.yStride = 32U;
                dst.uvStride = 32U;
                dst.yPlane.assign(1024U, static_cast<std::uint8_t>(i & 0xFFU));
                dst.uvPlane.assign(512U, 0x80U);
                exchange.publishWrite(600U, 2U);
                if ((i % 5U) == 0U) { std::this_thread::yield(); }
            }
            exchange.publishClear();
            std::this_thread::sleep_for(1ms);
        }
    }

    stopConsumer.store(true, std::memory_order_release);
    consumer.join();

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    CHECK(reads.load() > 0U);
    CHECK(exchange.acquireLatest() == nullptr);
    expectExactly("VideoFrameExchange VideoDecode law",
                  acquiredBy(snap, dt::ThreadRole::VideoDecode), kVideoDecodeMayAcquire);
    expectExactly("VideoFrameExchange blocking law", pairsOf(snap.blocking), kBlockingMayHold);
    expectExactly("VideoFrameExchange order law", pairsOf(snap.edges), kOrderMayNest);
}

TEST_CASE("lock law 11: MoonlightMediaReceiver, PlaybackBuffer 5.1, CursorMailbox, "
          "GamepadNavBridge, and SDLGamepadBridge start/feedback/stop take zero hot-path locks",
          "[lockstats][laws][moonlight][d98][d100][d101]") {
    namespace scr = dish::screen;
    namespace sscr = dish::source::screen;
    namespace smoon = dish::source::moon;

    lockstats::reset();

    // 1. MoonlightMediaReceiver (MediaReceive) + PlaybackBuffer 5.1 (ScreenAudio) + CursorMailbox
    const int videoFd = sscr::openMediaSocket(AF_INET);
    const int audioFd = sscr::openMediaSocket(AF_INET);
    const int senderFd = sscr::openMediaSocket(AF_INET);
    REQUIRE(videoFd >= 0);
    REQUIRE(audioFd >= 0);
    REQUIRE(senderFd >= 0);

    const std::uint16_t videoPort = sscr::mediaSocketPort(videoFd);
    const std::uint16_t audioPort = sscr::mediaSocketPort(audioFd);
    const auto videoDst = sscr::makeMediaPeer("127.0.0.1", videoPort);
    const auto audioDst = sscr::makeMediaPeer("127.0.0.1", audioPort);
    REQUIRE(videoDst.has_value());
    REQUIRE(audioDst.has_value());

    scr::StreamClock clock;
    scr::DecoderLink decLink;
    scr::SoundLink sndLink;
    scr::ViewerCounters counters;
    std::atomic<bool> hdrFlag{false};

    smoon::MoonlightMediaReceiver::Config rxCfg{};
    rxCfg.videoSockFd = videoFd;
    rxCfg.audioSockFd = audioFd;
    rxCfg.hdr10Flag = &hdrFlag;
    smoon::MoonlightMediaReceiver::Callbacks rxCbs{};
    smoon::MoonlightMediaReceiver receiver(rxCfg, clock, decLink, sndLink, counters, rxCbs,
                                           nullptr);
    REQUIRE(receiver.start());

    scr::PlaybackBuffer pb6(6U);
    dish::source::nav::GamepadNavBridge nav;
    nav.setPlaySurfaceActive(true);
    nav.setPlayOverlayOpen(false);
    nav.setDesktopInputMode(true);

    std::atomic<bool> stopThreads{false};
    std::thread audioThread([&] {
        const dt::ScopedThreadRole role(dt::ThreadRole::ScreenAudio);
        std::array<std::int16_t, scr::kSoundPacketFrames * 6U> silence{};
        std::array<std::int16_t, scr::kSoundPacketFrames * 6U> out{};
        while (!stopThreads.load(std::memory_order_acquire)) {
            pb6.add(silence.data(), scr::kSoundPacketFrames);
            pb6.play(out.data(), scr::kSoundPacketFrames);
            std::this_thread::yield();
        }
    });

    std::thread navThread([&] {
        const dt::ScopedThreadRole role(dt::ThreadRole::SdlInput);
        std::int64_t ts = 1000;
        while (!stopThreads.load(std::memory_order_acquire)) {
            (void)nav.processGamepadState(0U, 26000, -14000, 0U, ts, 0, 20000, 0U, 0U);
            ts += 8;
            std::this_thread::yield();
        }
    });

    // Send 16 audio RTP packets over loopback into MoonlightMediaReceiver.
    for (std::uint16_t seq = 0U; seq < 16U; ++seq) {
        std::array<std::uint8_t, 36> aPkt{};
        aPkt[0] = 0x80U;
        aPkt[1] = dish::moonrtp::kAudioRtpPayloadOpus;
        aPkt[2] = static_cast<std::uint8_t>((seq >> 8U) & 0xFFU);
        aPkt[3] = static_cast<std::uint8_t>(seq & 0xFFU);
        aPkt[12] = 0xF8U;
        (void)::sendto(senderFd, aPkt.data(), aPkt.size(), MSG_DONTWAIT,
                       reinterpret_cast<const sockaddr*>(&audioDst->addr), audioDst->len);
        counters.cursorMailbox.publishStandard(true, static_cast<std::int16_t>(seq), 0, seq,
                                               scr::kCursorStandardArrow);
        std::this_thread::sleep_for(1ms);
    }

    // Exercise SDLGamepadBridge start -> rapid feedback posts -> clean stop()
    // verifying feedbackThread_ joins before thread_ with zero races/locks.
    dish::input::GamepadInputProcessor proc;
    const dish::controllerdb::PadModelResolver models;
    dish::input::SDLGamepadBridge bridge(&proc, models);
    bridge.start();
    for (int i = 0; i < 40; ++i) {
        bridge.postRumble(0U, static_cast<std::uint16_t>(i * 100), 0U, 50U);
        bridge.postLightbar(0U, 10U, 20U, 30U);
        bridge.postPlayerLeds(0U, static_cast<std::uint8_t>(i & 0x0F));
    }
    bridge.stop();

    stopThreads.store(true, std::memory_order_release);
    audioThread.join();
    navThread.join();
    receiver.stop();
    ::close(senderFd);
    ::close(audioFd);
    ::close(videoFd);

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("Moonlight MediaReceive law", acquiredBy(snap, dt::ThreadRole::MediaReceive),
                  kMediaReceiveMayAcquire);
    expectExactly("PlaybackBuffer 5.1 ScreenAudio law",
                  acquiredBy(snap, dt::ThreadRole::ScreenAudio), kScreenAudioMayAcquire);
    expectExactly("GamepadNavBridge SdlInput law", acquiredBy(snap, dt::ThreadRole::SdlInput),
                  kSdlInputMayAcquire);
    expectExactly("P0/P1 blocking law", pairsOf(snap.blocking), kBlockingMayHold);
    expectExactly("P0/P1 order law", pairsOf(snap.edges), kOrderMayNest);
}
