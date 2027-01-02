// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"

#include "Models/CatalogAdapters.h"
#include "Util/HostBattery.h"
#include "Util/LocalizedCopy.h"
#include "core/Bits.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/reducer/BatteryRouting.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/RumbleRouting.h"
#include "core/reducer/SlotPathFields.h"
#include "core/reducer/TouchpadRouting.h"
#include "core/reducer/UsbTwinDedup.h"

#include <QSet>
#include <QStringList>

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dish {

namespace {

std::int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void stampSlotPath(models::ControllerSlot& s, int vendorId, int productId, bool bluetooth,
                   const std::map<int, reducer::UsbController>& controllers) {
    const reducer::SlotPathFields f =
        reducer::slotPathFields(vendorId, productId, bluetooth, controllers);
    s.pathSupported = f.supported;
    s.pathPhase = f.phase;
    s.desiredPath = f.desired;
    s.directFailure = f.failure;
}

QString padSlotId(const reducer::DirectPadKey& pad) {
    return QString::fromStdString(reducer::directSlotId(pad));
}

bool listsPadOfModel(const std::vector<source::usb::UsbGamepadManager::DirectPad>& pads,
                     int vendorId, int productId) {
    return std::any_of(pads.begin(), pads.end(), [vendorId, productId](const auto& pad) {
        return reducer::isPadOfModel(pad.key, vendorId, productId);
    });
}

template <typename Value>
bool pruneDeparted(QHash<QString, Value>& bySlot,
                   const std::vector<source::usb::UsbGamepadManager::DirectPad>& pads) {
    QSet<QString> live;
    for (const auto& pad : pads) { live.insert(padSlotId(pad.key)); }
    bool pruned = false;
    for (auto it = bySlot.begin(); it != bySlot.end();) {
        if (live.contains(it.key())) {
            ++it;
        } else {
            it = bySlot.erase(it);
            pruned = true;
        }
    }
    return pruned;
}

std::vector<int>
directSyntheticIds(const std::vector<source::usb::UsbGamepadManager::DirectPad>& pads) {
    std::vector<int> present;
    present.reserve(pads.size());
    for (const auto& pad : pads) { present.push_back(pad.syntheticId); }
    return present;
}

} // namespace

void AppModel::onBridgeDevicesChanged() {
    // Configure at device-add, never per event. The bridge already installed
    // its default at attach; a saved override overwrites it here. Departed
    // devices are pruned so a re-plug re-applies.
    const auto devices = bridge_->devices();
    QSet<QString> present;
    for (const auto& d : devices) {
        present.insert(d.id);
        if (deadzonePushedDevices_.contains(d.id)) { continue; }
        deadzonePushedDevices_.insert(d.id);
        if (auto dz = deadzoneRepo_.deadzonesFor(d.id)) {
            processor_.setDeadzones(d.id.toStdString(), {dz->stickFlat, dz->triggerFlat});
        }
    }
    for (auto it = deadzonePushedDevices_.begin(); it != deadzonePushedDevices_.end();) {
        it = present.contains(*it) ? std::next(it) : deadzonePushedDevices_.erase(it);
    }

    // A freshly-attached generic pad must decode under its saved remap from the
    // FIRST report, hence the re-push on every device change.
    pushJoystickRemapsToBridge();

    // Keep dynamic prompt bar glyph family aligned with the active controller
    // (prefer built-in handheld controller if present, else first connected pad).
    const input::SDLGamepadBridge::Device* primary = nullptr;
    for (const auto& d : devices) {
        if (reducer::isHostBuiltInPad(d.vendorId, d.productId)) {
            primary = &d;
            break;
        }
        if (primary == nullptr) { primary = &d; }
    }
    if (primary != nullptr) {
        gamepadNav_.updateActiveFamily(primary->vendorId, primary->productId, primary->name);
    }

    // An SDL device appearing or disappearing is a framework up/down signal for
    // the USB FSM, since SDL is the "framework" path here.
    syncFrameworkPresence();

    rebuild();
}

void AppModel::applyDeadzones(const QString& deviceId, const input::deadzone::Deadzones& dz) {
    processor_.setDeadzones(deviceId.toStdString(), {dz.stickFlat, dz.triggerFlat});
}

void AppModel::pushJoystickRemapsToBridge() {
    // Keys are "%04x:%04x" vid:pid strings; the bridge keys by two ints. A
    // malformed key is skipped rather than fatal, for forward-compat with a
    // future key format.
    for (const auto& [key, remap] : joystickRemapStore_.state().value()) {
        const auto colon = key.find(':');
        if (colon == std::string::npos) { continue; }
        bool okV = false;
        bool okP = false;
        const int vendorId =
            static_cast<int>(QString::fromStdString(key.substr(0, colon)).toUInt(&okV, 16));
        const int productId =
            static_cast<int>(QString::fromStdString(key.substr(colon + 1)).toUInt(&okP, 16));
        if (!okV || !okP) { continue; }
        bridge_->setJoystickRemap(vendorId, productId, remap);
    }
}

input::JoystickRemap AppModel::remapFor(int vendorId, int productId) const {
    if (const auto r = joystickRemapStore_.remapFor(vendorId, productId)) { return *r; }
    return input::JoystickRemap{};
}

void AppModel::setJoystickRemap(int vendorId, int productId, const input::JoystickRemap& remap) {
    // The store subscription re-pushes the whole set into the bridge, so the new
    // layout takes effect on the next report.
    joystickRemapStore_.setRemap(vendorId, productId, remap);
}

void AppModel::clearJoystickRemap(int vendorId, int productId) {
    // The store-driven re-push only INSTALLS present entries, never erases a
    // dropped one, so the bridge needs the explicit clear or it keeps the stale
    // remap.
    joystickRemapStore_.clearRemap(vendorId, productId);
    bridge_->clearJoystickRemap(vendorId, productId);
}

void AppModel::setInputCaptureEnabled(bool enabled) { bridge_->setJoystickCaptureEnabled(enabled); }

void AppModel::onUsbNotice(const reducer::UsbController& c, reducer::UsbNotice notice) {
    // Fall back to a generic noun when the FSM controller has no name yet.
    const QString name = c.name.empty() ? util::localizedCopy(util::CopyKey::GenericController)
                                        : QString::fromStdString(c.name);
    QString msg;
    switch (notice) {
    case reducer::UsbNotice::SwitchToDirectFailed:
        msg = util::localizedCopy(util::CopyKey::UsbSwitchToDirectFailed, name);
        break;
    case reducer::UsbNotice::NeedsReplug:
        msg = util::localizedCopy(util::CopyKey::UsbNeedsReplug, name);
        break;
    case reducer::UsbNotice::RolledBackToDirect:
        msg = util::localizedCopy(util::CopyKey::UsbStayedOnDirect, name);
        break;
    case reducer::UsbNotice::RestoreFailed:
        msg = util::localizedCopy(util::CopyKey::UsbRestoreToStandardFailed, name);
        break;
    }
    if (!msg.isEmpty()) { emit errorMessage(msg); }
}

// True when a rate moved or a departed pad's rate was dropped, either of which the slot list
// renders.
bool AppModel::applyUsbPollRates(const DirectPads& pads) {
    source::usb::UsbDeviceGateway* gw = usbGateway_.get();
    const auto updates = usbPollSampler_.sampleAll(
        steadyNowMs(), directSyntheticIds(pads),
        [gw](int id) -> std::int64_t { return gw != nullptr ? gw->completionCount(id) : 0; });
    if (updates.empty()) { return false; }

    // The sampler is keyed by syntheticId but the UI's slot id is the pad's, so they are
    // translated here while both are in hand. A first sample emits no update and an idle one
    // emits 0; 0 reads as "pending".
    QHash<int, int> bySyntheticId;
    for (const auto& u : updates) { bySyntheticId.insert(u.deviceId, u.rateHz); }
    bool changed = false;
    for (const auto& pad : pads) {
        const auto it = bySyntheticId.constFind(pad.syntheticId);
        if (it == bySyntheticId.constEnd()) { continue; }
        const QString slotId = padSlotId(pad.key);
        if (usbPollRateHz_.value(slotId, -1) != it.value()) {
            usbPollRateHz_.insert(slotId, it.value());
            changed = true;
        }
    }
    return pruneDeparted(usbPollRateHz_, pads) || changed;
}

void AppModel::drainPendingUsbScan() {
    std::optional<std::vector<source::usb::UsbDeviceInfo>> scan;
    {
        std::lock_guard<std::mutex> lock(pendingUsbScanMutex_);
        scan = std::move(pendingUsbScan_);
        pendingUsbScan_.reset();
    }
    if (scan.has_value()) { onUsbScanReady(*scan); }
}

void AppModel::onUsbScanReady(const std::vector<source::usb::UsbDeviceInfo>& scan) {
    if (usbManager_ == nullptr) { return; }
    usbManager_->reconcileWithScan(scan);
    if (usbManager_->hasPendingDepartures() && !usbDepartureConfirmPending_) {
        usbDepartureConfirmPending_ = true;
        QTimer::singleShot(300, this, [this] {
            usbDepartureConfirmPending_ = false;
            if (usbGateway_ != nullptr) { usbGateway_->requestScan(); }
        });
    }
    const DirectPads pads = usbManager_->directPads();
    if (applyUsbPollRates(pads)) {
        bool rateMoved = false;
        for (auto& s : state_.slotList) {
            const int nextPoll = usbPollRateHz_.value(s.id, 0);
            if (s.liveRates.directPollHz != nextPoll) {
                s.liveRates.directPollHz = nextPoll;
                rateMoved = true;
            }
        }
        if (rateMoved) { emit slotRatesChanged(); }
    }
    syncTrackpadPicks();
    if (pruneDeparted(usbPadBattery_, pads)) { rebuild(); }
    resolveAudioRoutes();
    updateUsbClaimsTimer();
}

void AppModel::updateUsbClaimsTimer() {
    if (usbScanTimer_ == nullptr || usbManager_ == nullptr) { return; }
    bool anyActiveDirect = !usbManager_->directPads().empty();
    if (!anyActiveDirect) {
        for (const auto& entry : usbManager_->controllers()) {
            const reducer::UsbController& controller = entry.second;
            if (controller.phase == reducer::UsbPhase::Direct ||
                controller.phase == reducer::UsbPhase::Claiming ||
                controller.phase == reducer::UsbPhase::AwaitingFramework) {
                anyActiveDirect = true;
                break;
            }
        }
    }
    const bool shouldRun = appStarted_ && anyActiveDirect;
    if (shouldRun) {
        if (!usbScanTimer_->isActive()) { usbScanTimer_->start(); }
        if (usbEventsTimer_ != nullptr && !usbEventsTimer_->isActive()) {
            usbEventsTimer_->start();
        }
    } else {
        if (usbScanTimer_->isActive()) { usbScanTimer_->stop(); }
        if (usbEventsTimer_ != nullptr && usbEventsTimer_->isActive()) { usbEventsTimer_->stop(); }
    }
}

void AppModel::drainUsbReaderEvents() {
    PendingUsbMicMute micEvent;
    while (pendingUsbMicMutes_.pop(micEvent)) { onPadMicMuteChanged(micEvent.pad, micEvent.muted); }
    PendingUsbBattery batEvent;
    while (pendingUsbBatteries_.pop(batEvent)) {
        onPadBatteryChanged(batEvent.pad, batEvent.level, batEvent.status);
    }
}

void AppModel::pollUsbDirect() {
    if (usbManager_ == nullptr) { return; }
    drainUsbReaderEvents();
    // Active-claim maintenance only (zero /sys/class/hidraw scanning on the GUI thread).
    // If a Direct claim's reader died (e.g. dongle re-enumeration), trigger an off-thread
    // rescan so it can be re-claimed promptly.
    if (usbManager_->pollActiveClaims() && usbGateway_ != nullptr) { usbGateway_->requestScan(); }

    // ONE snapshot for the whole pass: directPads() returns BY VALUE.
    const DirectPads pads = usbManager_->directPads();
    if (applyUsbPollRates(pads)) {
        bool rateMoved = false;
        for (auto& s : state_.slotList) {
            const int nextPoll = usbPollRateHz_.value(s.id, 0);
            if (s.liveRates.directPollHz != nextPoll) {
                s.liveRates.directPollHz = nextPoll;
                rateMoved = true;
            }
        }
        if (rateMoved) { emit slotRatesChanged(); }
    }
    syncTrackpadPicks();
    // The charge readings prune on the same rule, so a re-claimed pad starts from its own first
    // report rather than the last pad's.
    if (pruneDeparted(usbPadBattery_, pads)) { rebuild(); }

    heartbeatDirectBatteries();
    // Claims move on this poll, and a claimed pad is what makes an endpoint matchable at all.
    // Cheap when nothing moved: the resolve compares before it publishes.
    resolveAudioRoutes();
    updateUsbClaimsTimer();
}

void AppModel::onPadBatteryChanged(const reducer::DirectPadKey& pad, std::uint8_t level,
                                   std::uint8_t status) {
    const QString slotId = padSlotId(pad);
    const reducer::BatterySample sample{level, status};
    if (const auto it = usbPadBattery_.constFind(slotId);
        it != usbPadBattery_.constEnd() && *it == sample) {
        return;
    }
    usbPadBattery_.insert(slotId, sample);
    rebuild();
}

void AppModel::heartbeatDirectBatteries() {
    if (usbManager_ == nullptr) { return; }
    const auto now = std::chrono::steady_clock::now();
    QSet<QString> live;
    for (const auto& directPad : usbManager_->directPads()) {
        const QString slotId = padSlotId(directPad.key);
        live.insert(slotId);
        const auto sentAt = usbBatterySentAt_.constFind(slotId);
        if (sentAt != usbBatterySentAt_.constEnd() &&
            now - *sentAt < std::chrono::seconds(reducer::kBatteryReportIntervalSeconds)) {
            continue;
        }
        usbBatterySentAt_.insert(slotId, now);
        // Forwarded unconditionally on the cadence, like the SDL bridge's:
        // MSG_BATTERY is a heartbeat, and a lost one self-heals next tick.
        const auto host = util::readHostBattery();
        std::optional<reducer::BatterySample> pad;
        if (const auto it = usbPadBattery_.constFind(slotId); it != usbPadBattery_.constEnd()) {
            pad = *it;
        }
        const auto routed =
            reducer::resolveBattery(pad, reducer::BatterySample{host.level, host.status});
        router_->sendBattery(slotId, routed.wire.level, routed.wire.status);
    }
    // A slot that left Direct sends again from its first tick if it comes back.
    for (auto it = usbBatterySentAt_.begin(); it != usbBatterySentAt_.end();) {
        if (live.contains(it.key())) {
            ++it;
        } else {
            it = usbBatterySentAt_.erase(it);
        }
    }
}

void AppModel::onUsbDirectChanged() {
    // Safe to call re-entrantly from a UsbDirectObserver effect: the manager
    // runs effects with its own lock released, and rebuild() only takes a fresh
    // snapshot of controllers().
    rebuild();
    resolveAudioRoutes();
    updateUsbClaimsTimer();

    // A Direct->Standard pick parks the controller in AwaitingFramework, but on
    // the SDL twin never left bridge_->devices(), so
    // syncFrameworkPresence's appearance diff won't re-fire FrameworkUp. QUEUED
    // because this callback came from inside applyEvent's effect dispatch and
    // settling re-enters applyEvent, which would mutate FSM state mid-dispatch.
    // The settle is idempotent, so the queued pass terminates.
    QMetaObject::invokeMethod(
        this, [this] { settleAwaitingFrameworkControllers(); }, Qt::QueuedConnection);
}

void AppModel::settleAwaitingFrameworkControllers() {
    if (usbManager_ == nullptr) { return; }
    // From the LIVE device list, not the last-pass cache, so a genuinely gone
    // device is absent here and left to time out into RestoreStuck/NeedsReplug
    // rather than getting a spurious FrameworkUp.
    QSet<int> present;
    for (const auto& d : bridge_->devices()) {
        if (d.vendorId == 0 || d.productId == 0) { continue; }
        present.insert(bits::packHigh16Low16(d.vendorId, d.productId));
    }
    for (const auto& [key, c] : usbManager_->controllers()) {
        if (reducer::shouldSettleAwaitingFramework(c.phase, present.contains(key))) {
            usbManager_->onFrameworkUp(c.vendorId, c.productId, key);
        }
    }
}

void AppModel::syncFrameworkPresence() {
    if (usbManager_ == nullptr) { return; }
    // The FSM's bind effect needs a frameworkId, so the model's vpKey stands in
    // as a stable surrogate: this path binds by slot-id string, not the
    // numeric id, so only the up/down transitions matter.
    QSet<int> current;
    for (const auto& d : bridge_->devices()) {
        if (d.vendorId == 0 || d.productId == 0) { continue; }
        const int key = bits::packHigh16Low16(d.vendorId, d.productId);
        current.insert(key);
        if (!lastFrameworkVpKeys_.contains(key)) {
            usbManager_->onFrameworkUp(d.vendorId, d.productId, key);
        }
    }
    for (int key : lastFrameworkVpKeys_) {
        if (!current.contains(key)) {
            const std::uint32_t word = bits::asUint32(key);
            const int vendorId = static_cast<int>(word >> 16U);
            const int productId = static_cast<int>(word & 0xFFFFU);
            usbManager_->onFrameworkDown(vendorId, productId);
        }
    }
    lastFrameworkVpKeys_ = current;

    // Level-triggered, not only the appearance edge above: the SDL twin is
    // continuously present while a pad is claimed for Direct, so a controller
    // parked in AwaitingFramework by a release would never see a fresh edge. A
    // genuinely gone device is not in `current`, so its Timeout path is intact.
    for (const auto& [key, c] : usbManager_->controllers()) {
        if (reducer::shouldSettleAwaitingFramework(c.phase, current.contains(key))) {
            usbManager_->onFrameworkUp(c.vendorId, c.productId, key);
        }
    }
}

// Twin-dedup: a pad visible to BOTH SDL and the raw-HID gateway must stream via exactly
// one path. The hidden set goes into the bridge so those ids never reach the wire, their slots are
// dropped so they get no binding, and the synthetics are added in their place.
std::set<std::string>
AppModel::hideSdlTwinsOfClaimedPads(const DirectPads& pads,
                                    const QList<input::SDLGamepadBridge::Device>& sdlDevices) {
    std::vector<reducer::SyntheticTwin> synthetics;
    synthetics.reserve(pads.size());
    for (const auto& pad : pads) { synthetics.push_back({pad.key.vendorId, pad.key.productId}); }
    std::vector<reducer::RoutedDevice> routed;
    routed.reserve(static_cast<std::size_t>(sdlDevices.size()));
    for (const auto& d : sdlDevices) {
        routed.push_back(
            {d.id.toStdString(), d.vendorId, d.productId, /*disconnecting=*/false, d.bluetooth});
    }
    const std::set<std::string> hidden = reducer::suppressedRoutedIds(synthetics, routed);
    const std::unordered_set<std::string> hiddenSet(hidden.begin(), hidden.end());
    bridge_->setSuppressedDeviceIds(hiddenSet);
    return hidden;
}

void AppModel::appendSdlSlots(const QList<input::SDLGamepadBridge::Device>& sdlDevices,
                              const std::set<std::string>& hidden,
                              const std::map<int, reducer::UsbController>& controllers,
                              QList<models::ControllerSlot>& next,
                              std::vector<reducer::PresentSlot>& presentPads) {
    for (const auto& d : sdlDevices) {
        // Skip the SDL twin of an active USB-direct claim — it streams via raw-HID.
        if (hidden.count(d.id.toStdString()) != 0) { continue; }
        models::ControllerSlot s;
        s.id = d.id;
        s.vendorId = d.vendorId;
        s.productId = d.productId;
        s.hostBuiltIn = reducer::isHostBuiltInPad(d.vendorId, d.productId);
        if (s.hostBuiltIn) {
            s.name = (d.vendorId == 0x28DE && d.productId == 0x1205)
                         ? util::localizedCopy(util::CopyKey::SteamDeckControls)
                         : util::localizedCopy(util::CopyKey::BuiltInControls);
        } else {
            s.name = d.name;
        }
        s.padIdentity = d.identity;
        s.capabilities.hasMotion = d.motionCapable;
        s.capabilities.hasLightbar = d.hasLightbar;
        s.capabilities.hasTouchpad = d.hasTouchpad;
        s.capabilities.hasRumble = d.hasRumble;
        // Only meaningful on the Direct path, and a Bluetooth pad has none.
        s.verifiedModel = !d.bluetooth && directLayoutKnown(d.vendorId, d.productId);
        s.capabilities.batteryLevel = d.batteryLevel;
        s.capabilities.batteryStatus = d.batteryStatus;
        // Only a raw joystick decodes through the remappable mapJoystick path;
        // synthetics below keep the false default.
        s.remappable = d.isRawJoystick;
        s.bluetooth = d.bluetooth;
        stampSlotPath(s, d.vendorId, d.productId, d.bluetooth, controllers);
        presentPads.push_back({d.id.toStdString(), d.vendorId, d.productId});
        next.append(s);
    }
}

// The model a tracked pad's attach pinned. A pad the manager no longer tracks answers from the
// compiled tables, the model an attach with no database pins.
controllerdb::PadModel AppModel::pinnedModelOf(const reducer::DirectPadKey& pad) const {
    const std::optional<controllerdb::PadModel> pinned =
        usbManager_ != nullptr ? usbManager_->modelFor(pad) : std::nullopt;
    return pinned.value_or(controllerdb::modelWithoutDatabase(pad.vendorId, pad.productId));
}

controllerdb::PadModel AppModel::pinnedModelOf(int vendorId, int productId) const {
    const std::optional<controllerdb::PadModel> pinned =
        usbManager_ != nullptr ? usbManager_->modelOf(vendorId, productId) : std::nullopt;
    return pinned.value_or(controllerdb::modelWithoutDatabase(vendorId, productId));
}

// Whether the Direct path knows a Standard pad's report layout: its pinned model's verdict where
// the hidraw gateway tracks the pad, the vendor's fast lane where it does not.
bool AppModel::directLayoutKnown(int vendorId, int productId) const {
    return pinnedModelOf(vendorId, productId).autoClaims;
}

void AppModel::appendDirectSlots(const std::map<int, reducer::UsbController>& controllers,
                                 const DirectPads& pads, QList<models::ControllerSlot>& next,
                                 std::vector<reducer::PresentSlot>& presentPads) {
    // One slot per USB-direct pad: a claimed model's own, and each receiver slot
    // with its controller connected. Its id is the pad's slot id the read loop
    // publishes under, so binding it routes the decoded reports through the
    // existing hub machinery.
    for (const auto& pad : pads) {
        const auto cit =
            controllers.find(reducer::slotPathVpKey(pad.key.vendorId, pad.key.productId));
        if (cit == controllers.end()) { continue; }
        const reducer::UsbController& c = cit->second;
        models::ControllerSlot s;
        s.id = padSlotId(pad.key);
        s.name = QString::fromStdString(c.name);
        s.vendorId = c.vendorId;
        s.productId = c.productId;
        const controllerdb::PadModel model = pinnedModelOf(pad.key);
        const auto parser = model.parser;
        s.capabilities.hasMotion = input::usbparse::parserHasImu(parser);
        s.capabilities.hasLightbar = input::usbout::parserHasLightbar(parser);
        // The raw-HID decoder reads the DS4 / DualSense touch block directly, so
        // a claimed pad of that family keeps the touchpad its SDL twin had.
        s.capabilities.hasTouchpad = input::usbparse::parserHasTouchpad(parser);
        // The pad's motors, not the path's actuator: the wire fold drops rumble
        // for a Direct claim, but the capability table's input layer still says
        // the hardware exists so the refusal lands on the Link row.
        s.capabilities.hasRumble = input::usbparse::parserHasRumble(parser);
        s.verifiedModel = model.autoClaims;
        s.usbDirect = true;
        s.liveRates.directPollHz = usbPollRateHz_.value(s.id, 0);
        // The pad's own charge from its IN report; unknown until the first
        // report with the status byte lands. The wire carries the lower of
        // this and the host battery (heartbeatDirectBatteries).
        const auto battery = usbPadBattery_.value(s.id, reducer::kUnknownBatterySample);
        s.capabilities.batteryLevel = battery.level;
        s.capabilities.batteryStatus = battery.status;
        // A synthetic IS a USB-direct controller, so it is always
        // path-supported; the mapper reads phase/desired/failure off its
        // model's entry, keyed by vid/pid, which every pad of the model shares.
        stampSlotPath(s, c.vendorId, c.productId, /*bluetooth=*/false, controllers);
        presentPads.push_back({s.id.toStdString(), c.vendorId, c.productId});
        next.append(s);
    }
}

void AppModel::appendAwaitingClaimSlots(const std::map<int, reducer::UsbController>& controllers,
                                        const DirectPads& pads, QList<models::ControllerSlot>& next,
                                        std::vector<reducer::PresentSlot>& presentPads) {
    // A tracked model whose stand-alone identity is not a gamepad (the Steam
    // Controller emulates a keyboard and mouse) never gets an SDL row and has
    // no synthetic until a claim succeeds — without a card of its own there
    // would be nothing to pick Direct from. A model's own pad takes the card's
    // id (reducer::directSlotId); a receiver's pads take their slots' ids, so
    // its card carries no binding, and it stays while none of them is connected.
    for (const auto& [key, c] : controllers) {
        const controllerdb::PadModel model = pinnedModelOf(c.vendorId, c.productId);
        const bool receiver = model.isReceiver();
        const auto card =
            reducer::modelCardFor(c, listsPadOfModel(pads, c.vendorId, c.productId), receiver);
        if (!card.has_value()) { continue; }
        models::ControllerSlot s;
        s.id = QString::fromStdString(std::to_string(key));
        s.waitingForController = card->waitingForController;
        s.bindable = card->bindable;
        s.name = QString::fromStdString(c.name);
        s.vendorId = c.vendorId;
        s.productId = c.productId;
        const auto parser = model.parser;
        s.capabilities.hasMotion = input::usbparse::parserHasImu(parser);
        s.capabilities.hasTouchpad = input::usbparse::parserHasTouchpad(parser);
        s.capabilities.hasRumble = input::usbparse::parserHasRumble(parser);
        s.capabilities.hasLightbar = input::usbout::parserHasLightbar(parser);
        stampSlotPath(s, c.vendorId, c.productId, /*bluetooth=*/false, controllers);
        presentPads.push_back({s.id.toStdString(), c.vendorId, c.productId});
        next.append(s);
    }
}

void AppModel::crossReferenceBindings(QList<models::ControllerSlot>& next) {
    const auto bindings = hub_->bindings();
    QHash<QString, int> satOrdinals;
    for (auto& s : next) {
        const SlotHardware hw = slotHardware(s.id);
        s.capabilities.hasTriggerEffects = hw.hasTriggerEffects;
        s.capabilities.hasTriggerRumble = hw.hasTriggerRumble;
        s.capabilities.hasMicRoute = slotCarriesMicSource(s.id);
        s.capabilities.hasSpeakerRoute = slotCarriesSpeakerSink(s.id);
        s.capabilities.hasHapticRoute = slotCarriesHapticSink(s.id);
        // The mute control shows exactly where the descriptor claims a mic:
        // the same fold the hub's capability fn makes (route AND toggle), so
        // the card and the wire cannot disagree about whether a microphone
        // exists to mute. The muted flag is the LOCAL truth, host lamp writes
        // notwithstanding.
        s.micArmed = s.capabilities.hasMicRoute && micEnabledStore_.isEnabled(s.id.toStdString());
        s.micMuted = micMuteStore_.isMuted(s.id.toStdString());
        const auto cid = bindings.value(s.id);
        // A Moonlight binding is a binding: the card, the accounting and the
        // apply readback all key on boundConnectionId, so a pad driving a
        // GameStream host has to report one too. The two tables are exclusive.
        const QString moonHost = cid.isEmpty() ? moonlight_->boundHostFor(s.id) : QString();
        if (!moonHost.isEmpty()) {
            s.boundConnectionId = moonHost;
            s.boundStatus = moonlightSummary(moonHost);
            s.isMoonlightBinding = true;
            s.bindingHostCapacity = static_cast<int>(moonlight::kMaxPads);
            if (const auto number = moonlight_->controllerNumber(s.id)) {
                s.bindingSlotOrdinal = static_cast<int>(*number) + 1;
            }
            const int storedType = moonlightBindingType(moonHost, s.id);
            const std::uint8_t resolvedType =
                moonlight::resolveControllerType(storedType, s.capabilities.hasMotion);
            if (storedType == repository::kMoonlightControllerTypeAuto) {
                s.emulateName = util::localizedCopy(util::CopyKey::EmulateAuto);
            } else if (resolvedType == moonproto::kControllerTypePs) {
                s.emulateName = util::localizedCopy(util::CopyKey::EmulatePlayStation);
            } else if (resolvedType == moonproto::kControllerTypeNintendo) {
                s.emulateName = util::localizedCopy(util::CopyKey::EmulateNintendo);
            } else {
                s.emulateName = util::localizedCopy(util::CopyKey::EmulateXbox);
            }
        } else if (!cid.isEmpty()) {
            s.boundConnectionId = cid;
            s.boundStatus = hub_->summary(cid);
            s.isMoonlightBinding = false;
            const int nextOrdinal = satOrdinals.value(cid, 0) + 1;
            satOrdinals.insert(cid, nextOrdinal);
            s.bindingSlotOrdinal = nextOrdinal;
            const auto* conn = wifi_->get(cid);
            if (conn != nullptr && s.connected()) { s.bindingResult = conn->slotApplyResult(s.id); }
            s.bindingHostCapacity =
                conn != nullptr ? std::clamp(conn->maxControllers(), 1, 16) : 16;
            // Server-localized catalog text; left empty, and the suffix
            // omitted, when no catalog row matches.
            const int type = resolveControllerType(s.id);
            for (const auto& t : pickableTypesFor(s.id)) {
                if (t.type == type) {
                    s.emulateName = t.shortName;
                    break;
                }
            }
        }
        // Preserve the measured stream rates across the rebuild. directPollHz
        // was already set on the synthetic above, so keep it.
        const auto rit = liveRatesBySlot_.constFind(s.id);
        if (rit != liveRatesBySlot_.constEnd()) {
            const int keepPoll = s.liveRates.directPollHz;
            s.liveRates = rit.value();
            s.liveRates.directPollHz = keepPoll;
        }
    }
}

std::optional<std::pair<int, int>> AppModel::boundPadIdentity(const QString& slotId) const {
    const std::string id = slotId.toStdString();
    // A slot on screen answers for itself.
    if (const auto shown = reducer::padIdentityFor(id, presentPads_)) { return shown; }
    // A framework twin hidden by an active claim is absent from the slot list
    // but still enumerated by SDL: a pad that MOVED, not one that left.
    for (const auto& d : bridge_->devices()) {
        if (d.id != slotId) { continue; }
        const std::optional<std::pair<int, int>> identity = std::make_pair(d.vendorId, d.productId);
        return reducer::isPadIdentity(identity) ? identity : std::nullopt;
    }
    // A synthetic slot id packs its own (vid, pid), so a just-released claim
    // still names the pad it belonged to. Whether that pad is still here is the
    // gate's question, not this one's. A receiver slot's names none, so its
    // binding leaves with its controller (reducer::departedPadIdentity).
    const std::optional<reducer::DirectPadKey> pad = reducer::parseDirectSlotId(id);
    if (!pad.has_value()) { return std::nullopt; }
    const std::optional<std::pair<int, int>> packed = reducer::departedPadIdentity(*pad);
    if (reducer::isPadIdentity(packed)) { return packed; }
    return std::nullopt;
}

std::uint8_t AppModel::slotBatteryLevel(const QString& slotId) const {
    // The bridge is the only publisher: a synthetic slot's charge arrives on the
    // same battery stream, keyed by the same slot id.
    for (const auto& d : bridge_->devices()) {
        if (d.id == slotId) { return d.batteryLevel; }
    }
    return net::SatelliteClient::kBatteryLevelUnknown;
}

AppModel::SlotHardware AppModel::slotHardware(const QString& slotId) const {
    return router_->slotHardware(slotId);
}

reducer::SlotFeedbackInputs AppModel::feedbackInputs(const QString& slotId) const {
    return router_->feedbackInputs(slotId);
}

bool AppModel::slotCarriesMicSource(const QString& slotId) const {
    return reducer::slotCarriesMicCapture(feedbackInputs(slotId));
}

bool AppModel::slotCarriesSpeakerSink(const QString& slotId) const {
    return reducer::slotCarriesSpeakerPlayout(feedbackInputs(slotId));
}

bool AppModel::slotCarriesHapticSink(const QString& slotId) const {
    return reducer::slotCarriesHapticPlayout(feedbackInputs(slotId));
}

std::uint8_t AppModel::declaredTouchpadMode(const QString& slotId) const {
    if (!featureSettings_->touchpadEnabled()) { return proto::kTouchpadModeOff; }
    const QString connId = hub_->bindings().value(slotId);
    const auto catalog = connId.isEmpty() ? std::nullopt : catalogRepo_.cached(connId);
    const input::usbparse::SteamTrackpads steam = steamTrackpadsFor(slotId);
    if (steam != input::usbparse::SteamTrackpads::None) {
        return reducer::declaredSteamTouchpadMode(trackpadPickStore_.pickFor(slotId.toStdString()),
                                                  steam, resolveControllerType(slotId), catalog);
    }
    const auto stored =
        connId.isEmpty() ? std::nullopt : touchpadModeStore_.modeFor(connId.toStdString());
    return reducer::declaredTouchpadMode(stored, slotHardware(slotId).hasTouchpad,
                                         resolveControllerType(slotId), catalog);
}

input::usbparse::SteamTrackpads AppModel::steamTrackpadsFor(const QString& slotId) const {
    return slotHardware(slotId).steamTrackpads;
}

input::usbparse::TrackpadPick AppModel::trackpadPickFor(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    const auto catalog = connId.isEmpty() ? std::nullopt : catalogRepo_.cached(connId);
    return reducer::boundTrackpadPick(trackpadPickStore_.pickFor(slotId.toStdString()),
                                      steamTrackpadsFor(slotId), resolveControllerType(slotId),
                                      catalog);
}

void AppModel::setSlotTrackpadPick(const QString& slotId, const std::string& pick) {
    if (slotId.isEmpty()) { return; }
    trackpadPickStore_.setPick(slotId.toStdString(), pick);
    republishSlotCaps(slotId);
}

void AppModel::syncTrackpadPicks() {
    if (usbManager_ == nullptr) { return; }
    for (const auto& directPad : usbManager_->directPads()) {
        const QString slotId = padSlotId(directPad.key);
        if (steamTrackpadsFor(slotId) == input::usbparse::SteamTrackpads::None) { continue; }
        usbManager_->setTrackpadPick(directPad.key, trackpadPickFor(slotId));
    }
}

bool AppModel::benchOffers(const QString& slotId, reducer::BenchItem item) const {
    return reducer::benchOffers(feedbackInputs(slotId), item);
}

void AppModel::deliverRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                             std::uint16_t durationMs) {
    router_->deliverRumble(slotId, strong, weak, durationMs);
}

