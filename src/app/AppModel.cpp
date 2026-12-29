// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"

#include "repository/AppSettings.h"
#include "core/Bits.h"
#include "Util/HostBattery.h"
#include "core/reducer/BatteryRouting.h"

#include "composer/StreamingSlotCount.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightTelemetry.h"
#include "core/moonlight/MoonlightTouchDiffer.h"
#include "Models/CatalogAdapters.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/CatalogPrewarm.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/HandheldEnvironment.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/PickerVisibility.h"
#include "core/reducer/RumbleRouting.h"
#include "core/reducer/SlotPathFields.h"
#include "core/reducer/TouchpadRouting.h"
#include "core/reducer/UsbTwinDedup.h"
#include "source/moonlight/MoonlightBindingReattach.h"
#include "source/screen/ScreenAudioOutput.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QDateTime>
#include <QLocale>
#include <QSet>
#include <QStringList>

namespace dish {

namespace {

// The activity window's basis. Monotonic, so a wall-clock step cannot expire it.
std::int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The flight recorder's stamps: wall clock, so a copied log reads in the
// user's own time.
std::int64_t wallClockMs() { return QDateTime::currentMSecsSinceEpoch(); }

// Shared so both the SDL-slot and synthetic-slot rebuild arms thread through
// the same cross-reference.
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

// A slot id is live only while its pad is still on the Direct slot list. Anything else is a
// departed pad whose entry must go, so a stale value cannot linger on a reused id. True when
// something was dropped.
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

// What the pad itself can deliver. The declared CONTROLLER_ARRIVAL bitfield is this intersected
// with the emulated type's ceiling, because declaring a capability the source cannot provide makes
// the host ask for reports that never arrive.
//
// A pad reporting any level at all has a battery to report. Left false before, which meant
// CAP_BATTERY was never declared and the host had no reason to read the level the pad was already
// publishing.
moonlight::SourceCapabilities sourceCapabilitiesOf(const AppModel::SlotHardware& hardware,
                                                   bool reportsBattery) {
    moonlight::SourceCapabilities source;
    source.rumble = hardware.hasRumble;
    source.motion = hardware.hasMotion;
    source.touchpad = hardware.hasTouchpad;
    source.lightbar = hardware.hasLightbar;
    source.battery = reportsBattery;
    return source;
}

// Gyro sample first, then accel; the host asks for whichever it wants via MOTION_EVENT, and
// sendMotion no-ops until then.
//
// The sources hand over the SATELLITE's fixed-point scaling and this wire wants physical units, so
// the conversion is not optional: forwarding the raw int16 as a float reports a pad at rest
// correctly and a moving one at tens of thousands of degrees per second.
void sendMoonlightMotion(source::moon::MoonlightSession& session, std::uint8_t pad, std::int16_t gx,
                         std::int16_t gy, std::int16_t gz, std::int16_t ax, std::int16_t ay,
                         std::int16_t az) {
    session.sendMotion(pad, moonproto::kMotionGyroscope, moonlight::gyroDegS(gx),
                       moonlight::gyroDegS(gy), moonlight::gyroDegS(gz));
    session.sendMotion(pad, moonproto::kMotionAcceleration, moonlight::accelMs2(ax),
                       moonlight::accelMs2(ay), moonlight::accelMs2(az));
}

moonlight::TouchFinger touchFinger(bool active, std::uint8_t id, std::int16_t x, std::int16_t y) {
    moonlight::TouchFinger f;
    f.active = active;
    f.id = id;
    f.x = moonlight::touchNorm(x);
    f.y = moonlight::touchNorm(y);
    return f;
}

} // namespace

AppModel::AppModel(QObject* parent, PlatformHooks hooks)
    : AppModel(std::make_unique<source::FreedesktopWakeInhibitor>(), parent, std::move(hooks)) {}

AppModel::AppModel(std::unique_ptr<source::WakeInhibitor> inhibitor, QObject* parent,
                   PlatformHooks hooks)
    : QObject(parent), store_(std::make_unique<net::ConnectionStore>()),
      featureSettings_(std::make_unique<FeatureSettings>(nullptr)),
      inhibitor_(std::move(inhibitor)),
      themeController_(themeStore_.state(), std::move(hooks.detectSystemAppearance),
                       std::move(hooks.applyAppearance)),
      crashController_(crashStore_.state(), &crashBackend_), tray_(source::makeSystemTrayIcon()),
      notifier_(std::make_unique<source::FreedesktopNotifier>()),
      backgroundPortal_(std::make_unique<source::BackgroundPortal>()),
      sleepMonitor_(std::make_unique<source::LogindSleepMonitor>()),
      updateChecker_(&updatePrefs_, nullptr),
      catalogHttp_(std::make_unique<net::HTTPClient>(nullptr)), catalogRepo_(catalogHttp_.get()),
      motionEnabledStore_(&motionPrefRepo_), joystickRemapStore_(&joystickRemapRepo_),
      catalogSnapshot_(composer::CatalogSnapshot{}), catalogComposer_(catalogSnapshot_),
      usbPathStore_(&usbPathRepo_),
      bluetoothRadio_(std::make_unique<source::system::BluezRadioSource>(nullptr)),
      diagnosticsHandoff_(std::make_unique<source::DiagnosticsHandoff>(nullptr)),
      controllerActivity_([this] { return processor_.actuationCount(); }),
      wakeComposer_(streamingSlotCount_, controllerActivity_.state(), keepAwakeStore_.state(),
                    screenPictureAwake_),
      wakeController_(wakeComposer_.state(), inhibitor_.get()),
      wifi_(std::make_unique<net::WifiConnectionManager>(store_.get(), &priority_, nullptr)),
      hub_(std::make_unique<net::ConnectionHub>(wifi_.get(), store_.get(), nullptr)),
      bridge_(
          std::make_unique<input::SDLGamepadBridge>(&processor_, &priority_, &padModels_, nullptr)),
      usbObserver_(this),
      moonlight_(std::make_unique<source::moon::MoonlightManager>(nullptr, nullptr, &priority_)),
      connections_(
          std::make_unique<composer::ConnectionCoordinator>(wifi_.get(), hub_.get(), nullptr)),
      diagnosticsRecorder_(connections_->connections(), &diagnosticsLog_, &wallClockMs),
      backgroundCoordinator_(std::make_unique<composer::BackgroundCoordinator>(
          &backgroundStore_, tray_.get(), notifier_.get(), nullptr, backgroundPortal_.get(),
          std::move(hooks.backgroundCopy))),
      sleepCoordinator_(std::make_unique<composer::SleepCoordinator>(
          sleepMonitor_.get(), connections_.get(), nullptr, nullptr)),
      trayComposer_(backgroundCoordinator_->windowVisible(), streamingSlotCount_, onlinePcsCount_,
                    troublePcsCount_, scanningActive_, micIndicatorObs_, soundAlonePcName_),
      trayController_(trayComposer_.state(), tray_.get()),
      autoReconnectTimer_(std::make_unique<QTimer>(nullptr)),
      usbScanTimer_(std::make_unique<QTimer>(nullptr)),
      usbEventsTimer_(std::make_unique<QTimer>(nullptr)),
      inputRateTimer_(std::make_unique<QTimer>(nullptr)),
      foregroundDiscoveryTimer_(std::make_unique<QTimer>(nullptr)) {
    QObject::connect(hub_.get(), &net::ConnectionHub::changed, this, &AppModel::onHubChanged);
    QObject::connect(bridge_.get(), &input::SDLGamepadBridge::devicesChanged, this,
                     &AppModel::onBridgeDevicesChanged);
    // An audio endpoint arriving or leaving re-runs the pad-to-endpoint
    // matcher: a composite pad's audio function enumerates a beat after its
    // HID interface, and an unplug must pull the caps back before the host
    // keeps streaming into nothing.
    QObject::connect(bridge_.get(), &input::SDLGamepadBridge::audioDevicesChanged, this,
                     &AppModel::onAudioDevicesChanged);
    // A direct relay: the bridge already QueuedConnection-hops to this thread.
    QObject::connect(bridge_.get(), &input::SDLGamepadBridge::rawJoystickInput, this,
                     &AppModel::rawJoystickInput);
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::connectionEvent, this,
                     &AppModel::onWifiEvent);
    // ConnectionHub rolls the binding back on a rejected descriptor, so without
    // this the user watches their bind undo itself with no reason given.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::slotRegistrationFailed, this,
                     [this](const QString&) {
                         emit errorMessage(
                             util::localizedCopy(util::CopyKey::SatelliteRejectedController));
                     });
    // The toast for this already fires from onWifiEvent; this is the typed edge
    // the pairing sheet needs to stay open and mark the field inline.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::pairingFailed, this,
                     &AppModel::pairingFailed);
    // poolChanged fires on every WifiConnection creation and state transition,
    // and installRumbleHandlers is idempotent over the already-wired ones.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::poolChanged, this,
                     &AppModel::installRumbleHandlers);
    // Queued, as scheduleMoonlightReattach is: the re-fold is a bind, a bind
    // rebuilds, and the grant's reset at teardown can land inside a rebuild.
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::hostControllerAudioChanged, this,
                     &AppModel::onHostControllerAudioChanged, Qt::QueuedConnection);
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::connectionIdMigrated, this,
                     &AppModel::onConnectionIdMigrated);

    autoReconnectTimer_->setInterval(15'000);
    QObject::connect(autoReconnectTimer_.get(), &QTimer::timeout, this,
                     [this] { wifi_->autoReconnectAll(); });

    // A rebuild whenever the Moonlight subsystem changes, so its rows and link
    // states reach the UI through the same stateChanged() the satellite pool
    // uses. The manager already coalesces on the Qt main thread.
    QObject::connect(moonlight_.get(), &source::moon::MoonlightManager::rowsChanged, this, [this] {
        republishTrayMetrics();
        evaluateDiscovery();
        updateInputRateTimer();
        emit stateChanged();
    });
    QObject::connect(wifi_.get(), &net::WifiConnectionManager::scanningChanged, this,
                     &AppModel::republishTrayMetrics);
    QObject::connect(moonlight_.get(), &source::moon::MoonlightManager::scanningChanged, this,
                     &AppModel::republishTrayMetrics);
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::toggleMicRequested, this,
                     &AppModel::toggleAllMics);
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::stopStreamingRequested, this,
                     &AppModel::stopAllStreaming);
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::stopScreenSoundRequested, this, [this] {
                         if (multiStream_ != nullptr) { multiStream_->stopSoundAlone(); }
                     });
    QObject::connect(backgroundCoordinator_.get(),
                     &composer::BackgroundCoordinator::scanAgainRequested, this,
                     &AppModel::rescanNow);
    backgroundStatusSub_ = trayComposer_.state().subscribe(
        [this](const reducer::TrayPresentation& presentation) {
            backgroundCoordinator_->updateBackgroundStatus(presentation);
        },
        /*emitCurrent=*/false);

    foregroundDiscoveryTimer_->setInterval(reducer::kForegroundDiscoveryIntervalMs);
    QObject::connect(foregroundDiscoveryTimer_.get(), &QTimer::timeout, this, [this] {
        if (!discoveryActive_) {
            foregroundDiscoveryTimer_->stop();
            return;
        }
        triggerDiscoverySweep(/*force=*/false);
    });
    QObject::connect(sleepCoordinator_.get(), &composer::SleepCoordinator::sleepStateChanged, this,
                     [this](bool sleeping) {
                         sleeping_ = sleeping;
                         evaluateDiscovery();
                     });
    windowVisibleSub_ = backgroundCoordinator_->windowVisible().subscribe(
        [this](bool visible) {
            if (multiStream_ != nullptr) { multiStream_->setMainWindowVisible(visible); }
            evaluateDiscovery();
            updateInputRateTimer();
        },
        /*emitCurrent=*/false);
    streamingDiscoverySub_ = streamingSlotCount_.subscribe(
        [this](int) {
            evaluateDiscovery();
            updateInputRateTimer();
        },
        /*emitCurrent=*/false);
    // A binding is durable intent: one made against a host that was not paired
    // yet is recorded and waits. This is what stops the wait. Re-binding the
    // slot is a restart, not a second pad, and it is the same call the binding
    // flow makes, so the hot-path tables are wired the way a fresh bind wires
    // them.
    QObject::connect(moonlight_.get(), &source::moon::MoonlightManager::pairingFinished, this,
                     [this](const QString& uuid, bool ok, const QString&) {
                         if (!ok) { return; }
                         for (const auto& slotId : moonlight_->boundSlots(uuid)) {
                             bindMoonlightSlot(slotId, uuid);
                         }
                     });
    QObject::connect(
        moonlight_.get(), &source::moon::MoonlightManager::sessionFailed, this,
        [this](const QString&, const QString& reasonToken) {
            if (reasonToken == QLatin1String("appAlreadyRunning")) {
                emit errorMessage(util::localizedCopy(util::CopyKey::MoonlightAppAlreadyRunning));
                return;
            }
            emit errorMessage(util::localizedCopy(util::CopyKey::MoonlightSessionEnded));
        });
    // Host->local actuation, on the session's control stream thread, through the router the
    // satellite feedback takes: it resolves the host's controller number to the pad bound to it.
    // The session has already mapped the wire's low/high onto the pad's motors and mixed the
    // host's trigger stream in, so the rumble is the final value for both.
    moonlight_->setRumbleSink(
        [this](const std::string& host, std::uint8_t number, std::uint16_t strong,
               std::uint16_t weak) { router_->moonlightRumble(host, number, strong, weak); });
    moonlight_->setLedSink(
        [this](const std::string& host, std::uint8_t number, std::uint8_t r, std::uint8_t g,
               std::uint8_t b) { router_->moonlightLightbar(host, number, r, g, b); });
    moonlight_->setTriggerEffectsSink(
        [this](const std::string& host, std::uint8_t number,
               const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
               const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right) {
            router_->moonlightTriggerEffects(host, number, left, right);
        });
    moonlight_->setPlayerLedsSink(
        [this](const std::string& host, std::uint8_t number, std::uint8_t ledMask) {
            router_->moonlightPlayerLeds(host, number, ledMask);
        });
    // A pad's Motion switch, for the slots bound to a Moonlight host: read when a slot binds and
    // again whenever the store moves, whoever moved it.
    moonlight_->setMotionSwitch([this](const QString& slotId) {
        return motionEnabledStore_.isEnabled(slotId.toStdString());
    });
    motionSwitchSub_ = motionEnabledStore_.state().subscribe(
        [this](const source::MotionEnabledMap&) {
            moonlight_->refreshMotionSwitches();
            // The satellite tables too: republishRouting installs a motion sender only while its
            // switch is on.
            republishRouting();
        },
        /*emitCurrent=*/false);
    // The host's touchpad pick, which Apply writes before it binds.
    moonlight_->setTouchpadPick([this](const QString& hostUuid) {
        return touchpadModeStore_.modeFor(hostUuid.toStdString());
    });

    // Every actuator cap goes through the one router, so the descriptor claims
    // exactly what actuate*() would land: the SDL probe for a framework slot,
    // the parser family plus a live claim for a synthetic one.
    hub_->setLightbarCapabilityFn([this](const QString& slotId) {
        return reducer::slotCarriesFeedback(feedbackInputs(slotId),
                                            reducer::FeedbackKind::Lightbar);
    });

    // Protocol 2. The router's answer: a live Direct claim, or a Standard slot
    // whose SDL driver takes the DualSense effect body. Any other Standard
    // slot never advertises them, so the satellite never sends 0x0010 /
    // 0x0011 into a path that would drop them.
    hub_->setTriggerEffectsCapabilityFn([this](const QString& slotId) {
        return reducer::slotCarriesFeedback(feedbackInputs(slotId),
                                            reducer::FeedbackKind::TriggerEffects);
    });
    hub_->setPlayerLedsCapabilityFn([this](const QString& slotId) {
        return reducer::slotCarriesFeedback(feedbackInputs(slotId),
                                            reducer::FeedbackKind::PlayerLeds);
    });

    // CAP_MOTION is sent iff the pad HAS a gyro and the user left motion
    // enabled, so an Xbox pad never advertises it. Same rule as
    // MotionCapability::toCapBits. A synthetic slot reads the parser family, so
    // a Direct-claimed DualSense/DS4/Switch Pro advertises the IMU its decoder
    // streams (a bridge-only scan used to miss it, and the satellite dropped
    // every MOTION packet a Direct pad sent).
    hub_->setMotionCapabilityFn([this](const QString& slotId) {
        return slotHardware(slotId).hasMotion &&
               motionEnabledStore_.isEnabled(slotId.toStdString());
    });

    // CAP_RUMBLE follows the active path's real actuator: the SDL probe for a
    // Standard slot, the claim's OUT report path for a Direct one, so the
    // satellite only offers rumble where it actually fires.
    hub_->setRumbleCapabilityFn([this](const QString& slotId) {
        return reducer::slotCarriesFeedback(feedbackInputs(slotId), reducer::FeedbackKind::Rumble);
    });

    // CAP_MIC / CAP_SPEAKER / CAP_HAPTIC_AUDIO are promises the host streams on,
    // or lights the mute lamp on, with no check of its own, so each is the
    // engines' own rule (audio::audioCapAdvertised): the audio route (the
    // matcher's answer for the slot's USB pad, on either HID path), the
    // per-binding toggle, the host's grant on the bound connection, and no
    // endpoint the audio stack refused. The haptic lanes ride the speaker
    // toggle: one endpoint, one switch, and a user who switched the pad's
    // audio off wants the host to fall back to rumble, not to keep streaming
    // a waveform nobody plays.
    hub_->setMicCapabilityFn([this](const QString& slotId) { return micCapAdvertised(slotId); });
    hub_->setSpeakerCapabilityFn(
        [this](const QString& slotId) { return speakerCapAdvertised(slotId); });
    hub_->setHapticAudioCapabilityFn(
        [this](const QString& slotId) { return hapticAudioCapAdvertised(slotId); });
    // CAP_EXTENDED_BUTTONS (protocol 4) is the pad's own: the model table for a
    // Direct pad, SDL's mapping for a Standard one. No user switch, like the
    // other hardware facts.
    hub_->setExtendedButtonsCapabilityFn(
        [this](const QString& slotId) { return slotHardware(slotId).hasExtendedButtons; });

    // The user's Emulate override wins over the SDL hardware classification;
    // resolveControllerType applies that ladder.
    hub_->setControllerTypeFn(
        [this](const QString& slotId) { return resolveControllerType(slotId); });

    hub_->setTouchpadModeFn([this](const QString& slotId) { return declaredTouchpadMode(slotId); });

    // Dormant until start() arms the scan timer. reconcile() then auto-claims
    // the verified fast-lane models; every other or failed pad stays on SDL via
    // the FSM's Routed phase.
    usbGateway_ = std::make_unique<source::usb::HidrawGateway>(&priority_, &padModels_);
    usbManager_ = std::make_unique<source::usb::UsbGamepadManager>(usbGateway_.get(), &processor_,
                                                                   &usbPathStore_, &usbObserver_);
    router_ = std::make_unique<SlotRouter>(SlotRouter::Dependencies{
        hub_.get(), wifi_.get(), &processor_, bridge_.get(), usbManager_.get(),
        &motionEnabledStore_, &rumbleEnabledStore_, featureSettings_.get(), &speakerEngine_});
    router_->attach();
    benchClock_ = std::make_unique<composer::QtBenchClock>();
    bench_ = std::make_unique<composer::FeedbackBenchCoordinator>(router_.get(), &audioGateway_,
                                                                  &padOutcomes_, benchClock_.get());
    // The rumble switch rides the published routes, so a flip republishes them.
    rumbleSwitchSub_ = rumbleEnabledStore_.state().subscribe(
        [this](const source::RumbleEnabledMap&) { republishRouting(); }, /*emitCurrent=*/false);
    // Global forwarded-feature switches (D-4): republish lock-free routes, halt active motors
    // immediately if global rumble goes off, and re-fold touchpad descriptors on bound slots.
    QObject::connect(featureSettings_.get(), &FeatureSettings::changed, this, [this] {
        republishRouting();
        const auto bindings = hub_->bindings();
        for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
            if (!featureSettings_->rumbleEnabled()) { stopMotors(it.key()); }
            republishSlotCaps(it.key());
        }
    });
    // Hydrate persisted per-PC Emulate-as memory (D-5).
    {
        auto s = repository::makeSettings();
        s->beginGroup(QStringLiteral("controller_type_memory"));
        for (const QString& connKey : s->childGroups()) {
            s->beginGroup(connKey);
            for (const QString& slotKey : s->childKeys()) {
                bool ok = false;
                const int val = s->value(slotKey).toInt(&ok);
                if (ok) {
                    typeStore_.setTypeIfAbsent(connKey.toStdString(), slotKey.toStdString(), val);
                }
            }
            s->endGroup();
        }
        s->endGroup();
    }
    // A trackpad pick moves the pad's decoder and the slot's declared touchpadMode.
    trackpadPickSub_ = trackpadPickStore_.state().subscribe(
        [this](const source::TrackpadPickMap&) { syncTrackpadPicks(); }, /*emitCurrent=*/false);
    // Enumeration only, never per-report, and on the main thread because that is
    // the only thread that may mutate the FSM.
    usbScanTimer_->setInterval(1000);
    QObject::connect(usbScanTimer_.get(), &QTimer::timeout, this, &AppModel::pollUsbDirect);
    // Drains lock-free mic-mute and battery edge events published by nice -10
    // UsbReader threads without QMetaObject::invokeMethod on the hot path.
    usbEventsTimer_->setInterval(50);
    QObject::connect(usbEventsTimer_.get(), &QTimer::timeout, this,
                     &AppModel::drainUsbReaderEvents);

    // emitCurrent=false because the explicit push below covers the initial
    // state; the subscription handles only subsequent republishes.
    joystickRemapSub_ = joystickRemapStore_.state().subscribe(
        [this](const source::JoystickRemapMap&) { pushJoystickRemapsToBridge(); },
        /*emitCurrent=*/false);
    pushJoystickRemapsToBridge();

    controllerActivity_.setIdleTimeoutMinutes(keepAwakeStore_.idleTimeoutMinutes());
    keepAwakePrefsSub_ = keepAwakeStore_.state().subscribe(
        [this](const reducer::KeepAwakePreferences& prefs) {
            controllerActivity_.setIdleTimeoutMinutes(prefs.idleTimeoutMinutes);
        },
        /*emitCurrent=*/false);

    // Each start() applies its current value immediately, so the persisted wake
    // intent, palette and crash opt-in all take effect without waiting for a
    // first change.
    wakeController_.start();
    themeController_.start();
    crashController_.start();
    rumbleSwitchController_.start();

    // The CounterSource borrows processor_, which outlives it. slotId is the
    // SDL device id or USB-direct synthetic key — exactly the key
    // processor_.publish() counts under, so no translation is needed.
    inputRateStore_ = std::make_unique<source::InputRateStore>(
        [this](const std::string& slotId) -> source::SlotInputCounters {
            const auto c = processor_.inputCounters(slotId);
            return source::SlotInputCounters{c.gamepadEvents, c.motionEvents};
        });
    inputRatesSub_ = inputRateStore_->state().subscribe(
        [this](const source::SlotInputRatesMap& rates) { onInputRatesChanged(rates); },
        /*emitCurrent=*/false);
    // sampleAt() is pumped with the steady clock rather than the store's own
    // QTimer, so sampling stays on the AppModel's thread alongside the slot-list
    // state it patches.
    inputRateTimer_->setInterval(1000);
    QObject::connect(inputRateTimer_.get(), &QTimer::timeout, this, [this] {
        const auto nowUs =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
        inputRateStore_->sampleAt(nowUs);
        controllerActivity_.sampleAt(steadyNowMs());
    });

    // The database in force before the first rebuild matches a pad to it. Loading reads the
    // bundled resource and the cache, about half a megabyte; the first network check is ten
    // seconds after start().
    controllerDbStore_ = std::make_unique<source::controllerdb::ControllerDbStore>(
        &controllerDbPrefs_, QString::fromLatin1(source::controllerdb::kBundledDbDir),
        source::controllerdb::controllerDbCacheRoot());
    controllerDbStore_->load();
    // Before the first scan and before the SDL thread starts: a pad that attaches reads the
    // database in force then, and keeps that model while it stays.
    refreshPadModels();
    controllerDbSub_ = controllerDbStore_->state().subscribe(
        [this](const source::controllerdb::ControllerDbStatus&) { refreshPadModels(); },
        /*emitCurrent=*/false);
    controllerDbGateway_ = std::make_unique<source::controllerdb::HttpControllerDbGateway>();
    controllerDbCoordinator_ = std::make_unique<composer::ControllerDbCoordinator>(
        controllerDbStore_.get(), &controllerDbPrefs_, controllerDbGateway_.get(), &wallClockMs,
        nullptr);
    machine_ = source::readMachineIdentity();

    composer::MultiStreamController::HostHooks screenHooks;
    screenHooks.bindUnboundPads =
        [this](const QString& connectionId) -> std::vector<composer::BoundPadRecord> {
        std::vector<composer::BoundPadRecord> bound;
        int remainingCapacity = 16;
        if (const auto* conn = wifi_->get(connectionId); conn != nullptr) {
            const int cap = std::clamp(conn->maxControllers(), 1, 16);
            remainingCapacity = std::max(0, cap - conn->yourSlots() - conn->otherSlots());
        }
        if (remainingCapacity <= 0) { return bound; }
        QStringList slotIds;
        for (const auto& slot : state_.slotList) {
            if (static_cast<int>(slotIds.size()) >= remainingCapacity) { break; }
            if (slot.boundConnectionId.has_value() || slot.waitingForController || !slot.bindable ||
                slot.registering() || slot.isMoonlightBinding ||
                !moonlight_->boundHostFor(slot.id).isEmpty()) {
                continue;
            }
            const int chosenType = currentTypeForConnection(connectionId, slot.id);
            setSlotControllerType(slot.id, chosenType);
            slotIds.append(slot.id);
            bound.push_back({slot.id, slot.name});
        }
        if (!slotIds.isEmpty()) { hub_->bindBatch(slotIds, connectionId); }
        return bound;
    };
    screenHooks.unbindPads = [this](const std::vector<QString>& slotIds) {
        for (const QString& slotId : slotIds) { hub_->unbind(slotId); }
    };
    screenHooks.raiseWindow = [this] { emit raiseWindowRequested(); };
    parallelProbe_ = std::make_unique<source::connection::ParallelHostProbe>(
        wifi_->httpClient(), moonlight_->httpClient(), nullptr);
    const auto startupEnv = reducer::evaluateHandheldMode(
        reducer::UiLayoutPreference::Auto, reducer::probeProcessHandheldSignals(false, false, 0));
    bridge_->setInsideGamescope(startupEnv.insideGamescope);
    // Install GamepadNavBridge on GamepadInputProcessor (single observer covering SDL,
    // USB-Direct HidrawGateway, and raw joysticks with per-DeviceIndex TSan isolation).
    processor_.setNavObserver(
        [](void* ctx, input::GamepadInputProcessor::DeviceIndex index,
           const input::GamepadInputProcessor::DeviceState& state) noexcept {
            return source::nav::GamepadNavBridge::sdlInterceptThunk(
                ctx, index, state.wButtons, state.lx, state.ly, state.rx, state.ry, state.lt,
                state.rt, state.extButtons);
        },
        &gamepadNav_);

    // Flat streaming graph owned in strict acyclic order (H8).
    screenTransport_ = std::make_unique<source::screen::ScreenControlGateway>(wifi_.get(), nullptr);
    displayTopology_ = std::make_unique<source::system::DisplayTopologySource>(nullptr);
    offlineAppLibraryRepo_ = std::make_unique<repository::OfflineAppLibraryRepository>();
    screenRegistry_ = std::make_unique<composer::ScreenSessionRegistry>(
        screenTransport_.get(), nullptr, nullptr, &activePlayTarget_);
    castCoordinator_ = std::make_unique<composer::CastSessionCoordinator>(
        screenTransport_.get(), screenRegistry_.get(), nullptr);
    powerBridge_ = std::make_unique<composer::PowerLifecycleBridge>(
        screenTransport_.get(), moonlight_.get(), composer::PowerLifecycleBridge::Callbacks{},
        nullptr, nullptr);
    mediaSupervisor_ = std::make_unique<composer::MediaPipelineSupervisor>(
        wifi_.get(), &priority_, composer::MediaPipelineSupervisor::Callbacks{}, nullptr);
    moonlightPlay_ = std::make_unique<composer::MoonlightPlayCoordinator>(
        moonlight_.get(), &priority_, mediaSupervisor_->frameExchange(),
        &mediaSupervisor_->videoCapabilities(), nullptr);
    audioVideoSettings_ = std::make_unique<composer::AudioVideoSettingsController>(
        wifi_.get(), &quickSettingsStore_, &mediaSupervisor_->videoCapabilities(), nullptr,
        displayTopology_.get());
    appLibrary_ = std::make_unique<composer::AppLibraryCoordinator>(
        screenTransport_.get(), moonlight_.get(), offlineAppLibraryRepo_.get(), nullptr, nullptr);
    inputOwnership_ = std::make_unique<composer::InputOwnershipCoordinator>(
        wifi_.get(), moonlight_.get(), mediaSupervisor_->frameExchange(), &processor_, &gamepadNav_,
        nullptr, &activePlayTarget_);
    streamReconciler_ = std::make_unique<composer::StreamLifecycleReconciler>(
        wifi_.get(), screenTransport_.get(), screenRegistry_.get(), mediaSupervisor_.get(),
        audioVideoSettings_.get(), moonlightPlay_.get(), inputOwnership_.get(), nullptr);
    streamCommandExecutor_ = std::make_unique<composer::ScreenSessionCommandExecutor>(
        wifi_.get(), screenTransport_.get(), screenRegistry_.get(), castCoordinator_.get(),
        moonlightPlay_.get(), mediaSupervisor_.get(), audioVideoSettings_.get(),
        inputOwnership_.get(), powerBridge_.get(), streamReconciler_.get(), nullptr);

    composer::MultiStreamController::Dependencies msDeps;
    msDeps.wifi = wifi_.get();
    msDeps.transport = screenTransport_.get();
    msDeps.moonlight = moonlight_.get();
    msDeps.registry = screenRegistry_.get();
    msDeps.cast = castCoordinator_.get();
    msDeps.moonlightPlay = moonlightPlay_.get();
    msDeps.media = mediaSupervisor_.get();
    msDeps.settings = audioVideoSettings_.get();
    msDeps.library = appLibrary_.get();
    msDeps.input = inputOwnership_.get();
    msDeps.power = powerBridge_.get();
    msDeps.reconciler = streamReconciler_.get();
    msDeps.executor = streamCommandExecutor_.get();
    msDeps.activePlayTarget = &activePlayTarget_;
    msDeps.hooks = std::move(screenHooks);
    multiStream_ = std::make_unique<composer::MultiStreamController>(std::move(msDeps), nullptr);
    QObject::connect(&gamepadNav_, &source::nav::GamepadNavBridge::virtualMouseMoved, this,
                     [this](int dx, int dy, std::uint8_t buttons, int wheelV, int wheelH) {
                         if (multiStream_ != nullptr) {
                             multiStream_->input().sendPlayPointerRel(dx, dy, buttons, wheelV,
                                                                      wheelH);
                         }
                     });
    sleepCoordinator_->setPowerBridge(&multiStream_->power());
    multiStream_->setMainWindowVisible(backgroundCoordinator_->windowVisible().value());
    screenPictureAwakeSub_ = multiStream_->screenPictureAwake().subscribe(
        [this](bool awake) { screenPictureAwake_.set(awake); }, true);
    soundAlonePcNameSub_ = multiStream_->soundAlonePcName().subscribe(
        [this](const std::string& pc) { soundAlonePcName_.set(pc); }, true);

    rebuild();
}

