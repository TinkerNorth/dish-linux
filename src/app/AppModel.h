// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "app/FeatureSettings.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "Models/Models.h"
#include "Network/ConnectionHub.h"
#include "Network/ConnectionStore.h"
#include "Network/WifiConnectionManager.h"
#include "app/SlotRouter.h"
#include "Util/Sandbox.h"
#include "architecture/Observable.h"
#include "composer/CatalogComposer.h"
#include "composer/ControllerDbCoordinator.h"
#include "composer/BackgroundCoordinator.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/CrashReportingController.h"
#include "composer/DiagnosticsRecorder.h"
#include "source/system/CrashReportingBackend.h"
#include "composer/MultiStreamController.h"
#include "composer/RumbleSwitchController.h"
#include "composer/SleepCoordinator.h"

#include "composer/ThemeController.h"
#include "composer/TrayComposer.h"
#include "composer/TrayController.h"
#include "composer/WakeStateComposer.h"
#include "composer/WakeStateController.h"
#include "repository/AudioPreferenceRepository.h"
#include "repository/DeadzoneRepository.h"
#include "repository/MotionPreferenceRepository.h"
#include "repository/RumblePreferenceRepository.h"
#include "core/input/UsbReportParsers.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/reducer/BindingPresence.h"
#include "core/reducer/BatteryRouting.h"
#include "composer/FeedbackBenchCoordinator.h"
#include "core/reducer/BenchItems.h"
#include "core/reducer/FeedbackRouting.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "core/reducer/HostAudioVerdict.h"
#include "core/reducer/MicIndicatorState.h"
#include "core/reducer/PollRateSampler.h"
#include "core/audio/AudioEnginePolicy.h"
#include "core/controllerdb/AttachedRecords.h"
#include "core/controllerdb/ControllerCatalog.h"
#include "core/controllerdb/PadModel.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/WriteVerdict.h"
#include "core/audio/AudioRefusal.h"
#include "core/audio/PadAudioMatcher.h"
#include "core/thread/MpscQueue.h"
#include "architecture/TrackedMutex.h"
#include "source/audio/MicCaptureEngine.h"
#include "source/audio/SdlAudioGateway.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/connection/ParallelHostProbe.h"
#include "source/controllerdb/ControllerDbGateway.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/input/ControllerActivitySource.h"
#include "source/input/GamepadNavBridge.h"
#include "source/inputrate/InputRateStore.h"
#include "source/http/SatelliteCatalogRepository.h"
#include "source/notification/DesktopNotifier.h"
#include "source/notification/DishNotifications.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/ControllerDbPreferenceStore.h"
#include "source/store/ControllerTypeStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/JoystickRemapStore.h"
#include "source/store/KeepAwakePreferenceStore.h"
#include "source/store/AudioEnabledStore.h"
#include "source/store/MicMuteStore.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"
#include "source/store/SlotSwitches.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/PadTestOutcomeStore.h"
#include "source/store/TouchpadModeStore.h"
#include "source/store/TrackpadPickStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/UpdatePreferenceStore.h"
#include "source/store/UsbPathPreferenceStore.h"
#include "source/system/BackgroundPortal.h"
#include "source/system/DiagnosticsHandoff.h"
#include "source/system/MachineIdentity.h"
#include "source/system/SleepMonitor.h"
#include "source/system/ThreadPriority.h"
#include "source/system/WakeInhibitor.h"
#include "source/tray/StatusNotifierTrayIcon.h"
#include "source/tray/TrayIcon.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/usb/UsbGamepadManager.h"
#include "source/usb/HidrawGateway.h"
#include "update/UpdateChecker.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

#include <array>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace dish {

// The single immutable state slice the UI consumes, mirroring dish-android's
// MainUiState so every client exposes one canonical object rather than a fan of
// independent fields and signals.
struct MainUiState {
    // Named `slotList`, not `slots`: moc treats `slots` as a reserved keyword
    // via Q_SLOTS and won't parse a member with that name.
    QList<models::ControllerSlot> slotList;
    QList<models::ConnectionSummary> connections;
    std::optional<models::DiscoveredServer> pairingTarget;
    bool busy = false;
};

// Owns the network and input layers and stitches them together. Maintains a
// slotId -> WifiConnection routing table written on the Qt main thread and read
// from the SDL gamepad thread on every report.
class AppModel : public QObject {
    Q_OBJECT
  public:
    // Optional UI-layer hooks injected from main() (Layer 8) so src/app/ never
    // includes src/UI/ upward while production keeps live theme and desktop copy.
    struct PlatformHooks {
        composer::ThemeController::SystemReader detectSystemAppearance;
        composer::ThemeController::ApplySink applyAppearance;
        composer::BackgroundCopy backgroundCopy;
    };

    // The unique_ptr overload lets tests inject a fake inhibitor.
    explicit AppModel(QObject* parent = nullptr, PlatformHooks hooks = {});
    AppModel(std::unique_ptr<source::WakeInhibitor> inhibitor, QObject* parent = nullptr,
             PlatformHooks hooks = {});
    ~AppModel() override;

    net::ConnectionStore* store() { return store_.get(); }
    net::WifiConnectionManager* wifi() { return wifi_; }
    net::ConnectionHub* hub() { return hub_; }
    // The reactive/command surface the UI binds to. Hot-path binding and
    // routing still live on hub().
    composer::ConnectionCoordinator* connections() { return connections_; }
    // The flight recorder behind the Diagnostics page: link and pad events,
    // oldest first and bounded, for this run only.
    const arch::Observable<std::vector<reducer::DiagnosticsEvent>>& diagnosticsLog() const {
        return diagnosticsLog_.state();
    }
    input::GamepadInputProcessor* processor() { return &processor_; }
    input::SDLGamepadBridge* bridge() { return bridge_; }
    composer::WakeStateController* wake() { return &wakeController_; }
    source::KeepAwakePreferenceStore* keepAwakeStore() { return &keepAwakeStore_; }
    // The app's in-app toast bus, including one-shot per-toast actions (e.g.
    // Undo for D-91 bindings made by playing).
    source::DishNotifications* notifications() { return &notifications_; }
    // Protocol 6/7/8 screen, sound, Cast, Moonlight Play, and Multi-Stream coordinator.
    composer::MultiStreamController* multiStream() { return multiStream_.get(); }
    const composer::MultiStreamController* multiStream() const { return multiStream_.get(); }
    source::StreamQuickSettingsStore* quickSettingsStore() { return &quickSettingsStore_; }
    source::nav::GamepadNavBridge* gamepadNav() { return &gamepadNav_; }
    source::connection::ParallelHostProbe* parallelProbe() { return parallelProbe_; }