void AppModel::stopMotors(const QString& slotId) {
    actuateRumble(slotId, reducer::kRumbleStop.strong, reducer::kRumbleStop.weak,
                  reducer::kRumbleStop.durationMs);
}

void AppModel::actuateRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                             std::uint16_t durationMs) {
    router_->actuateRumble(slotId, strong, weak, durationMs);
}

void AppModel::actuateLightbar(const QString& slotId, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b) {
    router_->actuateLightbar(slotId, r, g, b);
}

void AppModel::actuateTriggerEffects(
    const QString& slotId, const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right) {
    router_->actuateTriggerEffects(slotId, left, right);
}

void AppModel::actuatePlayerLeds(const QString& slotId, std::uint8_t ledMask) {
    router_->actuatePlayerLeds(slotId, ledMask);
}

void AppModel::actuateMicLed(const QString& slotId, std::uint8_t state) {
    router_->actuateMicLed(slotId, state);
}

// Stays long because its steps are one guarded sequence: the notices are read before the detach
// that would erase them, the re-entrancy guard spans the whole, and the toasts wait for it to
// clear. A function per step would hand the guard and the notices back and forth.
void AppModel::applyBindingPresence() {
    if (bindingPresenceInFlight_) { return; }
    const auto bindings = hub_->bindings();
    std::vector<reducer::BoundSlot> rows;
    rows.reserve(static_cast<std::size_t>(bindings.size()));
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        reducer::BoundSlot row;
        row.slotId = it.key().toStdString();
        row.connId = it.value().toStdString();
        row.identity = boundPadIdentity(it.key());
        rows.push_back(std::move(row));
    }
    const auto actions = reducer::resolveBindingPresence(presentPads_, rows);
    if (actions.empty()) { return; }

    bindingPresenceInFlight_ = true;
    // Composed BEFORE the detach: unbind() re-derives the hub's summaries, so
    // the satellite's label must be read while the binding still exists. A
    // migration is silent on purpose — the pad never left, only its slot id
    // changed, and announcing that trains the user to ignore the channel.
    QStringList notices;
    for (const auto& action : actions) {
        if (action.kind == reducer::BindingPresenceKind::Unbind) {
            const auto summary = hub_->summary(QString::fromStdString(action.connId));
            notices.append(summary ? summary->label : QString());
        }
        // unbind() DELETEs the controller on a live session, so the phantom
        // leaves the satellite now rather than at the next reaper timeout.
        hub_->unbind(QString::fromStdString(action.slotId));
        if (action.kind == reducer::BindingPresenceKind::Migrate) {
            // Before the bind, which reads the motion and audio switches into the descriptor.
            source::carrySlotSwitches(slotSwitches_, action.slotId, action.toSlotId);
            featureSettings_->carrySlotLightbar(QString::fromStdString(action.slotId),
                                                QString::fromStdString(action.toSlotId));
            hub_->bind(QString::fromStdString(action.toSlotId),
                       QString::fromStdString(action.connId));
        }
    }
    bindingPresenceInFlight_ = false;

    // Only now, with the guard clear and the state settled: a toast is UI, and
    // whatever it reaches must be free to call back into this model.
    for (const auto& label : notices) {
        emit errorMessage(
            label.isEmpty()
                ? util::localizedCopy(util::CopyKey::ControllerDisconnectedUnbound)
                : util::localizedCopy(util::CopyKey::ControllerDisconnectedUnboundFrom, label));
    }
}