AppModel::~AppModel() {
    // 1. Disconnect all Observable subscriptions and stop every QTimer first.
    streamingDiscoverySub_ = arch::Observable<int>::Subscription{};
    windowVisibleSub_ = arch::Observable<bool>::Subscription{};
    controllerDbSub_ = arch::Observable<source::controllerdb::ControllerDbStatus>::Subscription{};
    soundAlonePcNameSub_ = arch::Observable<std::string>::Subscription{};
    screenPictureAwakeSub_ = arch::Observable<bool>::Subscription{};
    inputRatesSub_ = arch::Observable<source::SlotInputRatesMap>::Subscription{};
    trackpadPickSub_ = arch::Observable<source::TrackpadPickMap>::Subscription{};
    rumbleSwitchSub_ = arch::Observable<source::RumbleEnabledMap>::Subscription{};
    motionSwitchSub_ = arch::Observable<source::MotionEnabledMap>::Subscription{};
    joystickRemapSub_ = arch::Observable<source::JoystickRemapMap>::Subscription{};
    backgroundStatusSub_ = arch::Observable<reducer::TrayPresentation>::Subscription{};
    keepAwakePrefsSub_ = arch::Observable<reducer::KeepAwakePreferences>::Subscription{};

    if (foregroundDiscoveryTimer_ != nullptr) { foregroundDiscoveryTimer_->stop(); }
    if (autoReconnectTimer_ != nullptr) { autoReconnectTimer_->stop(); }
    if (usbScanTimer_ != nullptr) { usbScanTimer_->stop(); }
    if (usbEventsTimer_ != nullptr) { usbEventsTimer_->stop(); }
    if (inputRateTimer_ != nullptr) { inputRateTimer_->stop(); }

    // 2. Detach input nav observers and run idempotent quit flush (H6).
    processor_.setNavObserver(nullptr, nullptr);
    bridge_->setNavIntercept(nullptr, nullptr);
    if (sleepCoordinator_ != nullptr) { sleepCoordinator_->setPowerBridge(nullptr); }
    if (multiStream_ != nullptr) { multiStream_->shutdown(); }

    // 3. Stop all producer, receive, capture, and playout threads BEFORE
    //    destroying coordinators, router_, usbManager_, or stores (H2, H5).
    benchClock_.reset();
    bench_.reset();
    bridge_->stop();
    if (usbGateway_ != nullptr) { usbGateway_->stopHotplugMonitor(); }
    if (usbManager_ != nullptr) { usbManager_->stopAllClaims(); }
    QObject::disconnect(moonlight_.get(), nullptr, this, nullptr);
    wifi_->stopDiscovery();
    moonlight_->stopDiscovery();
    if (parallelProbe_ != nullptr) { parallelProbe_->cancel(); }
    wifi_->cancelCustomAddress();
    wifi_->cancelUpdateConnectionAddress();
    moonlight_->cancelCustomProbe();
    moonlight_->stopSessions();
    wifi_->closeSessions();
    micEngine_.reconcile({});
    speakerEngine_.reconcile({});

    // 4. Destroy streaming coordinator, flat streaming collaborators (H8), and
    //    SlotRouter strictly BEFORE usbManager_, usbGateway_, and processor_ (H5).
    multiStream_.reset();
    streamCommandExecutor_.reset();
    streamReconciler_.reset();
    inputOwnership_.reset();
    appLibrary_.reset();
    audioVideoSettings_.reset();
    moonlightPlay_.reset();
    mediaSupervisor_.reset();
    powerBridge_.reset();
    castCoordinator_.reset();
    screenRegistry_.reset();
    offlineAppLibraryRepo_.reset();
    displayTopology_.reset();
    screenTransport_.reset();
    router_.reset();

    // 5. Stop platform edges and tear down USB & controller-DB layers cleanly.
    trayController_.stop();
    if (sleepMonitor_ != nullptr) { sleepMonitor_->stop(); }
    inputRateStore_.reset();
    usbManager_.reset();
    usbGateway_.reset();
    controllerDbCoordinator_.reset();
}

