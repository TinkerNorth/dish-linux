// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"

#include "composer/StreamingSlotCount.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/HandheldEnvironment.h"
#include "repository/AppSettings.h"
#include "source/screen/ScreenAudioOutput.h"
#include "source/system/LinuxMachineAnchor.h"
#include "source/usb/HidrawGateway.h"

#include <QDateTime>
#include <QSet>

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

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

} // namespace

AppModel::Surroundings AppModel::Surroundings::ofThisPc() {
    Surroundings s;
    s.priorityBus = std::make_unique<source::DbusPriorityBus>();
    s.inhibitor = std::make_unique<source::FreedesktopWakeInhibitor>();
    s.sleepMonitor = std::make_unique<source::LogindSleepMonitor>();
    s.tray = source::makeSystemTrayIcon();
    s.notifier = std::make_unique<source::FreedesktopNotifier>();
    s.backgroundPortal = std::make_unique<source::BackgroundPortal>();
    s.bluetoothRadio = std::make_unique<source::system::BluezRadioSource>(nullptr);
    s.displayTopology = std::make_unique<source::system::DisplayTopologySource>(nullptr);
    s.machineAnchor = std::make_shared<source::system::LinuxMachineAnchor>();
    s.usb = [](const source::PriorityRequester* priority,
               const controllerdb::PadModelResolver& models) {
        return std::make_unique<source::usb::HidrawGateway>(models, priority);
    };
    return s;
}

AppModel::AppModel(Surroundings surroundings, QObject* parent, PlatformHooks hooks)
    : QObject(parent), priorityBus_(std::move(surroundings.priorityBus)),
      store_(
          std::make_unique<net::ConnectionStore>(nullptr, std::move(surroundings.machineAnchor))),
      featureSettings_(std::make_unique<FeatureSettings>(nullptr)),
      inhibitor_(std::move(surroundings.inhibitor)),
      themeController_(themeStore_.state(), std::move(hooks.detectSystemAppearance),
                       std::move(hooks.applyAppearance)),
      crashController_(crashStore_.state(), &crashBackend_), tray_(std::move(surroundings.tray)),
      notifier_(std::move(surroundings.notifier)),
      backgroundPortal_(std::move(surroundings.backgroundPortal)),
      sleepMonitor_(std::move(surroundings.sleepMonitor)), updateChecker_(&updatePrefs_, nullptr),
      catalogHttp_(std::make_unique<net::HTTPClient>(nullptr)), catalogRepo_(catalogHttp_.get()),
      motionEnabledStore_(&motionPrefRepo_), joystickRemapStore_(&joystickRemapRepo_),
      catalogSnapshot_(composer::CatalogSnapshot{}), catalogComposer_(catalogSnapshot_),
      usbPathStore_(&usbPathRepo_), bluetoothRadio_(std::move(surroundings.bluetoothRadio)),
      diagnosticsHandoff_(std::make_unique<source::DiagnosticsHandoff>(nullptr)),
      controllerActivity_([this] { return processor_.actuationCount(); }),
      wakeComposer_(streamingSlotCount_, controllerActivity_.state(), keepAwakeStore_.state(),
                    screenPictureAwake_),
      wakeController_(wakeComposer_.state(), inhibitor_.get()),
      wifi_(std::make_unique<net::WifiConnectionManager>(store_.get(), &priority_, nullptr,
                                                         std::move(surroundings.wifiScan))),
      hub_(std::make_unique<net::ConnectionHub>(wifi_.get(), store_.get(), nullptr)),
      bridge_(
          std::make_unique<input::SDLGamepadBridge>(&processor_, padModels_, &priority_, nullptr)),
      usbObserver_(this), moonlight_(std::make_unique<source::moon::MoonlightManager>(
                              nullptr, nullptr, &priority_, std::move(surroundings.moonlightScan),
                              store_->facade().installIdentity().isMixedStanding())),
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
        republishRouting();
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
                         if (!ok) {
                             if (identityMixed()) {
                                 emit errorMessage(util::localizedCopy(
                                     util::CopyKey::InstallIdentityResetIncomplete));
                             }
                             return;
                         }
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

    // Dormant until start() arms the hotplug monitor. reconcile() then auto-claims
    // the verified fast-lane models; every other or failed pad stays on SDL via
    // the FSM's Routed phase.
    usbGateway_ = surroundings.usb ? surroundings.usb(&priority_, padModels_) : nullptr;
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
    // Global forwarded-feature switches (D-4): republish lock-free routes (which halts active
    // motors if global rumble went off), and re-fold touchpad descriptors on bound slots.
    QObject::connect(featureSettings_.get(), &FeatureSettings::changed, this, [this] {
        republishRouting();
        const auto bindings = hub_->bindings();
        for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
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
    displayTopology_ = std::move(surroundings.displayTopology);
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
        if (!touchpadModeStore_.modeFor(newId.toStdString()).has_value()) {
            touchpadModeStore_.setMode(newId.toStdString(), *pick);
        }
        touchpadModeStore_.clearMode(oldId.toStdString());
    }
    appFavoritesRepo_.migratePcId(oldId, newId);

    // Migrate ALL remembered controller types for oldId -> newId (including
    // currently unplugged/unbound pads) without clobbering existing newId picks.
    std::map<QString, int> oldTypes;
    for (const auto& [slotStd, type] : typeStore_.entriesForConnection(oldId.toStdString())) {
        oldTypes.emplace(QString::fromStdString(slotStd), type);
    }
    {
        auto s = repository::makeSettings();
        if (s->status() == QSettings::NoError) {
            s->beginGroup(QStringLiteral("controller_type_memory"));
            s->beginGroup(oldId);
            for (const QString& slotKey : s->childKeys()) {
                bool ok = false;
                const int val = s->value(slotKey).toInt(&ok);
                if (ok) { oldTypes.try_emplace(slotKey, val); }
            }
            s->endGroup();
            s->endGroup();
        }
    }
    typeStore_.migrateConnection(oldId.toStdString(), newId.toStdString());
    for (const auto& [slotId, type] : oldTypes) {
        typeStore_.setTypeIfAbsent(newId.toStdString(), slotId.toStdString(), type);
    }
    {
        auto s = repository::makeSettings();
        if (s->status() == QSettings::NoError) {
            s->beginGroup(QStringLiteral("controller_type_memory"));
            s->beginGroup(newId);
            for (const auto& [slotId, type] : oldTypes) {
                if (!s->contains(slotId)) { s->setValue(slotId, type); }
            }
            s->endGroup();
            s->remove(oldId);
            s->endGroup();
        }
    }

    const auto currentBindings = hub_->bindings();
    for (auto it = currentBindings.cbegin(); it != currentBindings.cend(); ++it) {
        if (it.value() != oldId) { continue; }
        const QString& slotId = it.key();
        hub_->unbind(slotId);
        hub_->bind(slotId, newId);
    }
}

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