    // The derived wake intent, where `reach` is how far the hold reaches.
    // Read-only; the header's streaming pill subscribes to it.
    const arch::Observable<composer::WakeState>& wakeState() const { return wakeComposer_.state(); }
    FeatureSettings* featureSettings() { return featureSettings_; }

    source::OnboardingPreferenceStore* onboardingStore() { return &onboardingStore_; }
    source::ThemePreferenceStore* themeStore() { return &themeStore_; }
    source::CrashReportingStore* crashStore() { return &crashStore_; }
    source::BackgroundPreferenceStore* backgroundStore() { return &backgroundStore_; }
    // The close policy, the tray's two commands and the window-visible fact the
    // tray item is derived from.
    composer::BackgroundCoordinator* background() { return backgroundCoordinator_; }

    // The auto-updater. The store is the reactive preference slice the Settings
    // page binds to; the coordinator owns the state machine, the timers and the
    // worker thread, and is started from start().
    source::UpdatePreferenceStore* updatePreferenceStore() { return &updatePrefs_; }
    update::UpdateChecker* updates() { return &updateChecker_; }

    repository::DeadzoneRepository* deadzoneRepository() { return &deadzoneRepo_; }
    source::MotionEnabledStore* motionEnabledStore() { return &motionEnabledStore_; }
    source::RumbleEnabledStore* rumbleEnabledStore() { return &rumbleEnabledStore_; }
    // The controller-audio toggles, persisted per binding slot like motion.
    // Mic defaults OFF (privacy), speaker ON; the stores own those defaults.
    source::MicEnabledStore* micEnabledStore() { return &micEnabledStore_; }
    source::SpeakerEnabledStore* speakerEnabledStore() { return &speakerEnabledStore_; }
    // Live per-slot mute, deliberately unpersisted (see MicMuteStore.h).
    source::MicMuteStore* micMuteStore() { return &micMuteStore_; }
    source::TouchpadModeStore* touchpadModeStore() { return &touchpadModeStore_; }
    source::TrackpadPickStore* trackpadPickStore() { return &trackpadPickStore_; }

    // Both mute controls land here: the slot card's click and (via the
    // observer's edge upcall) the DualSense's own button. Writes the store,
    // syncs the claimed pad's wire latch, drives the pad's mute lamp locally
    // at once — the button must never feel dead waiting on a host round-trip;
    // a later MSG_MIC_LED repaints the lamp, last writer wins THERE, while the
    // UI keeps showing this local truth — and re-runs the engine reconcile.
    void setSlotMicMuted(const QString& slotId, bool muted);
    void toggleSlotMicMute(const QString& slotId);
    // The app-wide microphone surface (the shell header's chip, on every page):
    // one state folded over every bound slot's audio facts, derived inside
    // reconcileAudioEngines so it can never disagree with the capture engine.
    // Read after stateChanged.
    reducer::MicIndicatorState micIndicator() const { return micIndicator_; }
    // Mute every armed slot, or unmute every armed slot, whichever the state
    // says (Live mutes, Muted unmutes). A no-op with nothing armed. Each slot
    // goes through setSlotMicMuted, so the wire latch, the pad's lamp and the
    // engine reconcile all follow, exactly as a click on the slot card would.
    void toggleAllMics();
    source::JoystickRemapStore* joystickRemapStore() { return &joystickRemapStore_; }

    // The stored override if any, else the default layout.
    input::JoystickRemap remapFor(int vendorId, int productId) const;

    // Both republish, which pushes the whole set into the bridge so the change
    // takes effect live.
    void setJoystickRemap(int vendorId, int productId, const input::JoystickRemap& remap);
    void clearJoystickRemap(int vendorId, int productId);

    // While capture is on, the bridge emits rawJoystickInput, which AppModel
    // re-emits.
    void setInputCaptureEnabled(bool enabled);

    QList<input::SDLGamepadBridge::Device> attachedDevices() const { return bridge_->devices(); }

    // Runs on the Qt main thread, never per input event: the settings page calls
    // it on a slider change so the hot path picks the profile up without a
    // re-attach. Persistence is the page's job.
    void applyDeadzones(const QString& deviceId, const input::deadzone::Deadzones& dz);

    source::ControllerTypeStore* typeStore() { return &typeStore_; }

    // Empty if the slot is unbound or no catalog has landed yet.
    QList<composer::PickableType> pickableTypesFor(const QString& slotId) const;

    // Keyed on the CONNECTION instead of an existing binding: the wizard and the
    // bind-mode editor pick a type for a pad that is not bound yet, so the
    // slot-keyed read above would always vend nothing.
    QList<composer::PickableType> pickableTypesForConnection(const QString& connId) const;

    // The user override if set, else the bound catalog's first offered type,
    // else Xbox. Pre-selects the picker.
    int currentTypeFor(const QString& slotId) const;

    // The type a slot WOULD start on against a connection it is not bound to.
    int currentTypeForConnection(const QString& connId, const QString& slotId) const;
    // True when a previous Emulate-as choice is remembered for this (PC, controller) pair (D-5).
    bool hasRememberedTypeForConnection(const QString& connId, const QString& slotId) const;
    std::optional<int> rememberedTypeForConnection(const QString& connId,
                                                   const QString& slotId) const;
    void rememberControllerType(const QString& connId, const QString& slotId, int type);
    void forgetRememberedTypeForConnection(const QString& connId, const QString& slotId);
    void forgetRememberedTypesForConnection(const QString& connId);

    void setSlotControllerType(const QString& slotId, int type);

    // Best-effort unauthenticated GET with ETag revalidation. Drives
    // catalogState() through Loading -> Success/Error, emitting
    // catalogStateChanged() at each transition.
    void refreshCatalogForSlot(const QString& slotId);
    void refreshCatalogForConnection(const QString& connId, bool forceRefresh = false);

    // `hostId` is the stable satellite id, which is also the connection id and
    // the catalog cache key. All three below are synchronous peeks that never
    // trigger a fetch.

    // False makes every capability row read `Pending`: an unread layer must
    // never draw a cross.
    bool hasCatalogFor(const QString& hostId) const;