void AppModel::installRumbleHandlers() {
    for (auto* conn : wifi_->connections()) {
        const QString id = conn->id();
        if (rumbleWiredConnections_.contains(id)) { continue; }
        rumbleWiredConnections_.insert(id);
        router_->installFeedbackHandlers(*conn, id);
    }
}

// The four hot-path senders for one bound pad, each a one-expression forward so the work it does
// has a name. Raw pointers: the session is parented to the manager, which outlives the SDL thread
// (stopped in ~AppModel before these tables clear). The controller number is resolved once here so
// the hot path carries it.
AppModel::MoonlightRoutes AppModel::moonlightRoutesFor(source::moon::MoonlightSession* session,
                                                       const QString& hostUuid, std::uint8_t pad) {
    MoonlightRoutes routes;
    // No session to send through is no routes, never a sender holding a null pointer.
    if (session == nullptr) { return routes; }
    routes.hostUuid = hostUuid.toStdString();
    routes.controllerNumber = pad;
    routes.report = [session, pad](const input::GamepadInputProcessor::DeviceState& s) {
        session->sendControllerState(pad, s.wButtons, s.lt, s.rt, s.lx, s.ly, s.rx, s.ry);
    };
    routes.motion = [session, pad](const input::GamepadInputProcessor::MotionSample& m) {
        sendMoonlightMotion(*session, pad, m.gyroX, m.gyroY, m.gyroZ, m.accelX, m.accelY, m.accelZ);
    };
    routes.battery = [session, pad](const input::GamepadInputProcessor::BatterySample& b) {
        session->sendBattery(pad, moonlight::batteryStateFromSatelliteStatus(b.status),
                             moonlight::batteryPercentage(b.level));
    };
    // The pad click has no packet of its own here: it rides the pad frame as BTN_TOUCHPAD, so the
    // session replays the frame on a click edge and keeps the bit on while the click is held. The
    // session diffs the fingers, because the host wants transitions and the pad reports full state.
    routes.touch = [session, pad](const input::GamepadInputProcessor::TouchpadSample& s) {
        session->sendTouchFrame(
            pad, touchFinger(s.finger0Active, s.finger0Id, s.finger0X, s.finger0Y),
            touchFinger(s.finger1Active, s.finger1Id, s.finger1X, s.finger1Y), s.buttonPressed);
    };
    return routes;
}

