// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/SlotRouter.h"

#include "app/FeatureSettings.h"
#include "Input/SDLGamepadBridge.h"
#include "app/LightbarRouting.h"
#include "Network/ConnectionHub.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "core/controllerdb/PadModel.h"
#include "core/input/UsbOutputReports.h"
#include "core/reducer/BindingPresence.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/RumbleRouting.h"
#include "core/reducer/SlotPathFields.h"
#include "core/reducer/TouchpadRouting.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"

#include <bit>
#include <chrono>
#include <mutex>
#include <string>
#include <utility>

namespace dish {

namespace {

constexpr std::array kFeedbackKindsInOrder{
    reducer::FeedbackKind::Rumble, reducer::FeedbackKind::Lightbar,
    reducer::FeedbackKind::TriggerEffects, reducer::FeedbackKind::PlayerLeds,
    reducer::FeedbackKind::MicLed};

// The protocol-2 actuators and the mic lamp, which the parser family answers for on BOTH paths: a
// Direct claim decodes them from the OUT report, and a pad's USB identity names them whether it
// arrived over USB or Bluetooth. Whether the layer can land them is the next fact, and the
// caller's.
void applyOutputActuators(SlotRouter::SlotHardware& hw, input::usbparse::HidParser parser) {
    hw.hasTriggerEffects = input::usbout::parserHasTriggerEffects(parser);
    hw.hasPlayerLeds = input::usbout::parserHasPlayerLeds(parser);
    hw.hasMicLed = input::usbout::parserHasMicMuteLed(parser);
}

} // namespace

SlotRouter::SlotRouter(const Dependencies& deps) : deps_(deps) {}

SlotRouter::~SlotRouter() {
    if (deps_.processor != nullptr) { deps_.processor->setSink(nullptr); }
    table_.store(nullptr, std::memory_order_seq_cst);
    mics_->table.store(nullptr, std::memory_order_seq_cst);
    grace_.waitQuiescent();
    mics_->grace.waitQuiescent();
}

void SlotRouter::attach() { deps_.processor->setSink(this); }

const SlotRouter::FeedbackRoute* SlotRouter::RouteTable::feedbackFor(const QString& connectionId,
                                                                     int controllerIndex) const {
    const FeedbackRoute* fallback = nullptr;
    for (const FeedbackRoute& route : feedback) {
        if (route.connectionId != connectionId) { continue; }
        if (controllerIndex >= 0 && route.controllerIndex == controllerIndex) { return &route; }
        if (fallback == nullptr && (controllerIndex < 0 || route.controllerIndex < 0)) {
            fallback = &route;
        }
    }
    return fallback;
}

const SlotRouter::FeedbackRoute*
SlotRouter::RouteTable::moonlightFeedbackFor(std::string_view hostUuid,
                                             std::uint8_t controllerNumber) const {
    for (const MoonlightFeedback& entry : moonlightFeedback) {
        if (entry.controllerNumber == controllerNumber && entry.hostUuid == hostUuid) {
            return &entry.route;
        }
    }
    return nullptr;
}

const SlotRouter::MicRoute* SlotRouter::RouteTable::micFor(const std::string& slotId) const {
    for (const MicRoute& route : mics) {
        if (route.slotId == slotId) { return &route; }
    }
    return nullptr;
}

// The model the pad's attach pinned is the hardware truth for what its claim decodes, the same one
// the claim, its read loop and its output worker read. A pad the manager does not track answers
// from the compiled tables, the model an attach with no database pins.
SlotRouter::SlotHardware SlotRouter::syntheticHardware(const reducer::DirectPadKey& pad) const {
    const std::optional<controllerdb::PadModel> pinned =
        deps_.usbManager != nullptr ? deps_.usbManager->modelFor(pad) : std::nullopt;
    const controllerdb::PadModel model =
        pinned.value_or(controllerdb::modelWithoutDatabase(pad.vendorId, pad.productId));
    const auto parser = model.parser;
    SlotHardware hw;
    hw.usbDirect = true;
    hw.hasMotion = input::usbparse::parserHasImu(parser);
    hw.hasTouchpad = input::usbparse::parserHasTouchpad(parser);
    hw.hasRumble = input::usbparse::parserHasRumble(parser);
    hw.hasExtendedButtons = model.extendedButtons;
    hw.steamTrackpads = model.steamTrackpads;
    // The Direct path has an OUT report path, so a claimed pad answers for its real actuators.
    // Whether it can drive them right now is the router's call (the claim has to be live).
    hw.hasLightbar = input::usbout::parserHasLightbar(parser);
    applyOutputActuators(hw, parser);
    return hw;
}

// What SDL says about a pad it opened. An id SDL does not know answers all-false, which is the
// inert "no controller" state every caller already renders.
SlotRouter::SlotHardware SlotRouter::sdlHardware(const QString& slotId) const {
    SlotHardware hw;
    for (const auto& d : deps_.bridge->devices()) {
        if (d.id != slotId) { continue; }
        hw.hasMotion = d.motionCapable;
        hw.hasLightbar = d.hasLightbar;
        hw.hasTouchpad = d.hasTouchpad;
        hw.hasRumble = d.hasRumble;
        hw.hasTriggerRumble = d.hasTriggerRumble;
        hw.hasExtendedButtons = d.hasExtendedButtons;
        // The family the bridge pinned at the pad's attach, which its effect builders read too.
        const auto parser = d.parser;
        applyOutputActuators(hw, parser);
        // SDL_GameControllerSendEffect lands only in SDL's own HIDAPI drivers; XInput, DirectInput
        // and evdev refuse it. SDL names no driver, but it reports a DualSense's lightbar only from
        // that driver (the others have no LED call for it), so a DualSense with an LED is one whose
        // driver takes the effect body -- on USB or Bluetooth alike. The family gate matters: a
        // DualShock 4 has an LED from the same driver, but its effect body is a different report
        // with none of these surfaces.
        hw.sdlEffects = parser == input::usbparse::HidParser::DualSense && d.hasLightbar;
        return hw;
    }
    return hw;
}

SlotRouter::SlotHardware SlotRouter::slotHardware(const QString& slotId) const {
    // The synthetic id is checked first because it can never collide with an "sdl:N" id.
    const auto pad = reducer::parseDirectSlotId(slotId.toStdString());
    if (pad.has_value() && reducer::isPadIdentity(std::make_pair(pad->vendorId, pad->productId))) {
        return syntheticHardware(*pad);
    }
    return sdlHardware(slotId);
}

reducer::SlotFeedbackInputs SlotRouter::feedbackInputs(const QString& slotId) const {
    const SlotHardware hw = slotHardware(slotId);
    reducer::SlotFeedbackInputs in;
    in.usbDirect = hw.usbDirect;
    in.padRumble = hw.hasRumble;
    in.padLightbar = hw.hasLightbar;
    in.padTriggerEffects = hw.hasTriggerEffects;
    in.padPlayerLeds = hw.hasPlayerLeds;
    in.padMicLed = hw.hasMicLed;
    in.standardEffects = hw.sdlEffects;
    in.padTriggerRumble = hw.hasTriggerRumble;
    if (hw.usbDirect) {
        const auto pad = reducer::parseDirectSlotId(slotId.toStdString());
        in.directClaimLive = pad.has_value() && deps_.usbManager != nullptr &&
                             deps_.usbManager->isDirectClaimed(*pad);
    }
    // The matcher's live answer: whether THIS pad's own endpoints were confidently named on this
    // machine. Outside the Direct branch on purpose: the audio function is a separate USB interface
    // the OS keeps whichever path owns HID, so a Standard (SDL) pad on USB routes exactly like a
    // claimed one.
    const auto route = audioRouteForSlot(slotId);
    in.padMicRoute = route.microphone;
    in.padSpeakerRoute = route.speaker;
    in.padHapticRoute = route.haptics;
    return in;
}

audio::PadAudioRoute SlotRouter::audioRouteForSlot(const QString& slotId) const {
    // A synthetic id packs its own (vid, pid); an SDL slot's pad is looked up in the bridge, which
    // also says whether the link is Bluetooth. A BT pad never routes: it has no audio function,
    // and its VID:PID is the same as a USB twin's, so keying it would hand it that twin's endpoint.
    int vendorId = 0;
    int productId = 0;
    if (const auto pad = reducer::parseDirectSlotId(slotId.toStdString()); pad.has_value()) {
        vendorId = pad->vendorId;
        productId = pad->productId;
    } else {
        bool found = false;
        for (const auto& d : deps_.bridge->devices()) {
            if (d.id != slotId) { continue; }
            if (d.bluetooth) { return {}; }
            vendorId = d.vendorId;
            productId = d.productId;
            found = true;
            break;
        }
        if (!found) { return {}; }
    }
    if (vendorId == 0 && productId == 0) { return {}; }
    std::lock_guard<thread::TrackedMutex> lock(audioRoutesMtx_);
    const auto it = padAudioRoutes_.find(audio::padAudioKey(vendorId, productId));
    if (it == padAudioRoutes_.end()) { return {}; }
    return it->second;
}

bool SlotRouter::setPadAudioRoutes(std::map<int, audio::PadAudioRoute> routes) {
    std::lock_guard<thread::TrackedMutex> lock(audioRoutesMtx_);
    if (routes == padAudioRoutes_) { return false; }
    padAudioRoutes_ = std::move(routes);
    return true;
}

SlotRouter::FeedbackRoute SlotRouter::liveRoute(const QString& slotId) const {
    FeedbackRoute route;
    route.slotId = slotId;
    const reducer::SlotFeedbackInputs in = feedbackInputs(slotId);
    for (const reducer::FeedbackKind kind : kFeedbackKindsInOrder) {
        route.targets[static_cast<std::size_t>(kind)] = reducer::resolveFeedbackTarget(in, kind);
    }
    if (in.usbDirect && deps_.usbManager != nullptr) {
        if (const auto pad = reducer::parseDirectSlotId(slotId.toStdString())) {
            route.direct = deps_.usbManager->directTarget(*pad);
        }
    }
    route.padIndex = deps_.processor->find(slotId.toStdString());
    const bool globalRumble = deps_.features == nullptr || deps_.features->rumbleEnabled();
    route.rumbleOn = globalRumble && deps_.rumbleEnabled->isEnabled(slotId);
    route.lightbarOn = deps_.features == nullptr || deps_.features->slotLightbarFollowGame(slotId);
    route.counters = countersFor(slotId);
    route.ledger = ledgerFor(slotId);
    return route;
}

diagnostics::PadOutputCounters* SlotRouter::countersFor(const QString& slotId) const {
    auto& slot = padCounters_[slotId];
    if (slot == nullptr) { slot = std::make_unique<diagnostics::PadOutputCounters>(); }
    return slot.get();
}

reducer::SurfaceLedger* SlotRouter::ledgerFor(const QString& slotId) const {
    auto& slot = padLedgers_[slotId];
    if (slot == nullptr) { slot = std::make_unique<reducer::SurfaceLedger>(); }
    return slot.get();
}

diagnostics::LaneSample SlotRouter::laneSample(const QString& slotId,
                                               diagnostics::OutputLane lane) const {
    const auto it = padCounters_.find(slotId);
    if (it == padCounters_.end()) { return {}; }
    return it->second->sample(lane);
}

void SlotRouter::recordLane(const FeedbackRoute& route, diagnostics::OutputLane lane,
                            std::uint64_t packedValue) {
    if (route.counters == nullptr) { return; }
    const std::int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count();
    route.counters->record(lane, packedValue, nowMs);
}

// Inputs from the slots on screen, feedback from every binding: a bound slot the list does not
// show (a twin hidden by its claim) still gets the rumble its session sends it.
std::unique_ptr<const SlotRouter::RouteTable> SlotRouter::build(const QStringList& slotIds) const {
    auto table = std::make_unique<RouteTable>();
    const auto bindings = deps_.hub->bindings();
    // Global AND per-controller gates (D-4), pre-folded on the GUI thread so hot input
    // threads never touch QObject or QSettings.
    const bool globalMotion = deps_.features == nullptr || deps_.features->motionEnabled();
    const bool globalTouchpad = deps_.features == nullptr || deps_.features->touchpadEnabled();

    for (const QString& slotId : slotIds) {
        const std::string id = slotId.toStdString();
        const auto index = deps_.processor->add(id);
        const QString connectionId = bindings.value(slotId);
        net::WifiConnection* conn =
            connectionId.isEmpty() ? nullptr : deps_.wifi->get(connectionId);
        if (conn != nullptr) {
            auto target = conn->sendTarget(slotId);
            if (target.has_value()) {
                table->mics.push_back(MicRoute{id, target->client, target->controllerIndex});
                if (index.has_value()) {
                    InputRoute& route = table->inputs[*index];
                    route.client = std::move(target->client);
                    route.controllerIndex = target->controllerIndex;
                    route.motion = globalMotion && deps_.motionEnabled->isEnabled(id);
                    route.touchpad = globalTouchpad;
                }
                continue;
            }
        }
        if (index.has_value()) {
            const auto moonIt = moonlightRoutes_.find(id);
            if (moonIt != moonlightRoutes_.end()) {
                InputRoute& route = table->inputs[*index];
                route.moonlight = moonIt->second;
                route.motion = globalMotion;
                route.touchpad = globalTouchpad;
            }
        }
    }

    // Cover Moonlight routes whose slot has not yet appeared in `slotIds` and
    // build every Moonlight-bound slot's feedback route inside the same table.
    table->moonlightFeedback.reserve(moonlightRoutes_.size());
    for (const auto& [slotId, routes] : moonlightRoutes_) {
        if (const auto index = deps_.processor->add(slotId); index.has_value()) {
            InputRoute& route = table->inputs[*index];
            if (!route.client && !route.moonlight.report) {
                route.moonlight = routes;
                route.motion = globalMotion;
                route.touchpad = globalTouchpad;
            }
        }
        MoonlightFeedback fb;
        fb.hostUuid = routes.hostUuid;
        fb.controllerNumber = routes.controllerNumber;
        fb.route = liveRoute(QString::fromStdString(slotId));
        fb.route.live = routes.isLive ? routes.isLive() : static_cast<bool>(routes.report);
        table->moonlightFeedback.push_back(std::move(fb));
    }

    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        FeedbackRoute route = liveRoute(it.key());
        route.connectionId = it.value();
        if (net::WifiConnection* conn =
                deps_.wifi != nullptr ? deps_.wifi->get(it.value()) : nullptr;
            conn != nullptr) {
            if (const auto target = conn->sendTarget(it.key())) {
                route.controllerIndex = target->controllerIndex;
                route.live = true;
            } else {
                route.controllerIndex = conn->controllerIndexFor(it.key()).value_or(-1);
            }
        }
        table->feedback.push_back(std::move(route));
    }
    return table;
}