    // BY VALUE: the repository hands out a copy of its cache under its own lock,
    // so a pointer into it would dangle the moment a refresh landed.
    std::optional<models::CatalogTypeDto> catalogTypeFor(const QString& hostId, int type) const;

    QHash<QString, models::CatalogHostFeatureDto> catalogHostFeatures(const QString& hostId) const;

    // The pad layer of the controller-audio fold: does this slot have a usable
    // audio route on this machine? One owner with the descriptor caps — both
    // read reducer::slotCarriesMicCapture over feedbackInputs(), so the
    // capability table and the wire can never disagree. Answers for any USB
    // pad, Direct or Standard; never for a Bluetooth one.
    bool slotCarriesMicSource(const QString& slotId) const;
    bool slotCarriesSpeakerSink(const QString& slotId) const;
    // Protocol 3: the speaker sink is the pad's 4-channel endpoint, so the
    // haptic lanes can be played rather than reduced by the host.
    bool slotCarriesHapticSink(const QString& slotId) const;

    // The touchpadMode the slot's descriptor declares, one owner with anything
    // that shows it. slotHardware covers the synthetic ids too, so a
    // Direct-claimed pad that decodes its own touch block declares it: "off"
    // makes the satellite drop every MSG_TOUCHPAD the forward path sends.
    std::uint8_t declaredTouchpadMode(const QString& slotId) const;

    // A Steam Controller slot's trackpads and the pick in force for them
    // (reducer::boundTrackpadPick): the stored pick where the model offers it,
    // else the model's default, held to what the bound type and host carry.
    input::usbparse::SteamTrackpads steamTrackpadsFor(const QString& slotId) const;
    input::usbparse::TrackpadPick trackpadPickFor(const QString& slotId) const;
    // Stores the pick, hands it to the pad's decoder and re-declares the slot.
    void setSlotTrackpadPick(const QString& slotId, const std::string& pick);

    // Whether a slot's Moonlight binding sends the pad's touches to its host:
    // the host's pick, the pad, and the arrival bindMoonlightSlot announces with
    // (moonlight::touchReachesHost). nullopt when the slot is not bound to a
    // Moonlight host; a satellite binding wins, as the rows do.
    std::optional<bool> moonlightTouchReachesHost(const QString& slotId) const;

    // The Diagnostics bench: whether the slot's pad is offered an item on the path it is on now
    // (rule 1, the router's own answer), and the runs that test it.
    bool benchOffers(const QString& slotId, reducer::BenchItem item) const;
    composer::FeedbackBenchCoordinator* bench() { return bench_.get(); }

    // The type a Moonlight binding sends, which bindMoonlightSlot declares and the
    // Diagnostics card solves for: the pick stored for the pad on that host, Auto
    // while it has none.
    int moonlightBindingType(const QString& hostUuid, const QString& slotId) const;

    // Per-slot hardware truth read from the source layer that owns the slot: the parser family
    // for a synthetic (USB-direct) id, the SDL probe for a framework id.
    using SlotHardware = SlotRouter::SlotHardware;
    SlotHardware slotHardware(const QString& slotId) const;

    // The host layer for the mic/speaker rows ONLY: the per-session probe's
    // verdict off the connection, conservative {false,false} for an unknown or
    // never-probed host. Every other feature keeps its catalog-fed host layer.
    reducer::HostAudioVerdict hostControllerAudioFor(const QString& hostId) const;

    // Holds the last good catalog as stale across a refresh, so the picker can
    // show a spinner or an error cause over the last-known types. Main thread.
    const source::CatalogState& catalogState() const { return catalogState_; }

    // The UI reads everything off this slice and re-renders on stateChanged().
    const MainUiState& state() const { return state_; }

    // pairingTarget is a one-shot trigger: the dialog reads it on stateChanged()
    // and clears it before showing the prompt.
    void clearPairingTarget();

    void start();

    // Null only if the gateway failed to construct, which never happens on
    // Linux. The lifecycle is owned here.
    source::usb::UsbGamepadManager* usbManager() { return usbManager_.get(); }

    // ── The controller database and the levels of Diagnostics ───────────────
    // The switch and the last check's bookkeeping; the database in force and what Diagnostics
    // shows about it (docs/controller-db.md section 6.7); one check on "Check now".
    source::ControllerDbPreferenceStore* controllerDbPrefs() { return &controllerDbPrefs_; }
    const arch::Observable<source::controllerdb::ControllerDbStatus>& controllerDbStatus() const {
        return controllerDbStore_->state();
    }
    controllerdb::CatalogPtr controllerCatalog() const { return controllerDbStore_->active(); }
    void checkControllerDbNow() { controllerDbCoordinator_->checkNow(); }
    // The record a slot's pad was matched to at its attach, with the expect mismatches found then.
    // Empty for an unknown slot.
    std::optional<controllerdb::AttachedIdentity> attachedIdentity(const QString& slotId) const;
    // "Capture this controller" for a Direct slot: arms its claim's capture, and what it kept so
    // far on the read loop's clock. False, and nothing, for a slot with no live claim.
    bool armDirectCapture(const QString& slotId);
    std::vector<diagnostics::CapturedReport> directCapturedReports(const QString& slotId) const;
    // A Direct slot's device as the gateway described it, and its claim's last write verdict.
    std::optional<source::usb::UsbDeviceInfo> directDeviceFor(const QString& slotId) const;
    std::optional<diagnostics::WriteVerdict> lastDirectWrite(const QString& slotId) const;
    // The answers to "Did it work?" after each pad test, this run only.
    source::PadTestOutcomeStore* padOutcomes() { return &padOutcomes_; }
    const source::MachineIdentity& machine() const { return machine_; }
    source::DiagnosticsHandoff* diagnosticsHandoff() { return diagnosticsHandoff_; }
    // The support report's second cut: each pad's lanes and the targets they go to, its voices, and
    // the catalog cached per satellite. GUI thread.
    const SlotRouter* router() const { return router_.get(); }
    const source::audio::SpeakerPlayoutEngine& speakerEngine() const { return speakerEngine_; }
    std::optional<models::CatalogDto> cachedCatalog(const QString& connectionId) const {
        return catalogRepo_.cached(connectionId);
    }

    // The Moonlight-host subsystem: discovery, pairing, sessions. Sits beside
    // the satellite wifi() pool as a sibling; the UI drives it through here.
    source::moon::MoonlightManager* moonlight() { return moonlight_; }