// A slot routes to exactly one transport: the router sends a slot with a session route there and
// reaches these only for a slot without one. Empty routes take the slot's away.
void AppModel::installMoonlightRoutes(const QString& slotId, MoonlightRoutes routes) {
    router_->setMoonlightRoutes(slotId, std::move(routes));
}

void AppModel::bindMoonlightSlot(const QString& slotId, const QString& hostUuid) {
    if (hostUuid.isEmpty()) {
        unbindMoonlightSlot(slotId);
        return;
    }
    const auto source = moonlightSourceOf(slotId);
    // The type is a property of the BINDING, so it comes from the per-slot override the binding
    // flow writes; Auto resolves against the pad above.
    const int storedType = moonlightBindingType(hostUuid, slotId);

    const auto number = moonlight_->bindController(slotId, hostUuid, storedType, source);
    installMoonlightRoutes(
        slotId, number ? moonlightRoutesFor(moonlight_->session(hostUuid), hostUuid, *number)
                       : MoonlightRoutes{});
    // rebuild() re-derives the slot list against the new binding and emits.
    rebuild();
}

int AppModel::moonlightBindingType(const QString& hostUuid, const QString& slotId) const {
    return source::moonlightBindingTypeOf(typeStore_, hostUuid.toStdString(), slotId.toStdString());
}

void AppModel::unbindMoonlightSlot(const QString& slotId) {
    installMoonlightRoutes(slotId, MoonlightRoutes{});
    // Drops this pad from the host's shared session, and tears the session down
    // behind the last one so the app is not stranded.
    moonlight_->unbindController(slotId);
    rebuild();
}

QString AppModel::moonlightBoundHostFor(const QString& slotId) const {
    return moonlight_->boundHostFor(slotId);
}

moonlight::SourceCapabilities AppModel::moonlightSourceOf(const QString& slotId) const {
    const bool reportsBattery =
        slotBatteryLevel(slotId) != net::SatelliteClient::kBatteryLevelUnknown;
    return sourceCapabilitiesOf(slotHardware(slotId), reportsBattery);
}

std::optional<bool> AppModel::moonlightTouchReachesHost(const QString& slotId) const {
    const bool boundToSatellite = hub_->bindings().contains(slotId);
    const QString hostUuid = boundToSatellite ? QString() : moonlight_->boundHostFor(slotId);
    if (hostUuid.isEmpty()) { return std::nullopt; }
    const auto source = moonlightSourceOf(slotId);
    const auto arrival =
        moonlight::arrivalForBinding(moonlightBindingType(hostUuid, slotId), source);
    return moonlight::touchReachesHost(touchpadModeStore_.modeFor(hostUuid.toStdString()),
                                       source.touchpad, arrival.type);
}