void SlotRouter::stopRouteMotors(const FeedbackRoute& route, bool releaseTriggers) {
    const bool usesStandard =
        route.target(reducer::FeedbackKind::Rumble) == reducer::FeedbackTarget::Standard ||
        (releaseTriggers &&
         route.target(reducer::FeedbackKind::TriggerEffects) == reducer::FeedbackTarget::Standard);
    if (usesStandard && route.padIndex.has_value() && deps_.bridge != nullptr) {
        deps_.bridge->stopMotors(*route.padIndex, releaseTriggers);
    }
    const bool usesDirect =
        route.target(reducer::FeedbackKind::Rumble) == reducer::FeedbackTarget::DirectUsb ||
        (releaseTriggers &&
         route.target(reducer::FeedbackKind::TriggerEffects) == reducer::FeedbackTarget::DirectUsb);
    if (usesDirect && route.direct.has_value() && deps_.usbManager != nullptr) {
        deps_.usbManager->stopMotors(*route.direct, releaseTriggers);
    }
}

// Runs after the retired table is quiescent, so no receive thread can deliver another rumble
// through it. Every pad that lost its session, binding or rumble permission is told to rest.
void SlotRouter::stopLostFeedbackRoutes(const RouteTable& retired, const RouteTable& next) {
    const auto findSatellite = [&next](const FeedbackRoute& old) -> const FeedbackRoute* {
        for (const FeedbackRoute& candidate : next.feedback) {
            if (candidate.slotId == old.slotId && candidate.connectionId == old.connectionId) {
                return &candidate;
            }
        }
        return nullptr;
    };
    for (const FeedbackRoute& old : retired.feedback) {
        const FeedbackRoute* cur = findSatellite(old);
        const bool routeGone = cur == nullptr || (old.live && !cur->live);
        const bool rumbleTurnedOff = old.rumbleOn && (cur == nullptr || !cur->rumbleOn);
        if (routeGone || rumbleTurnedOff) { stopRouteMotors(old, /*releaseTriggers=*/routeGone); }
    }
    const auto findMoonlight = [&next](const MoonlightFeedback& old) -> const FeedbackRoute* {
        for (const MoonlightFeedback& candidate : next.moonlightFeedback) {
            if (candidate.route.slotId == old.route.slotId && candidate.hostUuid == old.hostUuid) {
                return &candidate.route;
            }
        }
        return nullptr;
    };
    for (const MoonlightFeedback& old : retired.moonlightFeedback) {
        const FeedbackRoute* cur = findMoonlight(old);
        const bool routeGone = cur == nullptr || (old.route.live && !cur->live);
        const bool rumbleTurnedOff = old.route.rumbleOn && (cur == nullptr || !cur->rumbleOn);
        if (routeGone || rumbleTurnedOff) {
            stopRouteMotors(old.route, /*releaseTriggers=*/routeGone);
        }
    }
}