    // Routes a controller slot's hot-path reports to a Moonlight host instead
    // of a satellite: records the binding, joins or starts that host's shared
    // session, and points the SDL thread at the controller number it was given.
    // The reverse is unbindMoonlightSlot, which drops the pad and tears the
    // session down behind the last one. Passing an empty uuid clears the route.
    //
    // The binding is recorded even when the host is unpaired or unreachable: a
    // binding is a durable intent, and the session is attempted when the pad is
    // used rather than when the user saves.
    void bindMoonlightSlot(const QString& slotId, const QString& hostUuid);
    void unbindMoonlightSlot(const QString& slotId);
    // The Moonlight host this slot drives, or empty. The satellite equivalent
    // is ConnectionHub::bindings().
    QString moonlightBoundHostFor(const QString& slotId) const;
    // Drops a remembered Moonlight host and everything ABOVE the subsystem that
    // was keyed on it. The satellite equivalent is
    // ConnectionCoordinator::forgetConnection, and it unbinds first for the
    // same reason: the routes have to go before the session they point at.
    void forgetMoonlightHost(const QString& hostUuid);
    // Updates a remembered Moonlight host's address/port/name safely: unbinds
    // active slots (clearing SlotRouter::moonlightRoutes_) BEFORE tearing down
    // the session, updates the host record, and re-binds saved slots on success.
    QString updateMoonlightHostAddress(const QString& hostUuid, const QString& address,
                                       int httpPort, const QString& name);

    bool discoveryActive() const { return discoveryActive_; }
    void setDiscoverySurfaceActive(bool active);
    void rescanNow();
    void stopAllStreaming();
    void setInspectionActive(bool active);

  signals:
    // Emitted after any field of state() changes.
    void stateChanged();
    // Lightweight 1 Hz signal emitted when only per-slot live Hz numbers moved.
    void slotRatesChanged();
    void discoveryActiveChanged();

    // Transient one-shot: errors are events, not state.
    void errorMessage(const QString& msg);

    void catalogStateChanged();

    // Re-emit of the bridge's rawJoystickInput. `kind` is 0=axis/1=button/2=hat;
    // `value` the axis int16, 1 for a button, or an SDL_HAT_* bitmask.
    void rawJoystickInput(const QString& deviceId, int kind, int index, int value);

    // A forward-PIN submit was rejected. `reasonToken` is one of "wrongPin" /
    // "versionMismatch" / "unreachable" / "pending". Forwarded verbatim so the
    // sheet can match on its own target.
    void pairingFailed(const QString& connectionId, const QString& reasonToken);
    void raiseWindowRequested();

  private:
    // One Moonlight-bound pad's four hot-path senders, empty when it has no session to send
    // through, and where they go. bindMoonlightSlot is these two plus the bind itself.
    using MoonlightRoutes = SlotRouter::MoonlightRoutes;
    static MoonlightRoutes moonlightRoutesFor(source::moon::MoonlightSession* session,
                                              const QString& hostUuid, std::uint8_t pad);
    void installMoonlightRoutes(const QString& slotId, MoonlightRoutes routes);

    bool isStreamingActive() const;
    void evaluateDiscovery();
    void updateInputRateTimer();
    void triggerDiscoverySweep(bool force);

    void rebuild();

    // rebuild's passes, in the order it runs them. The three append* build the slot list, the
    // cross-reference fills in what a binding adds, and the two republish* push the result to the
    // input threads and the power inhibitor.
    using DirectPads = std::vector<source::usb::UsbGamepadManager::DirectPad>;
    controllerdb::PadModel pinnedModelOf(const reducer::DirectPadKey& pad) const;
    controllerdb::PadModel pinnedModelOf(int vendorId, int productId) const;
    bool directLayoutKnown(int vendorId, int productId) const;
    std::set<std::string>
    hideSdlTwinsOfClaimedPads(const DirectPads& pads,
                              const QList<input::SDLGamepadBridge::Device>& sdlDevices);
    void appendSdlSlots(const QList<input::SDLGamepadBridge::Device>& sdlDevices,
                        const std::set<std::string>& hidden,
                        const std::map<int, reducer::UsbController>& controllers,
                        QList<models::ControllerSlot>& next,
                        std::vector<reducer::PresentSlot>& presentPads);
    void appendDirectSlots(const std::map<int, reducer::UsbController>& controllers,
                           const DirectPads& pads, QList<models::ControllerSlot>& next,
                           std::vector<reducer::PresentSlot>& presentPads);
    void appendAwaitingClaimSlots(const std::map<int, reducer::UsbController>& controllers,
                                  const DirectPads& pads, QList<models::ControllerSlot>& next,
                                  std::vector<reducer::PresentSlot>& presentPads);
    void crossReferenceBindings(QList<models::ControllerSlot>& next);
    void republishRouting();
    void republishStreamingCount();
    void republishTrayMetrics();
    bool anySessionLinking() const;
    void dropMuteForDepartedSlots();
    void onHubChanged();
    void onConnectionIdMigrated(const QString& oldId, const QString& newId);
    // A connection's host grant for controller audio moved: every slot bound there re-folds its
    // descriptor, since the three audio caps are folded from the grant. Queued behind the
    // manager's signal, because the reset at teardown can land inside a rebuild and a bind
    // rebuilds.
    void onHostControllerAudioChanged(const QString& connId);
    void onBridgeDevicesChanged();
    // Puts standing Moonlight bindings back once their pads are on the slot list; queued, since a
    // bind rebuilds.
    void scheduleMoonlightReattach();
    void reattachMoonlightBindings();
    void onWifiEvent(const net::ConnectionEvent& evt);
    // Called from UsbObserver on the Qt main thread, the only FSM-mutating one.
    void onUsbNotice(const reducer::UsbController& c, reducer::UsbNotice notice);
    // Main thread only — checks active Direct claims (health, poll rates, batteries)
    // without touching /sys/class/hidraw.
    void pollUsbDirect();
    void onUsbScanReady(const std::vector<source::usb::UsbDeviceInfo>& scan);
    void updateUsbClaimsTimer();