void AppModel::forgetMoonlightHost(const QString& hostUuid) {
    if (hostUuid.isEmpty()) { return; }
    // UNBIND BEFORE FORGETTING, the order ConnectionCoordinator uses for a
    // satellite. The router's Moonlight routes hold lambdas that captured the
    // session by raw pointer and are read on the SDL gamepad thread, so a route
    // still there when forget() deletes that session is a use after free.
    // unbindMoonlightSlot also sends each pad its farewell CONTROLLER_MULTI and
    // hands the app back behind the last one, instead of dropping the session.
    for (const auto& slotId : moonlight_->boundSlots(hostUuid)) { unbindMoonlightSlot(slotId); }
    // The Emulate overrides are keyed (connection, slot), and the connection
    // here IS the host. Left behind, they would seed a later re-pairing of the
    // same box with picks made for a trust relationship that no longer exists.
    typeStore_.clearConnection(hostUuid.toStdString());
    forgetRememberedTypesForConnection(hostUuid);
    moonlight_->forget(hostUuid);
    rebuild();
}

QString AppModel::updateMoonlightHostAddress(const QString& hostUuid, const QString& address,
                                             int httpPort, const QString& name) {
    if (hostUuid.isEmpty()) { return util::localizedCopy(util::CopyKey::ConnectionNoLongerSaved); }
    if (const QString err = moonlight_->validateHostAddressUpdate(hostUuid, address, httpPort);
        !err.isEmpty()) {
        return err;
    }
    // UNBIND BEFORE UPDATING, for the same reason forgetMoonlightHost does:
    // SlotRouter::moonlightRoutes_ holds lambdas that captured the live session
    // by raw pointer and are read on the input threads. Clearing routes before
    // updateHostAddress stops/deletes the session prevents a use-after-free,
    // and re-binding afterward preserves every active controller binding.
    const QStringList activeSlots = moonlight_->boundSlots(hostUuid);
    for (const auto& slotId : activeSlots) { unbindMoonlightSlot(slotId); }

    const QString err = moonlight_->updateHostAddress(hostUuid, address, httpPort, name);
    for (const auto& slotId : activeSlots) { bindMoonlightSlot(slotId, hostUuid); }
    rebuild();
    return err;
}

std::optional<models::ConnectionSummary> AppModel::moonlightSummary(const QString& uuid) const {
    const auto row = moonlight_->row(uuid);
    if (!row) { return std::nullopt; }
    models::ConnectionSummary summary;
    summary.id = row->uuid;
    summary.label = row->name;
    summary.detail = row->address;
    // Saved, not Disconnected, for a host that is merely not streaming: there
    // is no link to have lost. Only a live control stream reads Connected.
    switch (row->link) {
    case source::moon::MoonlightLinkState::Live:
        summary.live = models::LinkState::Connected;
        break;
    case source::moon::MoonlightLinkState::Linking:
        summary.live = models::LinkState::Connecting;
        break;
    case source::moon::MoonlightLinkState::Failed:
    case source::moon::MoonlightLinkState::Idle:
    default:
        summary.live = models::LinkState::Saved;
        break;
    }
    return summary;
}

void AppModel::start() {
    // DESK-EDGE-12: initialize SDL_INIT_AUDIO once on the GUI thread before
    // SdlInput or dish-sound-dec start so background threads never call
    // SDL_InitSubSystem/SDL_QuitSubSystem concurrently.
    static_cast<void>(source::screen::ScreenAudioOutput::ensureSdlAudioInitializedOnGuiThread());
    bridge_->start(featureSettings_->pumpPolicy());
    wifi_->autoReconnectAll();
    autoReconnectTimer_->start();
    // Start the off-main-thread NETLINK_KOBJECT_UEVENT hotplug monitor. It performs
    // an immediate initial scan off the GUI thread and rescans on USB/hidraw uevents,
    // keeping /sys/class/hidraw IO completely off the GUI main thread.
    if (usbGateway_ != nullptr) {
        usbGateway_->startHotplugMonitor([this](std::vector<source::usb::UsbDeviceInfo> scan) {
            {
                std::lock_guard<std::mutex> lock(pendingUsbScanMutex_);
                pendingUsbScan_ = std::move(scan);
            }
            QMetaObject::invokeMethod(this, "drainPendingUsbScan", Qt::QueuedConnection);
        });
    }
    appStarted_ = true;
    updateUsbClaimsTimer();
    // The first tick only baselines each tracker, so numbers appear from the
    // second tick on. Paused automatically when hidden and idle.
    updateInputRateTimer();
    // Both touch D-Bus, so they belong here and not in the constructor: a test
    // that builds an AppModel must not register a tray item on the panel.
    sleepMonitor_->start();
    trayController_.start();
    // Last: the janitor pass and the staged-update scan are disk IO, and the
    // first check is 15 s out, so nothing here delays the first frame.
    updateChecker_.start();
    // Ten seconds out, then every six hours; nothing at all while its switch is off.
    controllerDbCoordinator_->start();
    // Continuous foreground LAN discovery for both Satellite and Moonlight starts
    // immediately on cold launch when the window is visible (D-83.1).
    evaluateDiscovery();
}

void AppModel::clearPairingTarget() {
    if (!state_.pairingTarget.has_value()) { return; }
    state_.pairingTarget.reset();
    emit stateChanged();
}

void AppModel::onHubChanged() {
    state_.connections = hub_->connections();
    // Zero-config Wake-on-LAN MAC learning: whenever a live Satellite reports its
    // LAN MAC address in /api/capabilities, persist it alongside the PC record.
    for (const auto* conn : wifi_->connections()) {
        if (conn == nullptr) { continue; }
        const auto caps = conn->lastCapabilities();
        if (caps.has_value() && !caps->macAddress.trimmed().isEmpty()) {
            wifi_->rememberMacAddress(conn->id(), caps->macAddress.trimmed());
        }
    }
    rebuild();
}

void AppModel::onConnectionIdMigrated(const QString& oldId, const QString& newId) {
    if (oldId.isEmpty() || newId.isEmpty() || oldId == newId) { return; }
    if (const auto pick = touchpadModeStore_.modeFor(oldId.toStdString())) {
        touchpadModeStore_.setMode(newId.toStdString(), *pick);
    }
    const auto currentBindings = hub_->bindings();
    for (auto it = currentBindings.cbegin(); it != currentBindings.cend(); ++it) {
        if (it.value() != oldId) { continue; }
        const QString& slotId = it.key();
        if (const auto savedType = rememberedTypeForConnection(oldId, slotId)) {
            rememberControllerType(newId, slotId, *savedType);
        }
        hub_->unbind(slotId);
        hub_->bind(slotId, newId);
    }
    forgetRememberedTypesForConnection(oldId);
}

void AppModel::onHostControllerAudioChanged(const QString& connId) {
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        if (it.value() == connId) { republishSlotCaps(it.key()); }
    }
}

// Queued rather than run inside rebuild: the bind rebuilds the list, and a rebuild inside a
// rebuild would publish a half-made state. Dropped with the model if it goes first.
void AppModel::scheduleMoonlightReattach() {
    QMetaObject::invokeMethod(this, [this] { reattachMoonlightBindings(); }, Qt::QueuedConnection);
}

// setTypeIfAbsent: a pick made in this run outranks the one the last run saved.
void AppModel::reattachMoonlightBindings() {
    std::vector<source::moon::PresentPad> present;
    QSet<QString> presentIds;
    QSet<QString> driving;
    for (const auto& slot : state_.slotList) {
        present.push_back({slot.id, slot.padIdentity, slot.bindable});
        presentIds.insert(slot.id);
        if (!moonlight_->boundHostFor(slot.id).isEmpty()) { driving.insert(slot.id); }
    }
    for (auto it = moonlightReattachTried_.begin(); it != moonlightReattachTried_.end();) {
        it = presentIds.contains(*it) ? std::next(it) : moonlightReattachTried_.erase(it);
    }
    const auto satellite = hub_->bindings();
    const QSet<QString> onSatellites(satellite.keyBegin(), satellite.keyEnd());
    const auto plan = source::moon::bindingsToReattach(
        moonlight_->standingBindings(), present, driving, onSatellites, moonlightReattachTried_);
    for (const auto& item : plan) {
        moonlightReattachTried_.insert(item.slotId);
        repository::MoonlightBinding binding = item.binding;
        if (binding.slotId != item.slotId || binding.padIdentity != item.identity) {
            moonlight_->forgetBinding(binding.slotId);
            binding.slotId = item.slotId;
            binding.padIdentity = item.identity;
            moonlight_->rememberBinding(binding);
        }
        typeStore_.setTypeIfAbsent(binding.hostUuid.toStdString(), binding.slotId.toStdString(),
                                   binding.controllerType);
        bindMoonlightSlot(binding.slotId, binding.hostUuid);
    }
}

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

void AppModel::onWifiEvent(const net::ConnectionEvent& evt) {
    switch (evt.kind) {
    case net::ConnectionEventKind::PairingRequired:
        state_.pairingTarget = evt.server;
        emit stateChanged();
        break;
    case net::ConnectionEventKind::Error:
        emit errorMessage(evt.message);
        break;
    }
}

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
    source::usb::HidrawGateway* gw = usbGateway_.get();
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

// One table for every hot thread, rebuilt from the slots on screen.
void AppModel::republishRouting() {
    QStringList slotIds;
    slotIds.reserve(state_.slotList.size());
    for (const auto& slot : state_.slotList) { slotIds.append(slot.id); }
    router_->republish(slotIds);
}

void AppModel::republishStreamingCount() {
    // The composer's distinct-until-changed plus the inhibitor's idempotent
    // acquire/release keep a noisy hub feed that doesn't move the count from
    // ever touching the OS power portal.
    const int nextStreaming = composer::streamingSlotCount(state_.slotList);
    // A session opening is activity: the pad the user is about to pick up has
    // not reported yet, so the idle window must not already be running down.
    if (nextStreaming > streamingSlotCount_.value()) {
        controllerActivity_.noteActivityAt(steadyNowMs());
    }
    streamingSlotCount_.set(nextStreaming);
}

// Topology rides REST with no per-add UDP ACK poll, so "busy" is a session in its Linking
// handshake.
bool AppModel::anySessionLinking() const {
    for (const auto* conn : wifi_->connections()) {
        if (conn->state() == net::SessionState::Linking) { return true; }
    }
    return false;
}