void SlotRouter::reclaimStaleSessionParticipants() {
    if (deps_.wifi == nullptr || sessionParticipants_.isEmpty()) { return; }
    // Drop the router's reference for disconnected connections; any retiring
    // SatelliteClient still draining on ClientReaper keeps its shared_ptr lease
    // alive until its receive thread is joined and its handlers are destroyed.
    for (auto it = sessionParticipants_.begin(); it != sessionParticipants_.end();) {
        if (deps_.wifi->get(it.key()) == nullptr) {
            it = sessionParticipants_.erase(it);
        } else {
            ++it;
        }
    }
}

void SlotRouter::republish(const QStringList& slotIds) {
    reclaimStaleSessionParticipants();
    if (&slotIds != &lastSlotIds_) { lastSlotIds_ = slotIds; }
    std::unique_ptr<const RouteTable> next = build(lastSlotIds_);
    const RouteTable* nextPtr = next.get();
    bool anySdlRoute = false;
    for (const QString& slotId : lastSlotIds_) {
        const std::string id = slotId.toStdString();
        if (reducer::parseDirectSlotId(id).has_value()) { continue; }
        const auto index = deps_.processor->find(id);
        if (index.has_value() &&
            (next->inputs[*index].client != nullptr || next->inputs[*index].moonlight.report)) {
            anySdlRoute = true;
            break;
        }
    }
    if (!anySdlRoute) {
        for (const auto& [slotId, routes] : moonlightRoutes_) {
            if (!reducer::parseDirectSlotId(slotId).has_value() && routes.report) {
                anySdlRoute = true;
                break;
            }
        }
    }
    std::unique_ptr<const RouteTable> retired;
    {
        std::lock_guard<thread::TrackedMutex> lock(routesMtx_);
        table_.store(next.get(), std::memory_order_seq_cst);
        mics_->table.store(next.get(), std::memory_order_seq_cst);
        retired = std::exchange(published_, std::move(next));
        grace_.waitQuiescent();
        mics_->grace.waitQuiescent();
    }
    if (retired != nullptr) { stopLostFeedbackRoutes(*retired, *nextPtr); }
    if (deps_.bridge != nullptr) { deps_.bridge->setStreamingActive(anySdlRoute); }
    // A client the old table held last is released here, outside the lock. Its session handed it
    // to the reaper when it let it go, and the reaper closes it, so the release joins nothing.
}