    // The poll-rate half of pollUsbDirect: sample, translate to slot keys, prune. True when the
    // slot list has something new to render.
    bool applyUsbPollRates(const DirectPads& pads);
    void onUsbDirectChanged();
    // The read thread's battery edge, marshalled to the main thread.
    void onPadBatteryChanged(const reducer::DirectPadKey& pad, std::uint8_t level,
                             std::uint8_t status);
    // MSG_BATTERY for the Direct slots, on the SDL bridge's 30 s cadence: the
    // lower of the pad's own charge and the host battery, the host's alone
    // until the pad reports one (reducer::resolveBattery); the pad's reading
    // stays on the card.
    void heartbeatDirectBatteries();
    // Diff the SDL device list against the last-seen set and feed framework
    // up/down per VID:PID into the USB FSM, so a claim-failure or Standard pick
    // can settle on the live SDL device.
    void syncFrameworkPresence();
    // The SDL twin never leaves bridge_->devices() across a Direct
    // claim, so syncFrameworkPresence's appearance-edge diff never re-fires
    // after a Direct->Standard release. This drives the settle level-triggered
    // instead. Idempotent; invoked queued from onUsbDirectChanged so it cannot
    // re-enter the FSM mid effect-dispatch.
    void settleAwaitingFrameworkControllers();
    // Idempotent and off the hot path. Also called on device-add, so a freshly
    // attached pad with a saved profile decodes correctly from its first report.
    void pushJoystickRemapsToBridge();

    // Idempotent: invoked on every poolChanged so new connections get wired.
    void installRumbleHandlers();

    void syncInputRateDevices();
    // Emits stateChanged() only when a visible number moved, so a quiet 1 Hz
    // tick doesn't thrash the UI.
    void onInputRatesChanged(const source::SlotInputRatesMap& rates);

    // The user's Emulate override wins; absent that, the type whose catalog
    // `emulates` hint matches the pad's own USB identity; absent that, the bound
    // catalog's first offered type; absent that, Xbox. bind()/attachSlot thread
    // the result into the descriptor PUT.
    int resolveControllerType(const QString& slotId) const;

    // Looks in the shown slots first, then the SDL device list (a framework twin
    // hidden by an active claim is still enumerated), then the synthetic slot id
    // itself, which packs its own vid/pid. nullopt means nothing on this machine
    // accounts for the slot — the pad is gone.
    std::optional<std::pair<int, int>> boundPadIdentity(const QString& slotId) const;

    // The pad's last reported charge, or kBatteryLevelUnknown. A pad that has
    // never published one has nothing to declare to a Moonlight host.
    std::uint8_t slotBatteryLevel(const QString& slotId) const;

    // What a Moonlight arrival is declared from: the pad's facts, and the
    // binding's stored pick (Auto when none).
    moonlight::SourceCapabilities moonlightSourceOf(const QString& slotId) const;

    // slotHardware plus the live link state, in the shape the pure router takes.
    // The single input to BOTH the descriptor's actuator caps and the dispatch,
    // so an advertised capability and a delivered message can never disagree.
    reducer::SlotFeedbackInputs feedbackInputs(const QString& slotId) const;