// Mute is a live control over a present pad: a departed slot's entry is dropped so a replugged
// pad (which reuses its model-keyed id) comes back live, the way the hardware itself does.
void AppModel::dropMuteForDepartedSlots() {
    std::set<std::string> presentIds;
    for (const auto& s : state_.slotList) { presentIds.insert(s.id.toStdString()); }
    micMuteStore_.retainOnly(presentIds);
}

// Long because it is the order: every pass below is named, and the sequence (slots, then the
// binding cross-reference, publish, converge, notify, presence) is the contract the comments pin.
void AppModel::rebuild() {
    QList<models::ControllerSlot> next;
    // Every slot this pass SHOWS, with the USB identity of the pad behind it. Published before the
    // binding cross-reference, because both the emulation-type seed and the binding-presence gate
    // ask it which pad is actually behind a slot id. The desktop clients seed no virtual slot.
    std::vector<reducer::PresentSlot> presentPads;

    std::map<int, reducer::UsbController> controllers;
    DirectPads pads;
    if (usbManager_ != nullptr) {
        controllers = usbManager_->controllers();
        pads = usbManager_->directPads();
    }
    const auto sdlDevices = bridge_->devices();
    const std::set<std::string> hidden = hideSdlTwinsOfClaimedPads(pads, sdlDevices);

    appendSdlSlots(sdlDevices, hidden, controllers, next, presentPads);
    appendDirectSlots(controllers, pads, next, presentPads);
    appendAwaitingClaimSlots(controllers, pads, next, presentPads);

    // BEFORE the cross-reference below: resolveControllerType reads this to seed the type off the
    // pad's own USB identity.
    presentPads_ = std::move(presentPads);
    crossReferenceBindings(next);
    state_.slotList = std::move(next);

    syncInputRateDevices();
    state_.busy = anySessionLinking();
    republishRouting();
    republishStreamingCount();
    republishTrayMetrics();
    dropMuteForDepartedSlots();
    scheduleMoonlightReattach();

    // Every input the audio eligibility rules read funnels through this function (bindings,
    // session states, toggles via re-bind, the probe verdict via poolChanged, mute via
    // setSlotMicMuted), so the engines converge here and nowhere else.
    reconcileAudioEngines();

    diagnosticsRecorder_.observeSlots(state_.slotList);
    refreshAttachedIdentities();
    emit stateChanged();

    // Rides the same rebuild the Live transition triggered; the reducer's edge guard makes the
    // steady state free.
    prewarmCatalogs();

    // Last, because it can bind/unbind and therefore re-enter this function.
    applyBindingPresence();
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

reducer::HostAudioVerdict AppModel::hostControllerAudioFor(const QString& hostId) const {
    const auto* conn = wifi_->get(hostId);
    if (conn == nullptr) { return {}; } // conservative: no probe, no audio
    return {conn->hostMicAvailable(), conn->hostSpeakerAvailable(),
            conn->hostHapticAudioAvailable()};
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

audio::PadAudioRoute AppModel::audioRouteForSlot(const QString& slotId) const {
    return router_->audioRouteForSlot(slotId);
}

void AppModel::resolveAudioRoutes() {
    if (usbManager_ == nullptr) { return; }
    std::vector<audio::AudioPadCandidate> pads;
    for (const auto& [key, c] : usbManager_->controllers()) {
        // Every USB pad the raw-HID gateway enumerated, whichever path owns
        // its HID interface: the record carries the pad's own iProduct string
        // read off the device, and the audio function it is matched against
        // belongs to the OS on both paths. Bluetooth pads never get a record
        // (the gateway skips them), so nothing here can name a BT pad.
        if (!c.usbPresent) { continue; }
        const auto parser = pinnedModelOf(c.vendorId, c.productId).parser;
        pads.push_back(audio::AudioPadCandidate{c.vendorId, c.productId, c.name,
                                                input::usbparse::parserHasUsbAudio(parser),
                                                input::usbparse::parserHasHapticLanes(parser)});
    }
    // The channel query is per matched endpoint, not per device: this runs on
    // every USB poll, and asking the audio stack about every sound card each
    // time would be the expensive part of an otherwise cheap compare.
    auto routes = audio::resolvePadAudioRoutes(
        pads, audioGateway_.captureDeviceNames(), audioGateway_.playbackDeviceNames(),
        [this](const std::string& name) { return audioGateway_.playbackDeviceChannels(name); });
    if (!router_->setPadAudioRoutes(std::move(routes))) { return; }
    // The caps fold reads the routes, so every bound slot's descriptor has to
    // re-fold and re-PUT — this is the "an endpoint appeared/vanished
    // re-declares the slot" edge, and re-binding is the machinery that
    // already exists for it (attachSlot detects the change and converges via
    // the per-controller PUT; an unchanged fold is a no-op there).
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) { republishSlotCaps(it.key()); }
    rebuild();
}

void AppModel::republishSlotCaps(const QString& slotId) {
    const auto bound = hub_->boundConnection(slotId);
    if (!bound.has_value()) { return; }
    hub_->bind(slotId, bound->id);
}

void AppModel::republishSlotCapsLater(const audio::RefusedSlots& slotIds) {
    for (const auto& slotId : slotIds) {
        const QString id = QString::fromStdString(slotId);
        QMetaObject::invokeMethod(
            this, [this, id] { republishSlotCaps(id); }, Qt::QueuedConnection);
    }
}

net::WifiConnection* AppModel::boundWifiConnection(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return nullptr; }
    return wifi_->get(connId);
}

void AppModel::setSlotMicMuted(const QString& slotId, bool muted) {
    if (slotId.isEmpty()) { return; }
    micMuteStore_.setMuted(slotId.toStdString(), muted);
    const auto pad = reducer::parseDirectSlotId(slotId.toStdString());
    if (pad.has_value() && usbManager_ != nullptr) {
        // Keep the wire latch in step so kXusbMicMute holds the same state the
        // app shows; a no-op when the pad's own button was the writer.
        usbManager_->setPadMicMuted(*pad, muted);
    }
    // The lamp answers immediately and locally — a mute that waits on a host
    // round-trip feels dead. A host MSG_MIC_LED landing later repaints it
    // (last writer wins on the PAD; the UI keeps showing the local truth).
    actuateMicLed(slotId, muted ? proto::kMicLedStateOn : proto::kMicLedStateOff);
    // Restamps the slot card and re-runs the engine reconcile: muted closes
    // the capture device, unmuted reopens it.
    rebuild();
}

void AppModel::toggleSlotMicMute(const QString& slotId) {
    if (slotId.isEmpty()) { return; }
    setSlotMicMuted(slotId, !micMuteStore_.isMuted(slotId.toStdString()));
}

void AppModel::toggleAllMics() {
    // The order is decided against the fold as it stands before the first
    // write: setSlotMicMuted rebuilds, and the rebuild moves the fold.
    const auto order = reducer::micToggleAllFor(armedMicSlotIds_, capturingMicSlots_);
    if (!order.has_value()) { return; }
    for (const auto& slotId : order->slotIds) {
        setSlotMicMuted(QString::fromStdString(slotId), order->muted);
    }
}

void AppModel::onPadMicMuteChanged(const reducer::DirectPadKey& pad, bool muted) {
    // The latch already moved (the decoder owns it); this mirrors the store,
    // drives the lamp and reconciles the engines through the same single door
    // the UI click uses.
    setSlotMicMuted(padSlotId(pad), muted);
}

// Faltering counts as streaming: it is a session riding out missed acks, and tearing audio down
// two seconds before the input stream would flap on every blip.
static bool audioIsStreaming(const net::SessionState state) {
    return state == net::SessionState::Live || state == net::SessionState::Faltering;
}

// The width a voice opens the route's endpoint at: the endpoint's own when the stack reported
// one, so a 4-channel pad gets its stereo on the speaker pair and not spread across the
// actuators; the wire's stereo otherwise. The refusal ledger is keyed on the same figure.
static int playbackWidthOf(const audio::PadAudioRoute& route) {
    return route.playbackChannels > 0 ? route.playbackChannels : proto::kAudioSpeakerChannels;
}

audio::AudioSlotFacts AppModel::micFactsFor(const QString& slotId,
                                            const net::WifiConnection& conn) const {
    const std::string id = slotId.toStdString();
    audio::AudioSlotFacts mic;
    mic.streaming = audioIsStreaming(conn.state());
    mic.toggleOn = micEnabledStore_.isEnabled(id);
    mic.routeMatched = slotCarriesMicSource(slotId);
    mic.hostCarries = conn.hostMicAvailable();
    mic.muted = micMuteStore_.isMuted(id);
    return mic;
}

// The haptic lanes share the speaker's toggle (one endpoint, one switch) but have their own route
// fact and their own host verdict: a host with the speaker off and haptics on still streams them.
audio::AudioSlotFacts AppModel::speakerFactsFor(const QString& slotId,
                                                const net::WifiConnection& conn) const {
    audio::AudioSlotFacts speaker;
    speaker.streaming = audioIsStreaming(conn.state());
    speaker.toggleOn = speakerEnabledStore_.isEnabled(slotId.toStdString());
    speaker.routeMatched = slotCarriesSpeakerSink(slotId);
    speaker.hostCarries = conn.hostSpeakerAvailable();
    return speaker;
}

audio::AudioSlotFacts AppModel::hapticFactsFor(const QString& slotId,
                                               const net::WifiConnection& conn) const {
    audio::AudioSlotFacts haptic;
    haptic.streaming = audioIsStreaming(conn.state());
    haptic.toggleOn = speakerEnabledStore_.isEnabled(slotId.toStdString());
    haptic.routeMatched = slotCarriesHapticSink(slotId);
    haptic.hostCarries = conn.hostHapticAudioAvailable();
    return haptic;
}

// The hub folds these at bind, with the binding already published, so the bound connection is
// the one the slot is being attached to. An unbound slot promises nothing.
bool AppModel::micCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused = micEngine_.captureRefused(slotId.toStdString(), route.captureDeviceName);
    return audio::audioCapAdvertised(audio::audioCapFactsOf(micFactsFor(slotId, *conn), refused));
}

bool AppModel::speakerCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused =
        speakerEngine_.playbackRefused(slotId.toStdString(), source::audio::PlayoutLane::Speaker,
                                       route.playbackDeviceName, playbackWidthOf(route));
    return audio::audioCapAdvertised(
        audio::audioCapFactsOf(speakerFactsFor(slotId, *conn), refused));
}