void SlotRouter::setMoonlightRoutes(const QString& slotId, MoonlightRoutes routes) {
    if (routes.report) {
        moonlightRoutes_[slotId.toStdString()] = std::move(routes);
    } else {
        moonlightRoutes_.erase(slotId.toStdString());
    }
    republish(lastSlotIds_);
}

class SlotRouter::MoonlightReadGuard {
  public:
    MoonlightReadGuard(Grace& grace, std::atomic<std::uint64_t>& taken) noexcept
        : grace_(grace), taken_(taken) {
        std::uint64_t mask = taken_.load(std::memory_order_relaxed);
        for (;;) {
            if (mask == kFullMask) { return; }
            const auto bit = static_cast<std::size_t>(std::countr_one(mask));
            if (bit >= kMoonlightParticipants) { return; }
            if (taken_.compare_exchange_weak(mask, mask | (std::uint64_t{1} << bit),
                                             std::memory_order_acquire,
                                             std::memory_order_relaxed)) {
                bit_ = bit;
                acquired_ = true;
                grace_.enter(kMoonlightOffset + bit_);
                return;
            }
        }
    }
    ~MoonlightReadGuard() {
        if (!acquired_) { return; }
        grace_.exit(kMoonlightOffset + bit_);
        taken_.fetch_and(~(std::uint64_t{1} << bit_), std::memory_order_release);
    }

    MoonlightReadGuard(const MoonlightReadGuard&) = delete;
    MoonlightReadGuard& operator=(const MoonlightReadGuard&) = delete;
    MoonlightReadGuard(MoonlightReadGuard&&) = delete;
    MoonlightReadGuard& operator=(MoonlightReadGuard&&) = delete;

    bool acquired() const noexcept { return acquired_; }

  private:
    static constexpr std::uint64_t kFullMask =
        (std::uint64_t{1} << kMoonlightParticipants) - std::uint64_t{1};
    Grace& grace_;
    std::atomic<std::uint64_t>& taken_;
    std::size_t bit_ = 0;
    bool acquired_ = false;
};

template <typename Deliver>
void SlotRouter::withMoonlightFeedback(std::string_view hostUuid, std::uint8_t controllerNumber,
                                       Deliver&& deliver) {
    const MoonlightReadGuard guard(grace_, moonlightTaken_);
    if (!guard.acquired()) { return; }
    const RouteTable* table = table_.load(std::memory_order_seq_cst);
    if (table == nullptr) { return; }
    if (const FeedbackRoute* route = table->moonlightFeedbackFor(hostUuid, controllerNumber)) {
        deliver(*route);
    }
}

void SlotRouter::moonlightRumble(std::string_view hostUuid, std::uint8_t controllerNumber,
                                 std::uint16_t strong, std::uint16_t weak) {
    withMoonlightFeedback(hostUuid, controllerNumber, [this, strong, weak](const FeedbackRoute& r) {
        // Duration 0: the host refreshes rumble on its own schedule and a stop is an explicit 0,0.
        const auto command = reducer::rumbleTheUserAllows({strong, weak, 0}, r.rumbleOn);
        routeRumble(r, command.strong, command.weak, command.durationMs);
    });
}