// A database that lands is a new snapshot for the next attach; a pad already attached keeps the
// model it was pinned to. Only a new active catalog is installed, not every status change.
void AppModel::refreshPadModels() {
    if (controllerDbStore_ == nullptr) { return; }
    const controllerdb::CatalogPtr active = controllerDbStore_->active();
    const bool sameDatabase = padModelsActive_ != nullptr && active == padModelsActive_;
    if (sameDatabase) { return; }
    padModelsActive_ = active;
    // ControllerDbStore eagerly loads bundled whenever active has any inert or
    // Flagged record, so bundledIfLoaded() supplies fallback when needed and
    // stays null only when active needs none.
    padModels_.install(active, controllerDbStore_->bundledIfLoaded());
}

// A pad is matched once, when its slot appears: a database that lands later applies at its next
// attach. Only the Direct path observes the hardware, so only a Direct slot is checked.
void AppModel::refreshAttachedIdentities() {
    const controllerdb::CatalogPtr catalog =
        controllerDbStore_ != nullptr ? controllerDbStore_->active() : nullptr;
    if (catalog == nullptr) {
        attachedIdentities_.clear();
        return;
    }
    std::vector<controllerdb::PadAttach> present;
    for (const auto& slot : state_.slotList) {
        const bool identified = slot.vendorId != 0 || slot.productId != 0;
        if (!identified) { continue; }
        controllerdb::PadAttach pad;
        pad.slotId = slot.id.toStdString();
        pad.id = controllerdb::DeviceId{static_cast<std::uint16_t>(slot.vendorId),
                                        static_cast<std::uint16_t>(slot.productId)};
        pad.bluetooth = slot.bluetooth;
        if (slot.usbDirect) {
            const std::optional<source::usb::UsbDeviceInfo> device = directDeviceFor(slot.id);
            if (device.has_value()) { pad.observed = device->observedEndpoints(); }
        }
        present.push_back(std::move(pad));
    }
    attachedIdentities_ = controllerdb::reconcileAttached(attachedIdentities_, present, *catalog);
}

std::optional<controllerdb::AttachedIdentity>
AppModel::attachedIdentity(const QString& slotId) const {
    const auto it = attachedIdentities_.find(slotId.toStdString());
    if (it == attachedIdentities_.end()) { return std::nullopt; }
    return it->second;
}

std::optional<source::usb::UsbDeviceInfo> AppModel::directDeviceFor(const QString& slotId) const {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return std::nullopt; }
    return usbManager_->claimedDevice(*pad);
}

bool AppModel::armDirectCapture(const QString& slotId) {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return false; }
    return usbManager_->armCapture(*pad);
}

std::vector<diagnostics::CapturedReport>
AppModel::directCapturedReports(const QString& slotId) const {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return {}; }
    return usbManager_->capturedReports(*pad);
}

std::optional<diagnostics::WriteVerdict> AppModel::lastDirectWrite(const QString& slotId) const {
    const std::optional<reducer::DirectPadKey> pad =
        reducer::parseDirectSlotId(slotId.toStdString());
    if (!pad.has_value() || usbManager_ == nullptr) { return std::nullopt; }
    return usbManager_->lastWrite(*pad);
}

} // namespace dish