bool AppModel::hapticAudioCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused =
        speakerEngine_.playbackRefused(slotId.toStdString(), source::audio::PlayoutLane::Haptic,
                                       route.playbackDeviceName, playbackWidthOf(route));
    return audio::audioCapAdvertised(
        audio::audioCapFactsOf(hapticFactsFor(slotId, *conn), refused));
}

void AppModel::collectMicForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                                 const audio::PadAudioRoute& route, AudioReconcile& out) const {
    const std::string slotId = s.id.toStdString();
    const audio::AudioSlotFacts mic = micFactsFor(s.id, conn);

    // The app-wide indicator folds the same facts with mute set aside: a muted slot still has a
    // microphone the user must be able to find.
    audio::AudioSlotFacts armed = mic;
    armed.muted = false;
    const bool isCapturing = audio::micCaptureEligible(mic);
    if (audio::micCaptureEligible(armed)) {
        out.armedMicSlotIds.push_back(slotId);
        if (isCapturing) { ++out.capturingMicSlots; }
    }
    if (!isCapturing) { return; }

    source::audio::MicCaptureTarget target;
    target.slotId = slotId;
    target.captureDeviceName = route.captureDeviceName;
    auto sender = router_->micSenderForSlot(s.id);
    if (!sender) { return; }
    target.send = std::move(sender);
    out.micTargets.push_back(std::move(target));
}

// Null when the slot is unbound, and null when it is bound but the host has not yet answered with
// the controller index every audio frame is addressed by.
std::optional<source::audio::SpeakerVoiceTarget>
AppModel::speakerVoiceFor(const models::ControllerSlot& s, net::WifiConnection& conn,
                          const audio::PadAudioRoute& route,
                          source::audio::PlayoutLane lane) const {
    if (!s.boundConnectionId.has_value()) { return std::nullopt; }
    const auto descriptor = conn.descriptorFor(s.id);
    if (!descriptor.has_value()) { return std::nullopt; }
    source::audio::SpeakerVoiceTarget voice;
    voice.connectionId = s.boundConnectionId->toStdString();
    voice.controllerIndex = descriptor->ctrlIdx;
    voice.slotId = s.id.toStdString();
    voice.playbackDeviceName = route.playbackDeviceName;
    voice.lane = lane;
    voice.deviceChannels = playbackWidthOf(route);
    return voice;
}

void AppModel::collectSpeakerForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                                     const audio::PadAudioRoute& route, AudioReconcile& out) const {
    if (audio::speakerPlayoutEligible(speakerFactsFor(s.id, conn))) {
        if (auto voice = speakerVoiceFor(s, conn, route, source::audio::PlayoutLane::Speaker)) {
            out.speakerVoices.push_back(std::move(*voice));
        }
    }
    if (audio::speakerPlayoutEligible(hapticFactsFor(s.id, conn))) {
        if (auto voice = speakerVoiceFor(s, conn, route, source::audio::PlayoutLane::Haptic)) {
            out.speakerVoices.push_back(std::move(*voice));
        }
    }
}

// A departed device's voices and captures close first, so a replug that lands between two route
// resolves never keeps a dead handle; then the routes re-resolve and the engines re-converge,
// whether or not the routes read the same by name. The device's refusals leave with it, and the
// slots that lost one re-fold AFTER the reconcile, so a device that came back and refused again is
// on record before its descriptor is read: one PUT with the right answer, not one on and one off.
void AppModel::onAudioDevicesChanged() {
    const audio::RefusedSlots lapsedPlayout =
        speakerEngine_.closeOnDevicesAbsent(audioGateway_.playbackDeviceNames());
    const audio::RefusedSlots lapsedCapture =
        micEngine_.closeOnDevicesAbsent(audioGateway_.captureDeviceNames());
    resolveAudioRoutes();
    reconcileAudioEngines();
    for (const auto& slotId : lapsedPlayout) { republishSlotCaps(QString::fromStdString(slotId)); }
    for (const auto& slotId : lapsedCapture) { republishSlotCaps(QString::fromStdString(slotId)); }
}

// Any bound USB pad, Direct or Standard: the engines talk to the pad's audio endpoints, which the
// OS presents whichever path owns HID. A Bluetooth pad has no route to find, so it is skipped
// before the lookup rather than after.
net::WifiConnection* AppModel::audioConnectionFor(const models::ControllerSlot& s) const {
    if (s.bluetooth || !s.boundConnectionId.has_value()) { return nullptr; }
    return wifi_->get(*s.boundConnectionId);
}

void AppModel::reconcileAudioEngines() {
    AudioReconcile out;
    for (const auto& s : state_.slotList) {
        auto* conn = audioConnectionFor(s);
        if (conn == nullptr) { continue; }
        const auto route = audioRouteForSlot(s.id);
        collectMicForSlot(s, *conn, route, out);
        collectSpeakerForSlot(s, *conn, route, out);
    }

    // A refusal that appeared or lapsed moves the slot's caps, and the descriptor follows: the
    // host turns the haptics into rumble, or stops streaming into a voice that is not there.
    republishSlotCapsLater(micEngine_.reconcile(out.micTargets));
    republishSlotCapsLater(speakerEngine_.reconcile(out.speakerVoices));

    armedMicSlotIds_ = std::move(out.armedMicSlotIds);
    capturingMicSlots_ = out.capturingMicSlots;
    micIndicator_ =
        reducer::micIndicatorFor(static_cast<int>(armedMicSlotIds_.size()), capturingMicSlots_);
    micIndicatorObs_.set(micIndicator_);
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

void AppModel::syncInputRateDevices() {
    if (!inputRateStore_) { return; }
    QSet<QString> present;
    for (const auto& s : state_.slotList) {
        present.insert(s.id);
        inputRateStore_->addDevice(s.id.toStdString()); // idempotent
    }
    // Drop departed slots so a later re-attach re-baselines from 0 instead of
    // inheriting a stale anchor.
    for (auto it = liveRatesBySlot_.begin(); it != liveRatesBySlot_.end();) {
        if (present.contains(it.key())) {
            ++it;
        } else {
            inputRateStore_->removeDevice(it.key().toStdString());
            it = liveRatesBySlot_.erase(it);
        }
    }
}

void AppModel::onInputRatesChanged(const source::SlotInputRatesMap& rates) {
    // Cached so a later slot-list rebuild keeps the numbers. directPollHz is
    // owned by the USB poll path, not the store, so it is preserved here.
    bool changed = false;
    for (const auto& [slotId, r] : rates) {
        const QString id = QString::fromStdString(slotId);
        models::SlotLiveRates next = liveRatesBySlot_.value(id);
        next.gamepadHz = r.gamepadHz;
        next.gamepadPeakHz = r.gamepadPeakHz;
        next.motionHz = r.motionHz;
        next.motionPeakHz = r.motionPeakHz;
        if (liveRatesBySlot_.value(id) != next) {
            liveRatesBySlot_.insert(id, next);
            changed = true;
        }
    }
    if (!changed) { return; }
    // Patched in place rather than through rebuild(): a pure rate change needs
    // no routing or twin-dedup recompute.
    bool visibleChange = false;
    for (auto& s : state_.slotList) {
        const auto rit = liveRatesBySlot_.constFind(s.id);
        if (rit == liveRatesBySlot_.constEnd()) { continue; }
        models::SlotLiveRates merged = rit.value();
        merged.directPollHz = s.liveRates.directPollHz;
        if (s.liveRates != merged) {
            s.liveRates = merged;
            visibleChange = true;
        }
    }
    if (visibleChange) { emit slotRatesChanged(); }
}

int AppModel::resolveControllerType(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return proto::kControllerTypeXbox; }
    return currentTypeForConnection(connId, slotId);
}

int AppModel::currentTypeFor(const QString& slotId) const { return resolveControllerType(slotId); }

int AppModel::currentTypeForConnection(const QString& connId, const QString& slotId) const {
    if (connId.isEmpty()) { return proto::kControllerTypeXbox; }
    const auto userOverride = typeStore_.typeFor(connId.toStdString(), slotId.toStdString());
    std::optional<models::CatalogDto> cached;
    if (auto* conn = wifi_->get(connId)) { cached = catalogRepo_.cached(conn->server().id()); }
    // The PAD'S OWN USB identity has to reach the seed, or the ladder skips the
    // catalog's `emulates` hints and every pad falls through to the first
    // offered type — which is how a Switch Pro ends up declared as a virtual
    // DualShock 4. SDL exposes no type slug through the bridge, so only the usb
    // half of the hint is matched; an unresolvable pad passes an empty key.
    const auto identity = boundPadIdentity(slotId);
    const QString vidPid =
        identity ? QString::fromStdString(reducer::vidPidKey(identity->first, identity->second))
                 : QString();
    return reducer::seedControllerType(userOverride, cached, /*sdlTypeSlug=*/QString(), vidPid);
}

QList<composer::PickableType> AppModel::pickableTypesFor(const QString& slotId) const {
    return pickableTypesForConnection(hub_->bindings().value(slotId));
}

QList<composer::PickableType> AppModel::pickableTypesForConnection(const QString& connId) const {
    if (connId.isEmpty()) { return {}; }
    if (auto* conn = wifi_->get(connId)) {
        if (auto cached = catalogRepo_.cached(conn->server().id())) {
            return composer::offerableTypes(*cached);
        }
    }
    // Fall back to the last fetched catalog, so a freshly-bound slot still
    // offers the known types.
    return catalogComposer_.state().value();
}

bool AppModel::hasRememberedTypeForConnection(const QString& connId, const QString& slotId) const {
    if (connId.isEmpty() || slotId.isEmpty()) { return false; }
    return typeStore_.typeFor(connId.toStdString(), slotId.toStdString()).has_value();
}

std::optional<int> AppModel::rememberedTypeForConnection(const QString& connId,
                                                         const QString& slotId) const {
    if (connId.isEmpty() || slotId.isEmpty()) { return std::nullopt; }
    return typeStore_.typeFor(connId.toStdString(), slotId.toStdString());
}

void AppModel::rememberControllerType(const QString& connId, const QString& slotId, int type) {
    if (connId.isEmpty() || slotId.isEmpty()) { return; }
    typeStore_.setType(connId.toStdString(), slotId.toStdString(), type);
    auto s = repository::makeSettings();
    s->beginGroup(QStringLiteral("controller_type_memory"));
    s->beginGroup(connId);
    s->setValue(slotId, type);
    s->endGroup();
    s->endGroup();
}