// The same gate as a satellite's MSG_LIGHTBAR: "Off" (global or per-controller)
// leaves the LED untouched.
void SlotRouter::moonlightLightbar(std::string_view hostUuid, std::uint8_t controllerNumber,
                                   std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    const bool globalFollow = deps_.features == nullptr || deps_.features->lightbarFollowGame();
    withMoonlightFeedback(
        hostUuid, controllerNumber, [this, globalFollow, r, g, b](const FeedbackRoute& route) {
            const auto color = lightbarColorFromRgb(r, g, b, globalFollow && route.lightbarOn);
            if (!color.has_value()) { return; }
            routeLightbar(route, color->r, color->g, color->b);
        });
}

void SlotRouter::moonlightTriggerEffects(
    std::string_view hostUuid, std::uint8_t controllerNumber,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right) {
    withMoonlightFeedback(hostUuid, controllerNumber,
                          [this, &left, &right](const FeedbackRoute& route) {
                              routeTriggerEffects(route, left, right);
                          });
}

void SlotRouter::moonlightPlayerLeds(std::string_view hostUuid, std::uint8_t controllerNumber,
                                     std::uint8_t ledMask) {
    withMoonlightFeedback(hostUuid, controllerNumber, [this, ledMask](const FeedbackRoute& route) {
        routePlayerLeds(route, ledMask);
    });
}

void SlotRouter::report(DeviceIndex index, const DeviceId& /*id*/, const DeviceState& s) {
    const thread::GraceGuard guard(grace_, index);
    const RouteTable* table = table_.load(std::memory_order_seq_cst);
    if (table == nullptr) { return; }
    const InputRoute& route = table->inputs[index];
    if (route.client) {
        route.client->sendReport(route.controllerIndex, s.wButtons, s.lt, s.rt, s.lx, s.ly, s.rx,
                                 s.ry, s.extButtons);
        return;
    }
    if (route.moonlight.report) { route.moonlight.report(s); }
}

void SlotRouter::motion(DeviceIndex index, const DeviceId& /*id*/, const MotionSample& sample,
                        std::uint32_t timestampDeltaUs) {
    const thread::GraceGuard guard(grace_, index);
    const RouteTable* table = table_.load(std::memory_order_seq_cst);
    if (table == nullptr) { return; }
    const InputRoute& route = table->inputs[index];
    if (route.client) {
        if (route.motion) {
            route.client->sendMotion(route.controllerIndex, sample.gyroX, sample.gyroY,
                                     sample.gyroZ, sample.accelX, sample.accelY, sample.accelZ,
                                     timestampDeltaUs);
        }
        return;
    }
    if (route.moonlight.motion && route.motion) { route.moonlight.motion(sample); }
}

void SlotRouter::battery(DeviceIndex index, const DeviceId& /*id*/, const BatterySample& sample) {
    const thread::GraceGuard guard(grace_, index);
    const RouteTable* table = table_.load(std::memory_order_seq_cst);
    if (table == nullptr) { return; }
    const InputRoute& route = table->inputs[index];
    if (route.client) {
        route.client->sendBattery(route.controllerIndex, sample.level, sample.status);
        return;
    }
    if (route.moonlight.battery) { route.moonlight.battery(sample); }
}

void SlotRouter::touchpad(DeviceIndex index, const DeviceId& /*id*/, const TouchpadSample& s) {
    const thread::GraceGuard guard(grace_, index);
    const RouteTable* table = table_.load(std::memory_order_seq_cst);
    if (table == nullptr) { return; }
    const InputRoute& route = table->inputs[index];
    if (route.client) {
        if (!route.touchpad) { return; }
        // Mouse-mode timing scales by the delta between uptime-ms stamps, so a frame keeps
        // the stamp its source gave it (a heal repeats one) and an unstamped one gets now.
        const auto nowMs =
            static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
        const std::uint32_t eventTimeMs = s.eventTimeMs != 0 ? s.eventTimeMs : nowMs;
        const auto fwd = reducer::assembleTouchpadForward(
            s.finger0Active, s.finger0Id, s.finger0X, s.finger0Y, s.finger1Active, s.finger1Id,
            s.finger1X, s.finger1Y, s.buttonPressed, eventTimeMs);
        route.client->sendTouchpad(route.controllerIndex, fwd.finger0Active, fwd.finger0Id,
                                   fwd.finger0X, fwd.finger0Y, fwd.finger1Active, fwd.finger1Id,
                                   fwd.finger1X, fwd.finger1Y, fwd.buttonPressed, fwd.eventTimeMs,
                                   s.rightPressed, s.scrollV);
        return;
    }
    if (route.moonlight.touch && route.touchpad) { route.moonlight.touch(s); }
}

void SlotRouter::zeroAll() {
    std::lock_guard<thread::TrackedMutex> lock(routesMtx_);
    if (published_ == nullptr) { return; }
    const DeviceState neutral{};
    for (const InputRoute& route : published_->inputs) {
        if (route.client) {
            route.client->sendReport(route.controllerIndex, 0, 0, 0, 0, 0, 0, 0, 0);
        } else if (route.moonlight.report) {
            route.moonlight.report(neutral);
        }
    }
}

// One mic sender's participant and slot; every copy of the sender shares it, and the last one to
// go gives the participant back.
class SlotRouter::MicLease {
  public:
    MicLease(std::shared_ptr<MicShare> share, std::size_t participant, std::string slotId)
        : share_(std::move(share)), participant_(participant), slotId_(std::move(slotId)) {}
    ~MicLease() {
        share_->taken.fetch_and(~(std::uint64_t{1} << participant_), std::memory_order_release);
    }