    // A host's rumble for a slot, through the user's rumble switch for it
    // (reducer::rumbleTheUserAllows). Same threads as the actuators below.
    void deliverRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                       std::uint16_t durationMs);
    // Both motors to zero, for a slot whose rumble switch just went off.
    void stopMotors(const QString& slotId);
    // Send one feedback report to whatever the slot can actuate. No-ops when
    // nothing can. Called on the SatelliteClient receive thread and on the
    // Moonlight control thread, so they only touch structures with their own
    // locks (the SDL bridge's output queue, the USB manager's claim map).
    void actuateRumble(const QString& slotId, std::uint16_t strong, std::uint16_t weak,
                       std::uint16_t durationMs);
    void actuateLightbar(const QString& slotId, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    void
    actuateTriggerEffects(const QString& slotId,
                          const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& left,
                          const std::array<std::uint8_t, proto::kTriggerEffectBlockBytes>& right);
    void actuatePlayerLeds(const QString& slotId, std::uint8_t ledMask);
    // MSG_MIC_LED, routed through FeedbackRouting like every other feedback
    // kind and landed via the DS5 mute-lamp builder. Also driven locally on a
    // mute change (setSlotMicMuted); the host's writes and the local ones
    // share the FeedbackState shadow, so whichever wrote last owns the lamp.
    void actuateMicLed(const QString& slotId, std::uint8_t state);

    // ── Controller audio engines ────────────────────────────────────────────

    // Re-run the pad-to-endpoint matcher over every enumerated USB pad and
    // the live audio device lists; on a change, re-publish the bound slots'
    // descriptors (the caps fold reads the routes) and rebuild.
    void resolveAudioRoutes();
    // An endpoint came or went: a departed device's voices and captures close
    // first, then the routes re-resolve and the engines re-converge.
    void onAudioDevicesChanged();

    // Converge the capture and playout engines on what should run right now:
    // the pure eligibility rules (core/audio/AudioEnginePolicy.h) over each
    // slot's binding, toggles, route, host verdict and mute. Runs at the end
    // of every rebuild(), which every relevant change funnels into.
    void reconcileAudioEngines();

    // What one pass over the slots accumulates for the two engines, plus the two counts the
    // app-wide microphone indicator folds.
    struct AudioReconcile {
        std::vector<source::audio::MicCaptureTarget> micTargets;
        std::vector<source::audio::SpeakerVoiceTarget> speakerVoices;
        std::vector<std::string> armedMicSlotIds;
        int capturingMicSlots = 0;
    };

    // Null for a slot the engines have nothing to do with: unbound, Bluetooth, or bound to a
    // connection that has since gone.
    net::WifiConnection* audioConnectionFor(const models::ControllerSlot& s) const;
    // The connection a slot is bound to; null for an unbound slot, or one whose connection has
    // since gone.
    net::WifiConnection* boundWifiConnection(const QString& slotId) const;

    // The facts the engines' eligibility and the descriptor's caps both read, one function per
    // direction, for a slot bound to `conn`: the session, the slot's switch, the route, the
    // host's grant, and for the microphone its mute.
    audio::AudioSlotFacts micFactsFor(const QString& slotId, const net::WifiConnection& conn) const;
    audio::AudioSlotFacts speakerFactsFor(const QString& slotId,
                                          const net::WifiConnection& conn) const;
    audio::AudioSlotFacts hapticFactsFor(const QString& slotId,
                                         const net::WifiConnection& conn) const;

    // The three audio caps the hub folds at bind: audio::audioCapAdvertised over the direction's
    // facts and the engine's standing refusal at the route's endpoint. A cap is a promise the
    // host streams on alone, so each says only what this end will carry right now.
    bool micCapAdvertised(const QString& slotId) const;
    bool speakerCapAdvertised(const QString& slotId) const;
    bool hapticAudioCapAdvertised(const QString& slotId) const;

    void collectMicForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                           const audio::PadAudioRoute& route, AudioReconcile& out) const;

    void collectSpeakerForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                               const audio::PadAudioRoute& route, AudioReconcile& out) const;

    std::optional<source::audio::SpeakerVoiceTarget>
    speakerVoiceFor(const models::ControllerSlot& s, net::WifiConnection& conn,
                    const audio::PadAudioRoute& route, source::audio::PlayoutLane lane) const;

    // Re-attach a bound slot so its descriptor re-folds and re-PUTs (the hub's
    // capability fns re-run on bind). No-op for an unbound slot.
    void republishSlotCaps(const QString& slotId);
    // The same, one event-loop turn later, for a caller inside rebuild: a bind rebuilds, and a
    // rebuild inside a rebuild would publish a half-made state.
    void republishSlotCapsLater(const audio::RefusedSlots& slotIds);
    // Every claimed Steam Controller gets the pick in force for its slot: idempotent
    // atomic stores, run on the scan tick, a pick change and a type change.
    void syncTrackpadPicks();

    // The matcher's answer for the slot's USB pad (a synthetic's own vid:pid,
    // or an SDL slot's from the bridge), NONE for a Bluetooth or unknown slot.
    audio::PadAudioRoute audioRouteForSlot(const QString& slotId) const;

    // The pad's own mute button moved (queued to the main thread by the
    // observer; the edge itself is seen on the gateway read thread).
    void onPadMicMuteChanged(const reducer::DirectPadKey& pad, bool muted);

    // A Moonlight host as the flat ConnectionSummary the slot list carries, so
    // one binding vocabulary covers both destination kinds. The link is the
    // session's, never a pairing light: a Moonlight host reports no liveness.
    std::optional<models::ConnectionSummary> moonlightSummary(const QString& uuid) const;

    // Warm the catalog cache once each time a satellite link goes Live, so the
    // type picker usually resolves instantly from cache. Silent by design: it
    // never drives catalogState_, so no UI spinner flickers on reconnects.
    void prewarmCatalogs();

    // Drop a binding whose physical pad vanished — otherwise its descriptor
    // rides every session PUT and the satellite keeps re-plugging a virtual
    // controller that does not exist — and migrate one whose pad merely moved
    // between its framework and USB-direct twin ids. Called at the END of
    // rebuild(); the hub's changed() re-enters rebuild, which the in-flight
    // guard makes a no-op. A drop is announced on errorMessage: the gate acts on
    // the user's behalf, so it owes them the reason.
    void applyBindingPresence();

    // The SDL thread, each claim's read thread and each session's receive thread ask for their
    // priority through these as they start. Before every holder, which takes it at construction.
    source::DbusPriorityBus priorityBus_;
    source::PriorityRequester priority_{priorityBus_, util::runningInFlatpak()
                                                          ? source::PriorityBroker::Portal
                                                          : source::PriorityBroker::RealtimeKit};
    std::unique_ptr<net::ConnectionStore> store_;
    net::WifiConnectionManager* wifi_;
    net::ConnectionHub* hub_;
    composer::ConnectionCoordinator* connections_;
    // Declaration order: the recorder subscribes to the coordinator's rows and
    // writes into the store, so it comes after both and is destroyed first.
    source::DiagnosticsLogStore diagnosticsLog_;
    composer::DiagnosticsRecorder diagnosticsRecorder_;
    input::GamepadInputProcessor processor_;
    // What each gateway resolves a pad's model through when the pad attaches (the hidraw gateway's
    // scan, the SDL thread's attach): the database in force and the bundled copy, replaced whole
    // when the database changes. Before every gateway, so it outlives their threads.
    controllerdb::PadModelResolver padModels_;
    controllerdb::CatalogPtr padModelsActive_;
    void refreshPadModels();
    input::SDLGamepadBridge* bridge_;
    FeatureSettings* featureSettings_;
    QTimer* autoReconnectTimer_;

    // WifiConnections live until teardown, so this set is never pruned.
    QSet<QString> rumbleWiredConnections_;
    // unique_ptr so tests can swap in a fake. WakeStateController holds a raw
    // back-pointer, so the lifetime must stay tied to the AppModel.
    std::unique_ptr<source::WakeInhibitor> inhibitor_;
    // Declaration order matters: the Composer captures the Observables and the
    // Controller captures the Composer's state, so both must precede it. The
    // activity source borrows processor_, which is declared above.
    arch::Observable<int> streamingSlotCount_{0};
    source::KeepAwakePreferenceStore keepAwakeStore_;
    source::ControllerActivitySource controllerActivity_;
    arch::Observable<bool> screenPictureAwake_{false};
    composer::WakeStateComposer wakeComposer_;
    composer::WakeStateController wakeController_;
    arch::Observable<reducer::KeepAwakePreferences>::Subscription keepAwakePrefsSub_;

    // Declaration order matters: each controller captures its store's
    // Observable, and the crash controller its backend, so all must precede.
    source::OnboardingPreferenceStore onboardingStore_;
    source::ThemePreferenceStore themeStore_;
    source::CrashReportingStore crashStore_;
    composer::SentryCrashReportingBackend crashBackend_;
    composer::ThemeController themeController_;
    composer::CrashReportingController crashController_;

    // Declaration order matters: the coordinators borrow the store, the tray and
    // the notifier, and the tray composer captures the coordinator's Observable.
    // unique_ptr on the three platform edges so a headless build can hold none.
    std::unique_ptr<source::TrayIcon> tray_;
    std::unique_ptr<source::DesktopNotifier> notifier_;
    std::unique_ptr<source::BackgroundPortal> backgroundPortal_;
    std::unique_ptr<source::SleepMonitor> sleepMonitor_;
    source::BackgroundPreferenceStore backgroundStore_;
    composer::BackgroundCoordinator* backgroundCoordinator_;
    composer::SleepCoordinator* sleepCoordinator_;
    arch::Observable<int> onlinePcsCount_{0};
    arch::Observable<int> troublePcsCount_{0};
    arch::Observable<bool> scanningActive_{false};
    arch::Observable<reducer::MicIndicatorState> micIndicatorObs_{
        reducer::MicIndicatorState::Hidden};
    arch::Observable<std::string> soundAlonePcName_{std::string{}};
    composer::TrayComposer trayComposer_;
    composer::TrayController trayController_;
    arch::Observable<reducer::TrayPresentation>::Subscription backgroundStatusSub_;

    // Declaration order matters: the coordinator subscribes to the store's
    // Observable, so the store must outlive it.
    source::UpdatePreferenceStore updatePrefs_;
    update::UpdateChecker updateChecker_;

    MainUiState state_;

    // A dedicated HTTPClient for the unauthenticated catalog GET, kept off the
    // session path so a catalog fetch never perturbs a live connection.
    net::HTTPClient* catalogHttp_;
    source::SatelliteCatalogRepository catalogRepo_;
    source::ControllerTypeStore typeStore_;

    // Declaration order: the motion-preference repo must exist before the
    // MotionEnabledStore that hydrates from it.
    repository::DeadzoneRepository deadzoneRepo_;
    repository::MotionPreferenceRepository motionPrefRepo_;
    source::MotionEnabledStore motionEnabledStore_;
    // Same repo-before-store ordering rule.
    repository::RumblePreferenceRepository rumblePrefRepo_;
    source::RumbleEnabledStore rumbleEnabledStore_{&rumblePrefRepo_};
    // Same repo-before-store ordering rule. One repository per direction so the
    // two toggle lists never share a settings blob.
    repository::AudioPreferenceRepository micPrefRepo_{QStringLiteral("mic_preferences")};
    repository::AudioPreferenceRepository speakerPrefRepo_{QStringLiteral("speaker_preferences")};
    source::MicEnabledStore micEnabledStore_{&micPrefRepo_};
    source::SpeakerEnabledStore speakerEnabledStore_{&speakerPrefRepo_};
    // Both after the stores they name.
    source::SlotSwitchStores slotSwitches_{motionEnabledStore_, rumbleEnabledStore_,
                                           micEnabledStore_, speakerEnabledStore_};
    composer::RumbleSwitchController rumbleSwitchController_{
        rumbleEnabledStore_.state(), [this](const QString& slotId) { stopMotors(slotId); }};
    source::MicMuteStore micMuteStore_;
    // Derived in reconcileAudioEngines: the fold behind micIndicator() and the
    // slots toggleAllMics() acts on. Armed = every fact but mute; capturing =
    // armed and unmuted, which is the engine's own eligibility.
    reducer::MicIndicatorState micIndicator_ = reducer::MicIndicatorState::Hidden;
    std::vector<std::string> armedMicSlotIds_;
    int capturingMicSlots_ = 0;

    // Declaration order: the gateway must outlive the engines that borrow it
    // (members destroy in reverse order, so it is declared first). The gateway
    // owns SDL_INIT_AUDIO — NOT the SDL bridge, whose gamepad subsystems
    // stop/start independently.
    source::audio::SdlAudioGateway audioGateway_;
    source::audio::MicCaptureEngine micEngine_{&audioGateway_};
    source::audio::SpeakerPlayoutEngine speakerEngine_{
        &audioGateway_, {}, source::audio::PlayoutDispatch::Worker, &priority_};

    // Absent = never picked; declaredTouchpadMode sends ds4 for it.
    repository::TouchpadModeRepository touchpadModeRepo_;
    source::TouchpadModeStore touchpadModeStore_{&touchpadModeRepo_};
    // The Steam Controller slots' trackpad picks; absent = the model's default.
    repository::TrackpadPickRepository trackpadPickRepo_;
    source::TrackpadPickStore trackpadPickStore_{&trackpadPickRepo_};

    // Declaration order: the repo must precede the store that hydrates from it.
    // The StateSource carries the whole map per emit, so joystickRemapSub_ folds
    // each republish into a full re-push — rare, and off the hot path.
    source::JoystickRemapRepository joystickRemapRepo_;
    source::JoystickRemapStore joystickRemapStore_;
    arch::Observable<source::JoystickRemapMap>::Subscription joystickRemapSub_;
    // Hands every move of the Motion switch to the Moonlight manager's sessions.
    arch::Observable<source::MotionEnabledMap>::Subscription motionSwitchSub_;
    arch::Observable<source::RumbleEnabledMap>::Subscription rumbleSwitchSub_;
    arch::Observable<source::TrackpadPickMap>::Subscription trackpadPickSub_;
    // Device ids whose persisted deadzone profile was already pushed, so
    // onBridgeDevicesChanged pushes once per attach rather than per tick.
    QSet<QString> deadzonePushedDevices_;
    // Standing bindings already asked for since their pad appeared; the pad leaving arms them
    // again.
    QSet<QString> moonlightReattachTried_;
    arch::Observable<composer::CatalogSnapshot> catalogSnapshot_;
    composer::CatalogComposer catalogComposer_;
    // A plain member rather than an Observable because CatalogDto has no
    // operator==. Read by the QML facade on catalogStateChanged().
    source::CatalogState catalogState_;

    // Declaration order: the gateway and store must precede the manager that
    // borrows them.
    //
    // A synthetic USB-direct device publishes decoded reports into the SAME
    // processor_ as the SDL path, keyed by its model id string, so it binds and
    // routes through the existing hub machinery. Its SDL twin is suppressed so
    // the pad streams via exactly one path.
    class UsbObserver : public source::usb::UsbDirectObserver {
      public:
        explicit UsbObserver(AppModel* owner) : owner_(owner) {}
        // One "FSM state moved" signal covers every transition, including
        // held-synthetic phase changes the granular callbacks miss.
        void controllersChanged() override { owner_->onUsbDirectChanged(); }

        // The transient "what just happened" notice. The persistent error state
        // already reaches the slot card via the controllers() snapshot.
        void notice(const reducer::UsbController& c, reducer::UsbNotice n) override {
            owner_->onUsbNotice(c, n);
        }

        // Fires on the GATEWAY READ THREAD (as does padBatteryChanged); pushed
        // into lock-free MPSC rings polled on the GUI timer so nice -10
        // UsbReader never calls QMetaObject::invokeMethod or allocates.
        void padMicMuteChanged(const reducer::DirectPadKey& pad, bool muted) override {
            owner_->enqueuePadMicMute(pad, muted);
        }

        void padBatteryChanged(const reducer::DirectPadKey& pad, std::uint8_t level,
                               std::uint8_t status) override {
            owner_->enqueuePadBattery(pad, level, status);
        }

      private:
        AppModel* owner_;
    };

    struct PendingUsbMicMute {
        reducer::DirectPadKey pad{};
        bool muted = false;
    };
    struct PendingUsbBattery {
        reducer::DirectPadKey pad{};
        std::uint8_t level = 0U;
        std::uint8_t status = 0U;
    };

    void enqueuePadMicMute(const reducer::DirectPadKey& pad, bool muted) noexcept {
        static_cast<void>(pendingUsbMicMutes_.push([&](PendingUsbMicMute& dst) {
            dst.pad = pad;
            dst.muted = muted;
        }));
    }

    void enqueuePadBattery(const reducer::DirectPadKey& pad, std::uint8_t level,
                           std::uint8_t status) noexcept {
        static_cast<void>(pendingUsbBatteries_.push([&](PendingUsbBattery& dst) {
            dst.pad = pad;
            dst.level = level;
            dst.status = status;
        }));
    }

    void drainUsbReaderEvents();

    source::UsbPathPreferenceRepository usbPathRepo_;
    source::UsbPathPreferenceStore usbPathStore_;
    std::unique_ptr<source::usb::HidrawGateway> usbGateway_;
    UsbObserver usbObserver_;
    std::unique_ptr<source::usb::UsbGamepadManager> usbManager_;
    QTimer* usbScanTimer_;
    QTimer* usbEventsTimer_;
    thread::MpscQueue<PendingUsbMicMute, 32> pendingUsbMicMutes_;
    thread::MpscQueue<PendingUsbBattery, 64> pendingUsbBatteries_;
    reducer::PollRateSampler usbPollSampler_;
    // Keyed by the Direct pad's slot id (reducer::directSlotId). Main-thread-only.
    // A pad that leaves the slot list is pruned so a reused id can't show a
    // stale rate.
    QHash<QString, int> usbPollRateHz_;
    // A Direct-claimed pad's own charge, decoded from its IN report and
    // mirrored up on change; the synthetic slot's card reads it. Same key,
    // same thread, same pruning as usbPollRateHz_.
    QHash<QString, reducer::BatterySample> usbPadBattery_;
    // When each Direct slot's MSG_BATTERY heartbeat last went out (the SDL
    // bridge keeps its own clock for its devices). Main-thread-only.
    QHash<QString, std::chrono::steady_clock::time_point> usbBatterySentAt_;
    // The VID:PIDs seen on the last syncFrameworkPresence pass, so the next can
    // emit FrameworkUp/Down deltas to the FSM. Main-thread-only.
    QSet<int> lastFrameworkVpKeys_;

    // Satellite ids already catalog-warmed for their current Live stretch;
    // reducer::catalogPrewarmTargets re-arms an id when its link leaves Live.
    // Main-thread-only.
    std::set<std::string> prewarmedCatalogs_;

    // The presence oracle both the binding-presence gate and the emulation-type
    // seed read. Refilled at the top of every rebuild(), so it is never staler
    // than state_.slotList. Main-thread-only.
    std::vector<reducer::PresentSlot> presentPads_;
    // Re-entrancy guard: hub_->bind/unbind emit changed(), which lands back in
    // rebuild(). The nested pass rebuilds state normally but skips the gate, so
    // the actions are applied exactly once.
    bool bindingPresenceInFlight_ = false;

    // Built in the ctor body because its CounterSource borrows processor_. The
    // liveRatesBySlot_ cache survives slot-list rebuilds, so a rebuild triggered
    // by an unrelated change keeps the last measured numbers.
    std::unique_ptr<source::InputRateStore> inputRateStore_;
    arch::Observable<source::SlotInputRatesMap>::Subscription inputRatesSub_;
    QTimer* inputRateTimer_;
    // Carries the SDL/HID stream rates only; directPollHz is filled separately
    // from usbPollRateHz_ at rebuild(). Main-thread-only.
    QHash<QString, models::SlotLiveRates> liveRatesBySlot_;

    // The Moonlight-host subsystem, parented to this.
    source::moon::MoonlightManager* moonlight_;

    // Every report and every feedback message, routed from the table republishRouting() hands
    // it. Made in the constructor once the USB manager exists.
    std::unique_ptr<SlotRouter> router_;

    // The controller database (docs/controller-db.md section 6). The store and the gateway are
    // made in the constructor body; the coordinator is deleted first in the destructor, because it
    // talks to both and holds a subscription to the preference store.
    source::ControllerDbPreferenceStore controllerDbPrefs_;
    source::DishNotifications notifications_;
    source::StreamQuickSettingsStore quickSettingsStore_;
    source::nav::GamepadNavBridge gamepadNav_;
    source::connection::ParallelHostProbe* parallelProbe_ = nullptr;
    std::unique_ptr<composer::MultiStreamController> multiStream_;
    arch::Observable<bool>::Subscription screenPictureAwakeSub_;
    arch::Observable<std::string>::Subscription soundAlonePcNameSub_;
    std::unique_ptr<source::controllerdb::ControllerDbStore> controllerDbStore_;
    std::unique_ptr<source::controllerdb::HttpControllerDbGateway> controllerDbGateway_;
    composer::ControllerDbCoordinator* controllerDbCoordinator_ = nullptr;
    arch::Observable<source::controllerdb::ControllerDbStatus>::Subscription controllerDbSub_;
    // Refreshed at every rebuild: a pad keeps what it was matched to until it leaves.
    controllerdb::AttachedIdentities attachedIdentities_;
    void refreshAttachedIdentities();
    source::PadTestOutcomeStore padOutcomes_;
    source::MachineIdentity machine_;
    source::DiagnosticsHandoff* diagnosticsHandoff_ = nullptr;
    // The Diagnostics bench drives pads through router_ and the audio gateway and records into
    // padOutcomes_; made once the router exists, and let go first in the destructor, the clock
    // before the bench so no step falls due on a bench that is gone, and the bench before the
    // rest so a test still running gives its pad back while everything it writes through is
    // still there.
    std::unique_ptr<composer::QtBenchClock> benchClock_;
    std::unique_ptr<composer::FeedbackBenchCoordinator> bench_;

    QTimer* foregroundDiscoveryTimer_ = nullptr;
    arch::Observable<bool>::Subscription windowVisibleSub_;
    arch::Observable<int>::Subscription streamingDiscoverySub_;
    bool appStarted_ = false;
    bool sleeping_ = false;
    bool onDiscoverySurface_ = false;
    bool discoveryActive_ = false;
    bool inspectionActive_ = false;
    bool usbDepartureConfirmPending_ = false;
    QString lastCatalogSatId_;
};

} // namespace dish