void AppModel::forgetRememberedTypeForConnection(const QString& connId, const QString& slotId) {
    if (connId.isEmpty() || slotId.isEmpty()) { return; }
    typeStore_.clear(connId.toStdString(), slotId.toStdString());
    auto s = repository::makeSettings();
    s->beginGroup(QStringLiteral("controller_type_memory"));
    s->beginGroup(connId);
    s->remove(slotId);
    s->endGroup();
    s->endGroup();
}

void AppModel::forgetRememberedTypesForConnection(const QString& connId) {
    if (connId.isEmpty()) { return; }
    typeStore_.clearConnection(connId.toStdString());
    auto s = repository::makeSettings();
    s->beginGroup(QStringLiteral("controller_type_memory"));
    s->remove(connId);
    s->endGroup();
}

void AppModel::setSlotControllerType(const QString& slotId, int type) {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return; } // unbound: nothing to emulate
    rememberControllerType(connId, slotId, type);
    // The pick travels into the standing binding, so a restart sends the type last chosen.
    if (auto standing = moonlight_->standingBinding(slotId);
        standing && standing->hostUuid == connId) {
        standing->controllerType = type;
        moonlight_->rememberBinding(*standing);
    }
    // Re-attach so the new descriptor is PUT: bind() re-reads
    // resolveControllerType, which now returns the override.
    hub_->bind(slotId, connId);
    // A Steam slot's pad pick needs the type's surface, so the pick in force can move.
    syncTrackpadPicks();
}

// The repository is keyed on the stable satellite id, which IS the connection
// id the binding surfaces carry, so these need no wifi_ lookup.

bool AppModel::hasCatalogFor(const QString& hostId) const {
    return hostId.isEmpty() ? false : catalogRepo_.cached(hostId).has_value();
}

std::optional<models::CatalogTypeDto> AppModel::catalogTypeFor(const QString& hostId,
                                                               int type) const {
    if (hostId.isEmpty()) { return std::nullopt; }
    const auto cached = catalogRepo_.cached(hostId);
    if (!cached.has_value()) { return std::nullopt; }
    for (const auto& t : cached->controllerTypes) {
        if (t.id == type) { return t; }
    }
    return std::nullopt;
}

QHash<QString, models::CatalogHostFeatureDto>
AppModel::catalogHostFeatures(const QString& hostId) const {
    if (hostId.isEmpty()) { return {}; }
    const auto cached = catalogRepo_.cached(hostId);
    if (!cached.has_value()) { return {}; }
    return cached->hostFeatures;
}

void AppModel::refreshCatalogForSlot(const QString& slotId) {
    refreshCatalogForConnection(hub_->bindings().value(slotId));
}

void AppModel::refreshCatalogForConnection(const QString& connId, bool forceRefresh) {
    if (connId.isEmpty()) { return; }
    auto* conn = wifi_->get(connId);
    if (conn == nullptr) { return; }
    const auto server = conn->server();
    const QString satId = server.id();
    if (!forceRefresh) {
        if (const auto fresh = catalogRepo_.tryFresh(satId)) {
            const bool shouldNotify = !catalogState_.isSuccess() || catalogState_.stale ||
                                      !catalogState_.hasData() || lastCatalogSatId_ != satId;
            lastCatalogSatId_ = satId;
            catalogState_ = core::toSuccess(catalogState_, *fresh);
            catalogSnapshot_.set(composer::CatalogSnapshot{*fresh});
            if (shouldNotify) { emit catalogStateChanged(); }
            return;
        }
    }
    lastCatalogSatId_ = satId;
    // The satellite falls back to en if it can't serve this chain.
    const QString acceptLanguage = QLocale().bcp47Name();
    // Loading keeps any prior catalog as stale, so the picker shows a spinner
    // over the last-known types rather than an empty list.
    catalogState_ = core::toLoading(catalogState_);
    emit catalogStateChanged();
    catalogRepo_.catalogFor(
        server, satId, acceptLanguage,
        [this](const source::CatalogState& state) {
            catalogState_ = state;
            // Feed the composer on fresh, 304-revalidated
            // AND stale-served-on-error data; its
            // distinct-until-changed suppresses no-ops.
            if (state.hasData()) { catalogSnapshot_.set(composer::CatalogSnapshot{*state.data}); }
            emit catalogStateChanged();
        },
        forceRefresh);
}

void AppModel::prewarmCatalogs() {
    std::vector<reducer::CatalogLink> links;
    const auto conns = wifi_->connections();
    links.reserve(static_cast<std::size_t>(conns.size()));
    for (auto* conn : conns) {
        links.emplace_back(conn->server().id().toStdString(),
                           conn->state() == net::SessionState::Live);
    }
    const auto targets = reducer::catalogPrewarmTargets(links, prewarmedCatalogs_);
    if (targets.empty()) { return; }
    const QString acceptLanguage = QLocale().bcp47Name();
    for (const auto& satIdStd : targets) {
        const QString satId = QString::fromStdString(satIdStd);
        auto* conn = wifi_->get(satId);
        if (conn == nullptr) { continue; }
        // Unlike refreshCatalogForConnection this never touches catalogState_:
        // a background warm must not flip the picker into Loading. The snapshot
        // still updates so an already-open picker sees fresh types.
        catalogRepo_.catalogFor(
            conn->server(), satId, acceptLanguage,
            [this](const source::CatalogState& state) {
                if (state.hasData()) {
                    catalogSnapshot_.set(composer::CatalogSnapshot{*state.data});
                }
            },
            /*forceRefresh=*/true);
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

void AppModel::setDiscoverySurfaceActive(bool active) {
    if (onDiscoverySurface_ == active) { return; }
    onDiscoverySurface_ = active;
    evaluateDiscovery();
}

void AppModel::republishTrayMetrics() {
    int online = 0;
    int trouble = 0;
    for (const auto& summary : state_.connections) {
        if (summary.live == models::LinkState::Connected ||
            summary.live == models::LinkState::Unstable) {
            ++online;
        }
        if (summary.live == models::LinkState::Stale ||
            summary.live == models::LinkState::Unstable) {
            ++trouble;
        }
    }
    if (moonlight_ != nullptr) {
        for (const auto& row : moonlight_->rows()) {
            if (row.link == source::moon::MoonlightLinkState::Live) { ++online; }
            if (row.link == source::moon::MoonlightLinkState::Failed) { ++trouble; }
        }
    }
    const bool scanning = (wifi_ != nullptr && wifi_->isScanning()) ||
                          (moonlight_ != nullptr && moonlight_->isScanning());
    onlinePcsCount_.set(online);
    troublePcsCount_.set(trouble);
    scanningActive_.set(scanning);
}

void AppModel::stopAllStreaming() {
    // Snapshot IDs before disconnecting: disconnectConnection() synchronously
    // triggers onHubChanged(), which reassigns state_.connections.
    QStringList satelliteIds;
    satelliteIds.reserve(state_.connections.size());
    for (const auto& summary : state_.connections) {
        if (summary.live == models::LinkState::Connected ||
            summary.live == models::LinkState::Unstable ||
            summary.live == models::LinkState::Connecting) {
            satelliteIds.append(summary.id);
        }
    }
    QStringList moonlightUuids;
    if (moonlight_ != nullptr) {
        const auto rows = moonlight_->rows();
        moonlightUuids.reserve(static_cast<qsizetype>(rows.size()));
        for (const auto& row : rows) {
            if (row.link == source::moon::MoonlightLinkState::Live ||
                row.link == source::moon::MoonlightLinkState::Linking) {
                moonlightUuids.append(row.uuid);
            }
        }
    }
    for (const QString& id : satelliteIds) { connections_->disconnectConnection(id); }
    if (moonlight_ != nullptr) {
        for (const QString& uuid : moonlightUuids) { moonlight_->disconnectHost(uuid); }
    }
}

void AppModel::rescanNow() {
    if (sleeping_) { return; }
    triggerDiscoverySweep(/*force=*/true);
    if (discoveryActive_ && foregroundDiscoveryTimer_ != nullptr) {
        foregroundDiscoveryTimer_->start();
    }
}

void AppModel::setInspectionActive(bool active) {
    if (inspectionActive_ == active) { return; }
    inspectionActive_ = active;
    if (bridge_ != nullptr) { bridge_->setInspectionActive(active); }
    updateInputRateTimer();
}

void AppModel::updateInputRateTimer() {
    if (inputRateTimer_ == nullptr) { return; }
    const bool visible = backgroundCoordinator_->windowVisible().value();
    const bool shouldRun = appStarted_ && (visible || isStreamingActive() || inspectionActive_);
    if (shouldRun) {
        if (!inputRateTimer_->isActive()) { inputRateTimer_->start(); }
    } else if (inputRateTimer_->isActive()) {
        inputRateTimer_->stop();
    }
}

bool AppModel::isStreamingActive() const {
    if (streamingSlotCount_.value() > 0) { return true; }
    for (const auto& row : moonlight_->rows()) {
        if (row.link == source::moon::MoonlightLinkState::Live) { return true; }
    }
    return false;
}

void AppModel::evaluateDiscovery() {
    const reducer::DiscoveryPolicyInput input{
        appStarted_,
        backgroundCoordinator_->windowVisible().value(),
        sleeping_,
        isStreamingActive(),
        onDiscoverySurface_,
        /*localNetworkPermitted=*/true,
    };
    const auto reduction = reducer::reduceDiscoveryGate(discoveryActive_, input);
    if (reduction.transition == reducer::DiscoveryTransition::NoOp) { return; }
    discoveryActive_ = reduction.nextActive;
    emit discoveryActiveChanged();
    if (reduction.transition == reducer::DiscoveryTransition::StartOrResume) {
        if (foregroundDiscoveryTimer_ != nullptr) { foregroundDiscoveryTimer_->start(); }
        triggerDiscoverySweep(/*force=*/false);
    } else {
        if (foregroundDiscoveryTimer_ != nullptr) { foregroundDiscoveryTimer_->stop(); }
        wifi_->stopDiscovery();
        moonlight_->stopDiscovery();
    }
}

void AppModel::triggerDiscoverySweep(bool force) {
    wifi_->startDiscovery(force);
    moonlight_->startDiscovery(force);
}

} // namespace dish