    MicLease(const MicLease&) = delete;
    MicLease& operator=(const MicLease&) = delete;
    MicLease(MicLease&&) = delete;
    MicLease& operator=(MicLease&&) = delete;

    // On the capture thread: the slot's route in the table published now, no lock, no heap.
    bool send(std::uint16_t seq, const std::uint8_t* opus, std::size_t len) const {
        const thread::GraceGuard guard(share_->grace, participant_);
        const RouteTable* table = share_->table.load(std::memory_order_seq_cst);
        if (table == nullptr) { return false; }
        const MicRoute* route = table->micFor(slotId_);
        return route != nullptr &&
               route->client->sendMicAudio(route->controllerIndex, seq, opus, len);
    }

  private:
    const std::shared_ptr<MicShare> share_;
    const std::size_t participant_;
    const std::string slotId_;
};

SlotRouter::MicSender SlotRouter::micSenderForSlot(const QString& slotId) const {
    std::uint64_t taken = mics_->taken.load(std::memory_order_relaxed);
    std::size_t participant = 0;
    do {
        if (taken == std::numeric_limits<std::uint64_t>::max()) { return {}; }
        participant = static_cast<std::size_t>(std::countr_one(taken));
    } while (!mics_->taken.compare_exchange_weak(taken, taken | (std::uint64_t{1} << participant),
                                                 std::memory_order_acquire,
                                                 std::memory_order_relaxed));
    const auto lease = std::make_shared<const MicLease>(mics_, participant, slotId.toStdString());
    return [lease](std::uint16_t seq, const std::uint8_t* opus, std::size_t len) {
        return lease->send(seq, opus, len);
    };
}

void SlotRouter::sendBattery(const QString& slotId, std::uint8_t level, std::uint8_t status) {
    const std::string id = slotId.toStdString();
    std::lock_guard<thread::TrackedMutex> lock(routesMtx_);
    const auto index = deps_.processor->add(id);
    if (published_ == nullptr || !index.has_value()) { return; }
    const InputRoute& route = published_->inputs[*index];
    if (route.client) {
        route.client->sendBattery(route.controllerIndex, level, status);
        return;
    }
    if (route.moonlight.battery) { route.moonlight.battery(BatterySample{level, status}); }
}

template <typename Deliver>
void SlotRouter::withFeedbackRoute(std::size_t participant, const QString& connectionId,
                                   int controllerIndex, Deliver&& deliver) {
    const thread::GraceGuard guard(grace_, participant);
    const RouteTable* table = table_.load(std::memory_order_seq_cst);
    if (table == nullptr) { return; }
    if (const FeedbackRoute* route = table->feedbackFor(connectionId, controllerIndex)) {
        deliver(*route);
    }
}

class SlotRouter::SessionParticipantLease {
  public:
    SessionParticipantLease(std::shared_ptr<SessionParticipantShare> share, std::size_t bit)
        : share_(std::move(share)), bit_(bit) {}
    ~SessionParticipantLease() {
        share_->taken.fetch_and(~(std::uint64_t{1} << bit_), std::memory_order_release);
    }

    SessionParticipantLease(const SessionParticipantLease&) = delete;
    SessionParticipantLease& operator=(const SessionParticipantLease&) = delete;
    SessionParticipantLease(SessionParticipantLease&&) = delete;
    SessionParticipantLease& operator=(SessionParticipantLease&&) = delete;

    std::size_t participant() const noexcept { return kDeviceParticipants + bit_; }

  private:
    const std::shared_ptr<SessionParticipantShare> share_;
    const std::size_t bit_;
};

// Every one of these runs on the session's receive thread. The lambdas carry no algorithm: they
// bind the connection id, which the message itself does not carry, and the RAII participant lease
// so the GraceEpoch bit cannot be recycled until the retiring SatelliteClient is destroyed.
void SlotRouter::installFeedbackHandlers(net::WifiConnection& conn, const QString& connectionId) {
    reclaimStaleSessionParticipants();
    std::shared_ptr<const SessionParticipantLease> lease;
    if (const auto known = sessionParticipants_.constFind(connectionId);
        known != sessionParticipants_.constEnd()) {
        lease = *known;
    } else {
        std::uint64_t taken = sessionShare_->taken.load(std::memory_order_relaxed);
        std::size_t freeBit = 0;
        do {
            if (taken == std::numeric_limits<std::uint64_t>::max()) { return; }
            freeBit = static_cast<std::size_t>(std::countr_one(taken));
            if (freeBit >= kSessionParticipants) { return; }
        } while (!sessionShare_->taken.compare_exchange_weak(
            taken, taken | (std::uint64_t{1} << freeBit), std::memory_order_acquire,
            std::memory_order_relaxed));
        lease = std::make_shared<const SessionParticipantLease>(sessionShare_, freeBit);
        sessionParticipants_.insert(connectionId, lease);
    }
    const std::size_t participant = lease->participant();
    conn.setRumbleHandler(
        [this, lease, participant, connectionId](const net::SatelliteClient::RumbleMessage& rm) {
            withFeedbackRoute(
                participant, connectionId, rm.controllerIndex, [&](const FeedbackRoute& route) {
                    const auto command = reducer::rumbleTheUserAllows(
                        {rm.strongMagnitude, rm.weakMagnitude, rm.durationMs}, route.rumbleOn);
                    routeRumble(route, command.strong, command.weak, command.durationMs);
                });
        });
    conn.setLightbarHandler([this, lease, participant,
                             connectionId](const net::SatelliteClient::LightbarMessage& lm) {
        // Gated by both the global and per-controller light-bar settings:
        // "Off" suppresses the colour entirely without locking on the receive thread.
        const bool globalFollow = deps_.features == nullptr || deps_.features->lightbarFollowGame();
        withFeedbackRoute(
            participant, connectionId, lm.controllerIndex, [&](const FeedbackRoute& route) {
                const auto color =
                    lightbarColorFromLightbarMessage(lm, globalFollow && route.lightbarOn);
                if (!color) { return; }
                routeLightbar(route, color->r, color->g, color->b);
            });
    });
    conn.setTriggerEffectsHandler([this, lease, participant, connectionId](
                                      const net::SatelliteClient::TriggerEffectsMessage& tm) {
        withFeedbackRoute(
            participant, connectionId, tm.controllerIndex,
            [&](const FeedbackRoute& route) { routeTriggerEffects(route, tm.left, tm.right); });
    });
    // The indicator bar. Deliberately NOT gated on the light-bar setting: that switch is about the
    // RGB colour following the game, and a player number is not a colour.
    conn.setPlayerLedsHandler([this, lease, participant,
                               connectionId](const net::SatelliteClient::PlayerLedsMessage& pm) {
        withFeedbackRoute(participant, connectionId, pm.controllerIndex,
                          [&](const FeedbackRoute& route) { routePlayerLeds(route, pm.ledMask); });
    });
    conn.setMicLedHandler(
        [this, lease, participant, connectionId](const net::SatelliteClient::MicLedMessage& mm) {
            withFeedbackRoute(participant, connectionId, mm.controllerIndex,
                              [&](const FeedbackRoute& route) { routeMicLed(route, mm.state); });
        });
    // Handed to the playout engine, which copies the frame onto its own thread and returns at
    // once, so a decode burst cannot delay the heartbeat ack behind it. The message borrows the
    // receive buffer; the engine copies it before returning.
    const auto engineId = std::make_shared<const std::string>(connectionId.toStdString());
    conn.setSpeakerAudioHandler([this,
                                 engineId](const net::SatelliteClient::SpeakerAudioMessage& sm) {
        deps_.speaker->deliver(*engineId, sm.controllerIndex, source::audio::PlayoutLane::Speaker,
                               sm.seq, sm.opus, sm.opusLen);
    });
    conn.setHapticAudioHandler(
        [this, engineId](const net::SatelliteClient::SpeakerAudioMessage& hm) {
            deps_.speaker->deliver(*engineId, hm.controllerIndex,
                                   source::audio::PlayoutLane::Haptic, hm.seq, hm.opus, hm.opusLen);
        });
}

void SlotRouter::routeRumble(const FeedbackRoute& route, std::uint16_t strong, std::uint16_t weak,
                             std::uint16_t durationMs) {
    recordLane(route, diagnostics::OutputLane::Rumble, diagnostics::packRumble(strong, weak));
    writeRumble(route, strong, weak, durationMs);
}

void SlotRouter::writeRumble(const FeedbackRoute& route, std::uint16_t strong, std::uint16_t weak,
                             std::uint16_t durationMs) {
    switch (route.target(reducer::FeedbackKind::Rumble)) {
    case reducer::FeedbackTarget::Standard:
        // The SDL thread actuates it from the pad's mailbox on its next cycle.
        if (route.padIndex.has_value()) {
            deps_.bridge->postRumble(*route.padIndex, strong, weak, durationMs);
            rumblesRouted_.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    case reducer::FeedbackTarget::DirectUsb:
        // No duration on the raw path: the pad's motors run until the next write, and the
        // satellite refreshes well before its own expiry. A stop is magnitudes 0,0.
        if (route.direct.has_value() && deps_.usbManager != nullptr) {
            deps_.usbManager->applyRumble(*route.direct, strong, weak);
            rumblesRouted_.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    case reducer::FeedbackTarget::None:
        return;
    }
}

// The owner's state surfaces pass the slot's ledger on their way to the pad: remembered always,
// and written only while no bench test holds the surface (core/reducer/BenchSurfaces.h). On the
// receive thread that is one flag taken for a few stores and a few loads, never a lock.
void SlotRouter::routeLightbar(const FeedbackRoute& route, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b) {
    recordLane(route, diagnostics::OutputLane::Lightbar, diagnostics::packRgb(r, g, b));
    const bool writeNow =
        route.ledger == nullptr || route.ledger->rememberLightbar(reducer::LightbarValue{r, g, b});
    if (writeNow) { writeLightbar(route, r, g, b); }
}

void SlotRouter::writeLightbar(const FeedbackRoute& route, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b) {
    switch (route.target(reducer::FeedbackKind::Lightbar)) {
    case reducer::FeedbackTarget::Standard:
        if (route.padIndex.has_value()) {
            deps_.bridge->postLightbar(*route.padIndex, r, g, b);
            lightbarsRouted_.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    case reducer::FeedbackTarget::DirectUsb:
        if (route.direct.has_value() && deps_.usbManager != nullptr) {
            deps_.usbManager->applyLightbar(*route.direct, r, g, b);
            lightbarsRouted_.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    case reducer::FeedbackTarget::None:
        return;
    }
}

void SlotRouter::routeTriggerEffects(
    const FeedbackRoute& route,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right) {
    recordLane(route, diagnostics::OutputLane::TriggerEffects, 0);
    const bool writeNow = route.ledger == nullptr || route.ledger->rememberTriggerEffects(
                                                         reducer::TriggerEffectsValue{left, right});
    if (writeNow) { writeTriggerEffects(route, left, right); }
}

void SlotRouter::writeTriggerEffects(
    const FeedbackRoute& route,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right) {
    switch (route.target(reducer::FeedbackKind::TriggerEffects)) {
    case reducer::FeedbackTarget::Standard:
        // The same report the Direct branch writes, built on the SDL thread and handed to SDL's
        // driver instead of the device.
        if (route.padIndex.has_value()) {
            deps_.bridge->postTriggerEffects(*route.padIndex, left, right);
        }
        return;
    case reducer::FeedbackTarget::DirectUsb:
        if (route.direct.has_value() && deps_.usbManager != nullptr) {
            deps_.usbManager->applyTriggerEffects(*route.direct, left, right);
        }
        return;
    case reducer::FeedbackTarget::None:
        return;
    }
}

void SlotRouter::routePlayerLeds(const FeedbackRoute& route, std::uint8_t ledMask) {
    recordLane(route, diagnostics::OutputLane::PlayerLeds, ledMask);
    const bool writeNow = route.ledger == nullptr || route.ledger->rememberPlayerLeds(ledMask);
    if (writeNow) { writePlayerLeds(route, ledMask); }
}

void SlotRouter::writePlayerLeds(const FeedbackRoute& route, std::uint8_t ledMask) {
    switch (route.target(reducer::FeedbackKind::PlayerLeds)) {
    case reducer::FeedbackTarget::Standard:
        if (route.padIndex.has_value()) { deps_.bridge->postPlayerLeds(*route.padIndex, ledMask); }
        return;
    case reducer::FeedbackTarget::DirectUsb:
        if (route.direct.has_value() && deps_.usbManager != nullptr) {
            deps_.usbManager->applyPlayerLeds(*route.direct, ledMask);
        }
        return;
    case reducer::FeedbackTarget::None:
        return;
    }
}

void SlotRouter::routeMicLed(const FeedbackRoute& route, std::uint8_t state) {
    recordLane(route, diagnostics::OutputLane::MicLed, state);
    const bool writeNow = route.ledger == nullptr || route.ledger->rememberMicLamp(state);
    if (writeNow) { writeMicLed(route, state); }
}

void SlotRouter::writeMicLed(const FeedbackRoute& route, std::uint8_t state) {
    switch (route.target(reducer::FeedbackKind::MicLed)) {
    case reducer::FeedbackTarget::Standard:
        if (route.padIndex.has_value()) { deps_.bridge->postMicLed(*route.padIndex, state); }
        return;
    case reducer::FeedbackTarget::DirectUsb:
        if (route.direct.has_value() && deps_.usbManager != nullptr) {
            deps_.usbManager->applyMicMuteLed(*route.direct, state);
        }
        return;
    case reducer::FeedbackTarget::None:
        return;
    }
}

void SlotRouter::deliverRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                               std::uint16_t durationMs) {
    const FeedbackRoute route = liveRoute(slotId);
    const auto command = reducer::rumbleTheUserAllows({strong, weak, durationMs}, route.rumbleOn);
    routeRumble(route, command.strong, command.weak, command.durationMs);
}

void SlotRouter::actuateRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                               std::uint16_t durationMs) {
    routeRumble(liveRoute(slotId), strong, weak, durationMs);
}

void SlotRouter::actuateLightbar(const QString& slotId, std::uint8_t r, std::uint8_t g,
                                 std::uint8_t b) {
    routeLightbar(liveRoute(slotId), r, g, b);
}

void SlotRouter::actuateTriggerEffects(
    const QString& slotId, const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right) {
    routeTriggerEffects(liveRoute(slotId), left, right);
}

void SlotRouter::actuatePlayerLeds(const QString& slotId, std::uint8_t ledMask) {
    routePlayerLeds(liveRoute(slotId), ledMask);
}

void SlotRouter::actuateMicLed(const QString& slotId, std::uint8_t state) {
    routeMicLed(liveRoute(slotId), state);
}

// The bench's buzz ignores the rumble switch: it tests the motors, not the setting. Like every
// bench write it is not the game's, so no lane counts it (rule 5).
void SlotRouter::buzz(const QString& slotId, const reducer::TestBuzz& buzz) {
    writeRumble(liveRoute(slotId), buzz.strong, buzz.weak, buzz.durationMs);
}

void SlotRouter::triggerBuzz(const QString& slotId, const reducer::TestTriggerBuzz& buzz) {
    if (!reducer::slotCarriesTriggerRumble(feedbackInputs(slotId))) { return; }
    const auto padIndex = deps_.processor->find(slotId.toStdString());
    if (!padIndex.has_value()) { return; }
    deps_.bridge->postTriggerRumble(*padIndex, buzz.left, buzz.right, buzz.durationMs);
}

void SlotRouter::holdSurface(const QString& slotId, reducer::BenchSurface surface) {
    ledgerFor(slotId)->hold(surface);
}

void SlotRouter::writeSurface(const QString& slotId, const reducer::SurfaceWrite& write) {
    writeSurfaceTo(liveRoute(slotId), write);
}

void SlotRouter::giveBackSurface(const QString& slotId, reducer::BenchSurface surface) {
    const FeedbackRoute route = liveRoute(slotId);
    reducer::giveBack(*route.ledger, surface,
                      [&](const reducer::SurfaceWrite& write) { writeSurfaceTo(route, write); });
}

// One surface's write for the bench: a step, or the value its end puts back. Neither is the
// game's, so no lane counts it (rule 5); the game's own value was counted when it arrived.
void SlotRouter::writeSurfaceTo(const FeedbackRoute& route, const reducer::SurfaceWrite& write) {
    const reducer::SurfaceValues& v = write.values;
    switch (write.surface) {
    case reducer::BenchSurface::Lightbar:
        writeLightbar(route, v.lightbar.r, v.lightbar.g, v.lightbar.b);
        return;
    case reducer::BenchSurface::PlayerLeds:
        writePlayerLeds(route, v.playerLeds);
        return;
    case reducer::BenchSurface::TriggerEffects:
        writeTriggerEffects(route, v.triggerEffects.left, v.triggerEffects.right);
        return;
    case reducer::BenchSurface::MicLamp:
        writeMicLed(route, v.micLamp);
        return;
    }
}

} // namespace dish
