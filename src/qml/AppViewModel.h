// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The single QML-facing adapter over dish::AppModel: it derives nothing, it
// only maps stores and composers onto Q_PROPERTY + role models. It lives in
// dish_core so the mapping helpers stay testable without the Quick stack, and
// the QmlEntryPoint registers it as the `App` singleton, outliving the engine.

#pragma once

#include "Models/Models.h"
#include "architecture/Observable.h"
#include "composer/WakeStateComposer.h"
#include "repository/MoonlightHostRepository.h"
#include "core/input/StickHealth.h"
#include "core/reducer/ApplyBindingMachine.h"
#include "core/reducer/DeepLink.h"
#include "core/reducer/DiagnosticsLog.h"
#include "core/reducer/ReversePairing.h"
#include "core/reducer/SlotIdentity.h"
#include "core/reducer/UpdateMachine.h"
#include "qml/AppLibraryModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/PlayUiController.h"
#include "qml/SlotListModel.h"
#include "source/input/LinuxPointerLock.h"
#include "composer/ConnectionsComposer.h"
#include "core/diagnostics/DiagnosticsBundle.h"
#include "composer/HostSnapshotCollector.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "source/http/ConnectionSnapshotGateway.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/ControllerDbPreferenceStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/PadTestOutcomeStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/UiPreferenceStore.h"
#include "source/store/UpdatePreferenceStore.h"

#include <QDateTime>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

class QTimer;
class QWindow;

namespace dish {
class AppModel;
struct MainUiState;
} // namespace dish

namespace dish::net {
class WifiConnection;
} // namespace dish::net

namespace dish::source::moon {
struct MoonlightRow;
} // namespace dish::source::moon

namespace dish::qml {

class AppViewModel : public QObject {
    Q_OBJECT

    // ── Dashboard header ─────────────────────────────────────────────────────
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY stateChanged)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY stateChanged)
    Q_PROPERTY(int connectionCount READ connectionCount NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)

    // ── Live telemetry footer, sampled ~1 Hz off the processor ───────────────
    Q_PROPERTY(int eventsPerSec READ eventsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(int sendsPerSec READ sendsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong totalSent READ totalSent NOTIFY telemetryChanged)
    Q_PROPERTY(bool telemetryActive READ telemetryActive WRITE setTelemetryActive NOTIFY
                   telemetryActiveChanged)

    // ── Pairing one-shot ─────────────────────────────────────────────────────
    Q_PROPERTY(bool pairingActive READ pairingActive NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerName READ pairingServerName NOTIFY stateChanged)
    // The parked target's stable id, so the sheet can drive both pairing paths
    // for a satellite that demanded pairing mid-connect, not only clicked rows.
    Q_PROPERTY(QString pairingServerId READ pairingServerId NOTIFY stateChanged)

    // ── Collections the pages iterate ────────────────────────────────────────
    // Owned children with pointers stable for the app lifetime, so QML binds
    // once. Not named `slots`: moc strips that token as the Q_SLOTS keyword.
    Q_PROPERTY(dish::qml::SlotListModel* slotModel READ slotModel CONSTANT)
    Q_PROPERTY(dish::qml::SlotListModel* bindingModel READ bindingModel CONSTANT)
    Q_PROPERTY(dish::qml::ConnectionListModel* connectionModel READ connectionModel CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryModel* appLibraryModel READ appLibraryModel CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryModel* appLaunchersModel READ appLaunchersModel CONSTANT)

    // ── Settings: appearance + diagnostics ───────────────────────────────────
    // themeMode 0=Light 1=Dark 2=System, the SettingsPage chip order.
    Q_PROPERTY(int themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)
    Q_PROPERTY(bool crashReportingEnabled READ crashReportingEnabled WRITE setCrashReportingEnabled
                   NOTIFY crashReportingChanged)
    // True when the last run left a backtrace on disk. Drives the whole report
    // card: no crash, no card, so the UI is silent in the ordinary case.
    Q_PROPERTY(bool hasCrashReport READ hasCrashReport NOTIFY crashReportChanged)
    // A Flatpak keeps the udev rule inside the sandbox, so the copy names a different path there.
    Q_PROPERTY(bool runningInFlatpak READ runningInFlatpak CONSTANT)

    // ── Settings: window ──────────────────────────────────────────────────────
    Q_PROPERTY(bool runInBackground READ runInBackground WRITE setRunInBackground NOTIFY
                   runInBackgroundChanged)
    Q_PROPERTY(bool startAtLogin READ startAtLogin WRITE setStartAtLogin NOTIFY startAtLoginChanged)
    // False means no StatusNotifier host is there to draw the item, so the
    // preference above cannot take effect and the row says so.
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool trayWatcherPresent READ trayWatcherPresent NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool startInBackground READ startInBackground CONSTANT)
    Q_PROPERTY(int windowWidth READ windowWidth CONSTANT)
    Q_PROPERTY(int windowHeight READ windowHeight CONSTANT)
    Q_PROPERTY(bool windowMaximized READ windowMaximized CONSTANT)

    // ── About ─────────────────────────────────────────────────────────────────
    // CMake project VERSION, threaded in as DISH_VERSION.
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(int protocolVersion READ protocolVersion CONSTANT)
    Q_PROPERTY(bool udevRuleInstalled READ hasUdevRuleInstalled NOTIFY udevRuleInstalledChanged)

    // ── Settings: device & scale (D-72, D-65) ────────────────────────────────
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(QString defaultDeviceName READ defaultDeviceName CONSTANT)
    // 0.0 = follow desktop text scale, else 1.0..2.25.
    Q_PROPERTY(qreal uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)

    // ── Connections discovery ────────────────────────────────────────────────
    Q_PROPERTY(QVariantList discoveredServers READ discoveredServers NOTIFY discoveredChanged)
    Q_PROPERTY(bool scanning READ isScanning NOTIFY scanningChanged)
    Q_PROPERTY(bool discoveryActive READ discoveryActive NOTIFY discoveryActiveChanged)
    Q_PROPERTY(
        bool customConnectionBusy READ customConnectionBusy NOTIFY customConnectionStateChanged)
    Q_PROPERTY(QString customConnectionError READ customConnectionError NOTIFY
                   customConnectionStateChanged)
    Q_PROPERTY(bool editAddressBusy READ editAddressBusy NOTIFY editAddressStateChanged)
    Q_PROPERTY(QString editAddressError READ editAddressError NOTIFY editAddressStateChanged)

    // ── Moonlight hosts (Sunshine / Apollo / Wolf) ───────────────────────────
    // A sibling of the satellite pool: each entry has uuid, name, address,
    // paired, discovered, link ("idle"|"linking"|"live"|"failed"), the richer
    // phase token the row chip reads, the trust word
    // ("paired"|"remembered"|"notPaired"), how many controllers ride it, and
    // the app the session settled on.
    //
    // TRUST IS NOT LIVENESS. A Moonlight host never reports a connection state,
    // so nothing here may be drawn as a pulsing dot: the words are what the
    // client remembers and what the last client-initiated probe confirmed.
    Q_PROPERTY(QVariantList moonlightHosts READ moonlightHosts NOTIFY moonlightChanged)
    Q_PROPERTY(bool moonlightScanning READ moonlightScanning NOTIFY moonlightScanningChanged)
    Q_PROPERTY(bool moonlightPairingActive READ moonlightPairingActive NOTIFY moonlightChanged)
    // The 4-digit PIN the user must type into the host's UI while pairing.
    Q_PROPERTY(QString moonlightPairingPin READ moonlightPairingPin NOTIFY moonlightChanged)
    Q_PROPERTY(QString moonlightPairingHost READ moonlightPairingHost NOTIFY moonlightChanged)
    // The Auto sentinel, so the picker cannot fork the value the wire and the
    // store agree on. 0xFF, and deliberately not 0: 0 is the wire's
    // CONTROLLER_TYPE_UNKNOWN, which is a different promise.
    Q_PROPERTY(int moonlightAutoType READ moonlightAutoType CONSTANT)

    // ── Reverse (host-initiated) pairing ─────────────────────────────────────
    // Phase is "idle" | "awaiting" | "approved" | "declined" | "timedout" |
    // "windowclosed" | "ratelimited" | "identitychanged" | "versionmismatch"
    // (qml/AppSettingsMaps: reversePairingPhaseToken).
    Q_PROPERTY(QString reversePairingPhase READ reversePairingPhase NOTIFY reversePairingChanged)
    Q_PROPERTY(QString reversePairingPin READ reversePairingPin NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerName READ reversePairingServerName NOTIFY reversePairingChanged)
    Q_PROPERTY(
        QString reversePairingServerId READ reversePairingServerId NOTIFY reversePairingChanged)
    Q_PROPERTY(
        int reversePairingRemainingSec READ reversePairingRemainingSec NOTIFY reversePairingChanged)
    Q_PROPERTY(int reversePairingRetryAfterSec READ reversePairingRetryAfterSec NOTIFY
                   reversePairingChanged)
    // How many digits the satellite's own PIN has, the one typed into the sheet.
    Q_PROPERTY(int satellitePinDigits READ satellitePinDigits CONSTANT)

    // ── Emulate picker catalog lifecycle (AsyncState<CatalogDto>) ─────────────
    // emulateLoading is the in-flight GET with nothing cached yet; once content
    // exists a revalidate shows the stale rows instead of a blank spinner.
    Q_PROPERTY(bool emulateLoading READ emulateLoading NOTIFY emulateStateChanged)
    Q_PROPERTY(QString emulateError READ emulateError NOTIFY emulateStateChanged)
    Q_PROPERTY(bool emulateStale READ emulateStale NOTIFY emulateStateChanged)

    // ── First-run onboarding ─────────────────────────────────────────────────
    Q_PROPERTY(bool onboardingNeeded READ onboardingNeeded NOTIFY onboardingNeededChanged)

    // ── Donate ───────────────────────────────────────────────────────────────
    Q_PROPERTY(QString donateSponsorsUrl READ donateSponsorsUrl CONSTANT)
    Q_PROPERTY(QString donateKofiUrl READ donateKofiUrl CONSTANT)
    Q_PROPERTY(QString donateBmacUrl READ donateBmacUrl CONSTANT)

    // ── Shell header + rail ──────────────────────────────────────────────────
    // Counts only: the header sub-lines are assembled in QML so their words stay
    // in the qsTr catalogues.
    Q_PROPERTY(int slotCount READ slotCount NOTIFY stateChanged)
    // The pad the setup wizard adopts when nothing seeded it; empty with no pads.
    Q_PROPERTY(QString defaultPadSlotId READ defaultPadSlotId NOTIFY stateChanged)
    // Preferred unbound connected bindable pad for "+ Bind a controller" on PcDetailPage.
    Q_PROPERTY(QString defaultUnboundPadSlotId READ defaultUnboundPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(int boundSlotCount READ boundSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int unboundBindableSlotCount READ unboundBindableSlotCount NOTIFY stateChanged)
    // The same confirmed streams the wake controller inhibits the display on.
    Q_PROPERTY(int streamingSlotCount READ streamingSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int readyPcCount READ readyPcCount NOTIFY readyPcsChanged)
    Q_PROPERTY(QString firstReadyPcName READ firstReadyPcName NOTIFY readyPcsChanged)
    Q_PROPERTY(QString firstOnlineName READ firstOnlineName NOTIFY stateChanged)
    Q_PROPERTY(int foundCount READ foundCount NOTIFY discoveredChanged)
    // How far the hold currently reaches: "off" | "system" | "display".
    Q_PROPERTY(QString keepAwakeReach READ keepAwakeReach NOTIFY stateChanged)
    // Whether the hold also keeps a closed lid from suspending the machine.
    Q_PROPERTY(bool keepAwakeLid READ keepAwakeLid NOTIFY stateChanged)
    // The app-wide microphone chip: "hidden" | "live" | "muted", folded over
    // every bound slot (core/reducer/MicIndicatorState.h).
    Q_PROPERTY(QString micIndicator READ micIndicator NOTIFY stateChanged)
    Q_PROPERTY(
        bool railCollapsed READ railCollapsed WRITE setRailCollapsed NOTIFY railCollapsedChanged)
    Q_PROPERTY(bool lightbarFollowGame READ lightbarFollowGame WRITE setLightbarFollowGame NOTIFY
                   lightbarChanged)
    Q_PROPERTY(bool globalMotionEnabled READ globalMotionEnabled WRITE setGlobalMotionEnabled NOTIFY
                   globalFeaturesChanged)
    Q_PROPERTY(bool globalRumbleEnabled READ globalRumbleEnabled WRITE setGlobalRumbleEnabled NOTIFY
                   globalFeaturesChanged)
    Q_PROPERTY(bool globalTouchpadEnabled READ globalTouchpadEnabled WRITE setGlobalTouchpadEnabled
                   NOTIFY globalFeaturesChanged)

    // ── Settings: keep awake ─────────────────────────────────────────────────
    // 0 Off, 1 While a controller is active, 2 While connected — the
    // SettingsPage option order.
    Q_PROPERTY(
        int keepAwakeMode READ keepAwakeMode WRITE setKeepAwakeMode NOTIFY keepAwakePrefsChanged)
    // Minutes of stillness before mode 1 lets go. Clamped 1..180 by the store.
    Q_PROPERTY(int keepAwakeTimeoutMinutes READ keepAwakeTimeoutMinutes WRITE
                   setKeepAwakeTimeoutMinutes NOTIFY keepAwakePrefsChanged)
    // Whether the hold covers the screen as well as the machine.
    Q_PROPERTY(bool keepDisplayAwake READ keepDisplayAwake WRITE setKeepDisplayAwake NOTIFY
                   keepAwakePrefsChanged)
    // Whether the hold keeps the machine running with the lid closed.
    Q_PROPERTY(bool keepAwakeWithLidClosed READ keepAwakeWithLidClosed WRITE
                   setKeepAwakeWithLidClosed NOTIFY keepAwakePrefsChanged)

    // ── Bluetooth radio ──────────────────────────────────────────────────────
    // Two facts, not one: an absent adapter and a switched-off radio need
    // different copy, and only the second has an action.
    Q_PROPERTY(bool bluetoothPresent READ bluetoothPresent NOTIFY bluetoothChanged)
    Q_PROPERTY(bool bluetoothEnabled READ bluetoothEnabled NOTIFY bluetoothChanged)

    // ── Apply sequencer ──────────────────────────────────────────────────────
    // The Connection step can sit for seconds while the kernel hands the device over,
    // which is why it is a step with an elapsed clock and an escape.
    Q_PROPERTY(bool applyInFlight READ applyInFlight NOTIFY applyChanged)
    // "pending" | "active" | "done" | "failed" | "skipped".
    Q_PROPERTY(QString applyConnectionState READ applyConnectionState NOTIFY applyChanged)
    Q_PROPERTY(QString applyDestinationState READ applyDestinationState NOTIFY applyChanged)
    // Milliseconds on the current step.
    Q_PROPERTY(int applyElapsedMs READ applyElapsedMs NOTIFY applyChanged)
    // True throughout any in-flight apply phase (Connection or Binding, D-84.1).
    Q_PROPERTY(bool applyCancellable READ applyCancellable NOTIFY applyChanged)

    // ── Auto-updater ─────────────────────────────────────────────────────────
    // Tokens only, never sentences: every word the user reads is composed in
    // QML so it stays in the qsTr catalogues.
    // "disabled"|"idle"|"checking"|"upToDate"|"available"|"failed".
    Q_PROPERTY(QString updatePhase READ updatePhase NOTIFY updateChanged)
    // The target version, "" when there is nothing to offer.
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    // ""|"offline"|"http"|"manifestInvalid". Empty in every phase but failed.
    Q_PROPERTY(QString updateErrorToken READ updateErrorToken NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotesUrl READ updateNotesUrl NOTIFY updateChanged)
    // The running build is below the manifest's minimumSupportedVersion.
    Q_PROPERTY(bool updateRequired READ updateRequired NOTIFY updateChanged)
    // Invalid means never checked.
    Q_PROPERTY(QDateTime updateLastCheck READ updateLastCheck NOTIFY updateChanged)
    Q_PROPERTY(bool updateChecksEnabled READ updateChecksEnabled WRITE setUpdateChecksEnabled NOTIFY
                   updatePrefsChanged)

    // ── Controller database (docs/controller-db.md section 6) ────────────────
    // "Check for controller updates automatically", default on.
    Q_PROPERTY(bool controllerDbChecksEnabled READ controllerDbChecksEnabled WRITE
                   setControllerDbChecksEnabled NOTIFY controllerDbChanged)
    // qml/DiagnosticsMaps.h's controllerDbRow.
    Q_PROPERTY(QVariantMap controllerDb READ controllerDb NOTIFY controllerDbChanged)
    // The machine as the diagnostics bundle names it: "AYN Thor", "Ubuntu 24.04.1 LTS
    // (6.8.0-45-generic)".
    Q_PROPERTY(QString machineModel READ machineModel CONSTANT)
    Q_PROPERTY(QString osVersion READ osVersion CONSTANT)
    // "Report a problem" (docs/diagnostics-bundle.md, "Second cut"): true once every live
    // Satellite has answered the snapshot request prepareReport sent, or let it time out.
    Q_PROPERTY(bool reportReady READ reportReady NOTIFY reportReadyChanged)
    // "Capture this controller" (docs/diagnostics-bundle.md, Capture): { slotId, state }, state one
    // of `idle`, `capturing`, `captured`, `failed`, for the pad last asked for.
    Q_PROPERTY(QVariantMap controllerCapture READ controllerCapture NOTIFY controllerCaptureChanged)

    // ── Diagnostics: the input inspector ─────────────────────────────────────
    // Republished at the poll rate while an inspection is armed; the shapes are
    // qml/DiagnosticsMaps.h's inputSnapshotRow and stickTestRow.
    Q_PROPERTY(QVariantMap inputSnapshot READ inputSnapshot NOTIFY inputSnapshotChanged)
    Q_PROPERTY(QVariantMap stickTest READ stickTest NOTIFY stickTestChanged)

    // ── Protocol 6-8: Play cards, Cast, Multi-Stream & Play surface ──────────
    Q_PROPERTY(dish::qml::PlayUiController* play READ playController CONSTANT)
    Q_PROPERTY(QVariantList playCards READ playCards NOTIFY screenStateChanged)
    Q_PROPERTY(QVariantList activeCastSessions READ activeCastSessions NOTIFY screenStateChanged)
    Q_PROPERTY(bool playSurfaceOpen READ playSurfaceOpen NOTIFY screenStateChanged)
    Q_PROPERTY(bool hasActiveScreenOrSound READ hasActiveScreenOrSound NOTIFY screenStateChanged)
    Q_PROPERTY(bool pointerLocked READ pointerLocked NOTIFY pointerLockedChanged)
    Q_PROPERTY(
        QString playSurfaceConnectionId READ playSurfaceConnectionId NOTIFY screenStateChanged)
    Q_PROPERTY(QString playSurfaceTitle READ playSurfaceTitle NOTIFY screenStateChanged)
    Q_PROPERTY(QString playSurfaceStatus READ playSurfaceStatus NOTIFY screenStateChanged)
    Q_PROPERTY(QString playSurfaceStats READ playSurfaceStats NOTIFY screenStatsChanged)
    Q_PROPERTY(QVariantMap playWindowState READ playWindowState NOTIFY screenStateChanged)
    Q_PROPERTY(QVariantMap playTelemetryState READ playTelemetryState NOTIFY screenStatsChanged)
    Q_PROPERTY(bool playTelemetryHudEnabled READ playTelemetryHudEnabled WRITE
                   setPlayTelemetryHudEnabled NOTIFY playTelemetryHudEnabledChanged)
    Q_PROPERTY(QString playTelemetryHudMode READ playTelemetryHudMode WRITE setPlayTelemetryHudMode
                   NOTIFY playTelemetryHudModeChanged)
    Q_PROPERTY(QString playInputMode READ playInputMode NOTIFY screenStateChanged)
    Q_PROPERTY(bool clipboardSyncEnabled READ clipboardSyncEnabled WRITE setClipboardSyncEnabled
                   NOTIFY clipboardSyncChanged)
    Q_PROPERTY(
        QVariantMap streamQuickSettings READ streamQuickSettings NOTIFY streamQuickSettingsChanged)
    Q_PROPERTY(QVariantMap globalStreamSettings READ globalStreamSettings NOTIFY
                   streamQuickSettingsChanged)
    Q_PROPERTY(
        QVariantMap liveStreamSettings READ liveStreamSettings NOTIFY streamQuickSettingsChanged)
    Q_PROPERTY(QString resolvedAutoDisplaySummary READ resolvedAutoDisplaySummary NOTIFY
                   displayCapabilitiesChanged)
    Q_PROPERTY(
        QVariantMap displayCapabilities READ displayCapabilities NOTIFY displayCapabilitiesChanged)
    Q_PROPERTY(int playWindowWidth READ playWindowWidth CONSTANT)
    Q_PROPERTY(int playWindowHeight READ playWindowHeight CONSTANT)

    // ── D-100 SteamOS / Gamescope Handheld Form Factor ───────────────────────
    Q_PROPERTY(bool handheldMode READ handheldMode NOTIFY handheldModeChanged)
    Q_PROPERTY(bool insideGamescope READ insideGamescope NOTIFY handheldModeChanged)
    Q_PROPERTY(bool singleWindowPlay READ singleWindowPlay NOTIFY handheldModeChanged)
    Q_PROPERTY(QString layoutMode READ layoutMode WRITE setLayoutMode NOTIFY handheldModeChanged)
    Q_PROPERTY(
        QString activeGamepadFamily READ activeGamepadFamily NOTIFY activeGamepadFamilyChanged)
    Q_PROPERTY(bool steamInstalledLocally READ steamInstalledLocally CONSTANT)

  public:
    explicit AppViewModel(dish::AppModel* model, QObject* parent = nullptr);

    QString statusText() const { return statusText_; }
    QString summaryText() const { return summaryText_; }
    int onlineCount() const { return onlineCount_; }
    int connectionCount() const { return connectionCount_; }
    bool busy() const { return busy_; }

    int eventsPerSec() const { return eventsPerSec_; }
    int sendsPerSec() const { return sendsPerSec_; }
    qulonglong totalSent() const { return totalSent_; }

    bool pairingActive() const { return pairingActive_; }
    QString pairingServerName() const { return pairingServerName_; }
    QString pairingServerId() const { return pairingServerId_; }

    SlotListModel* slotModel() { return &slotModel_; }
    SlotListModel* bindingModel() { return &bindingModel_; }
    ConnectionListModel* connectionModel() { return &connectionModel_; }
    AppLibraryModel* appLibraryModel() { return &appLibraryModel_; }
    AppLibraryModel* appLaunchersModel() { return &appLaunchersModel_; }

    int themeMode() const;
    // Q_INVOKABLE as well as the property WRITE: QML can only assign a WRITE
    // accessor, and the pages call these as functions.
    Q_INVOKABLE void setThemeMode(int mode);
    bool crashReportingEnabled() const;
    bool hasCrashReport() const;
    Q_INVOKABLE void setCrashReportingEnabled(bool enabled);

    // ── Crash report ─────────────────────────────────────────────────────────
    // The redacted text, exactly as it would be sent. Shown before any send so
    // the user approves what leaves the machine rather than trusting a promise.
    Q_INVOKABLE QString crashReportText() const;
    // Puts that same text on the clipboard.
    Q_INVOKABLE void copyCrashReport() const;
    // Opens a prefilled GitHub issue in the browser. Nothing is uploaded by Dish
    // itself: the browser is the transport and the user is the one who submits.
    Q_INVOKABLE void openCrashIssue() const;
    // Deletes the log, which is what makes the card go away.
    Q_INVOKABLE void discardCrashReport();
    bool runInBackground() const;
    Q_INVOKABLE void setRunInBackground(bool enabled);
    bool startAtLogin() const;
    Q_INVOKABLE void setStartAtLogin(bool enabled);
    bool trayAvailable() const;
    bool trayWatcherPresent() const;
    bool startInBackground() const { return startInBackground_; }
    int windowWidth() const { return uiPrefs_.windowWidth(); }
    int windowHeight() const { return uiPrefs_.windowHeight(); }
    bool windowMaximized() const { return uiPrefs_.windowMaximized(); }
    Q_INVOKABLE void saveWindowGeometry(int width, int height, bool maximized);
    Q_INVOKABLE void activateWindow(QObject* windowObj, const QString& activationToken = QString());
    Q_INVOKABLE void preparePlayWindowFormat(QObject* windowObj, bool hdrRequested);
    Q_INVOKABLE void setActivePlayWindow(QObject* windowObj);
    Q_INVOKABLE QVariantMap takeInitialDeepLink();
    void setStartInBackground(bool startInBackground) { startInBackground_ = startInBackground; }
    void setInitialDeepLink(const reducer::DeepLink& link);
    void dispatchActivate(const QString& activationToken);
    void dispatchDeepLinkUri(const QString& uri, const QString& activationToken);
    void dispatchDesktopAction(const QString& actionName, const QString& activationToken);
    // True when the shell should hide the window instead of quitting. Not a
    // query: this is what spends the one-time "still running" notice.
    Q_INVOKABLE bool requestWindowClose();
    Q_INVOKABLE void setWindowVisible(bool visible);
    bool telemetryActive() const { return telemetryActive_; }
    Q_INVOKABLE void setTelemetryActive(bool active);
    QString appVersion() const;
    int protocolVersion() const { return proto::kProtocolVersion; }
    bool hasUdevRuleInstalled() const;
    QString deviceName() const;
    QString defaultDeviceName() const;
    Q_INVOKABLE void setDeviceName(const QString& name);
    qreal uiScale() const;
    Q_INVOKABLE void setUiScale(qreal scale);
    bool onboardingNeeded() const;
    QString reversePairingPhase() const;
    QString reversePairingPin() const;
    QString reversePairingServerName() const;
    QString reversePairingServerId() const;
    int reversePairingRemainingSec() const;
    int reversePairingRetryAfterSec() const;
    int satellitePinDigits() const { return reducer::kSatellitePinDigits; }
    QString donateSponsorsUrl() const;
    QString donateKofiUrl() const;
    QString donateBmacUrl() const;

    int slotCount() const { return slotCount_; }
    QString defaultPadSlotId() const { return defaultPadSlotId_; }
    QString defaultUnboundPadSlotId() const { return defaultUnboundPadSlotId_; }
    int boundSlotCount() const { return boundSlotCount_; }
    int unboundBindableSlotCount() const { return unboundBindableSlotCount_; }
    int streamingSlotCount() const { return streamingSlotCount_; }
    int readyPcCount() const { return readyPcCount_; }
    QString firstReadyPcName() const { return firstReadyPcName_; }
    QString firstOnlineName() const { return firstOnlineName_; }
    int foundCount() const;
    QString keepAwakeReach() const { return keepAwakeReach_; }
    bool keepAwakeLid() const { return keepAwakeLid_; }
    bool railCollapsed() const;
    Q_INVOKABLE void setRailCollapsed(bool collapsed);
    bool lightbarFollowGame() const;
    Q_INVOKABLE void setLightbarFollowGame(bool followGame);
    bool globalMotionEnabled() const;
    Q_INVOKABLE void setGlobalMotionEnabled(bool enabled);
    bool globalRumbleEnabled() const;
    Q_INVOKABLE void setGlobalRumbleEnabled(bool enabled);
    bool globalTouchpadEnabled() const;
    Q_INVOKABLE void setGlobalTouchpadEnabled(bool enabled);

    int keepAwakeMode() const;
    Q_INVOKABLE void setKeepAwakeMode(int mode);
    int keepAwakeTimeoutMinutes() const;
    Q_INVOKABLE void setKeepAwakeTimeoutMinutes(int minutes);
    bool keepDisplayAwake() const;
    Q_INVOKABLE void setKeepDisplayAwake(bool enabled);
    bool keepAwakeWithLidClosed() const;
    Q_INVOKABLE void setKeepAwakeWithLidClosed(bool enabled);

    bool bluetoothPresent() const { return bluetoothPresent_; }
    bool bluetoothEnabled() const { return bluetoothEnabled_; }
    bool applyInFlight() const;
    QString applyConnectionState() const;
    QString applyDestinationState() const;
    int applyElapsedMs() const { return apply_.elapsedMsOnStep; }
    bool applyCancellable() const;

    // A seam so dish_core need not link the exe-only ExternalLink and
    // NotificationQueue. Returns true when the open was handed off; unset in
    // tests, where the default falls back to QDesktopServices.
    using ExternalOpenSink = std::function<bool(const QString& url)>;
    void setExternalOpenSink(ExternalOpenSink sink) { externalOpenSink_ = std::move(sink); }

    // Runs after setThemeMode so the QML palette and the native title bar follow
    // the new mode (true == dark). Unset in tests.
    using ThemeAppliedSink = std::function<void(bool dark)>;
    void setThemeAppliedSink(ThemeAppliedSink sink) { themeAppliedSink_ = std::move(sink); }

    using UdevRuleProbe = std::function<bool()>;
    void setUdevRuleProbeForTest(UdevRuleProbe probe) { udevRuleProbeForTest_ = std::move(probe); }

    // ── Commands, forwarded verbatim to the AppModel surface ────────────────

    bool runningInFlatpak() const;
    Q_INVOKABLE void bindSlot(const QString& slotId, const QString& connectionId);
    Q_INVOKABLE void unbindSlot(const QString& slotId);

    // "standard" (SDL owns the pad), "direct" (raw-HID claim) or "auto"
    // (clear the override). Resolving slotId to (vid, pid) differs per source: a
    // synthetic slot's id IS the packed vpKey, an SDL slot's identity comes from
    // the bridge device list. A no-op when neither resolves.
    Q_INVOKABLE void setSlotPath(const QString& slotId, const QString& choice);

    // Rows of {connectionId,label,dotColor,glyph} from the pure
    // reducer::connectionsVisibleInPicker. One-shot, read when the chooser
    // opens, so no NOTIFY.
    Q_INVOKABLE QVariantList availableConnectionsForSlot(const QString& slotId) const;
    // The pads riding `connectionId`, as {name, emulateName} rows — the manifest
    // a Forget confirm shows before it drops them. Here rather than joined in
    // QML off an invisible Repeater, which re-derives domain state in the view
    // and is unresolvable to qmllint.
    Q_INVOKABLE QVariantList carriedPads(const QString& connectionId) const;
    // 1-based position of `slotId` among the pads riding `connectionId`, 0 when
    // it rides none. Same join as carriedPads, so the two always agree.
    Q_INVOKABLE int slotOrdinal(const QString& slotId, const QString& connectionId) const;

    // emulateTypes rows are {type,slug,name,shortName,description,known};
    // emulateCurrentType is the pre-selected wire id.
    Q_INVOKABLE void refreshEmulate(const QString& slotId);
    Q_INVOKABLE QVariantList emulateTypes(const QString& slotId) const;
    Q_INVOKABLE int emulateCurrentType(const QString& slotId) const;
    Q_INVOKABLE void setControllerType(const QString& slotId, int type);

    // The same three keyed on the destination rather than an existing binding:
    // the wizard picks a type for a pad that is not bound yet, which the
    // slot-keyed reads above vend nothing for.
    Q_INVOKABLE void refreshEmulateForHost(const QString& connectionId, bool force = false);
    Q_INVOKABLE QVariantList emulateTypesForHost(const QString& connectionId) const;
    Q_INVOKABLE int emulateCurrentTypeForHost(const QString& connectionId,
                                              const QString& slotId) const;
    // True when a previous Emulate-as pick is remembered for (connectionId, slotId) (D-5).
    Q_INVOKABLE bool hasRememberedTypeForHost(const QString& connectionId,
                                              const QString& slotId) const;
    bool emulateLoading() const;
    QString emulateError() const;
    bool emulateStale() const;

    // discoveredServers rows are
    // {name,ip,udpPort,pairPort,httpPort,machineId,source,id}.
    Q_INVOKABLE void startDiscovery();
    Q_INVOKABLE bool isScanning() const;
    bool discoveryActive() const;
    Q_INVOKABLE void setDiscoverySurfaceActive(bool active);
    Q_INVOKABLE void rescanAll();
    Q_INVOKABLE QVariantList discoveredServers() const;

    QVariantList moonlightHosts() const;
    bool moonlightScanning() const;
    bool moonlightPairingActive() const;
    QString moonlightPairingPin() const;
    QString moonlightPairingHost() const;
    int moonlightAutoType() const;
    Q_INVOKABLE void forgetConnection(const QString& connectionId);

    // Keyed on the stable id, never a list index: the discovered list can reorder
    // between the read and the call.
    Q_INVOKABLE void connectByServerId(const QString& serverId);

    // Reconnects a remembered satellite that may not be discovered right now,
    // with no rescan and no re-pairing.
    Q_INVOKABLE void reconnectConnection(const QString& connectionId);

    // Disconnects a live session without forgetting it: the row and the key stay.
    Q_INVOKABLE void disconnectConnection(const QString& connectionId);

    // Unified Custom connection (D-68, D-83.4): parses host[:port] with IPv6 bracket guard.
    Q_INVOKABLE void addHostByAddress(const QString& rawAddress);
    Q_INVOKABLE bool addCustomConnection(const QString& rawAddress,
                                         const QString& transport = QStringLiteral("auto"),
                                         const QString& name = QString(), int udpPort = 0);
    Q_INVOKABLE void cancelCustomConnection();
    Q_INVOKABLE void clearCustomConnectionState();
    bool customConnectionBusy() const { return customConnectionBusy_; }
    QString customConnectionError() const { return customConnectionError_; }

    // Inline address editor on PcDetailPage (D-88): updates a remembered
    // Satellite or Moonlight connection while preserving/migrating TLS pins.
    Q_INVOKABLE bool editConnectionAddress(const QString& connectionId, const QString& rawAddress,
                                           int udpPort = 0, const QString& name = QString());
    Q_INVOKABLE void cancelEditConnectionAddress();
    Q_INVOKABLE void clearEditConnectionAddressState();
    bool editAddressBusy() const { return editAddressBusy_; }
    QString editAddressError() const { return editAddressError_; }
    // Detail snapshots for PcDetailPage and ControllerPage (D-70).
    Q_INVOKABLE QVariantMap connectionDetail(const QString& connectionId) const;
    Q_INVOKABLE QVariantMap slotDetail(const QString& slotId) const;
    // Direct-mode upgrade offer or failure recovery for ControllersPage (D-67, D-79).
    Q_INVOKABLE QVariantMap directOffer() const;
    // Live + reconnecting PCs sorted worst-first for SessionPopover (S0-S9).
    Q_INVOKABLE QVariantList liveSessionEntries() const;
    Q_INVOKABLE void reconnectAllDisconnected();

    // clearPairingTarget consumes the one-shot trigger before the sheet shows.
    Q_INVOKABLE void pairByServerId(const QString& serverId, const QString& pin);
    Q_INVOKABLE bool isPairingInFlight(const QString& serverId) const;
    Q_INVOKABLE void clearPairingTarget();

    Q_INVOKABLE void requestReversePairing(const QString& serverId);
    Q_INVOKABLE void cancelReversePairing();
    Q_INVOKABLE void abandonPairing(const QString& serverId);

    // ── Moonlight host commands ──────────────────────────────────────────────
    Q_INVOKABLE void scanMoonlight();
    // Adds a host by IP/hostname the user typed, ports fixed at the standard
    // 47989/47984 pair.
    Q_INVOKABLE void addMoonlightHost(const QString& address, const QString& name = QString());
    // Shows moonlightPairingPin; the user types it into the host UI. The PIN is
    // minted in C++ because it is security relevant, never in QML.
    Q_INVOKABLE void pairMoonlight(const QString& uuid);
    Q_INVOKABLE void cancelMoonlightPairing();
    Q_INVOKABLE void forgetMoonlight(const QString& uuid);
    // Re-asks the host whether it is reachable, still paired and still itself.
    // Client-initiated by definition: call it on entering a screen and before
    // starting a session. Nothing polls.
    Q_INVOKABLE void probeMoonlightHost(const QString& uuid);
    // GET /applist. Rows are {id, title}; the read is HTTPS and paired-only, so
    // an unpaired host reports a failure rather than an empty list.
    Q_INVOKABLE void refreshMoonlightApps(const QString& uuid);
    Q_INVOKABLE QVariantList moonlightApps(const QString& uuid) const;
    // The app the NEXT session on this host will run. Per host, not per
    // binding: only the binding that creates a session picks one.
    Q_INVOKABLE void setMoonlightApp(const QString& uuid, const QString& appId,
                                     const QString& appName);
    // Ends whatever the host is running, ours or another device's. The only way
    // out of "an app is already running" when the host will not hand it over.
    Q_INVOKABLE void quitMoonlightApp(const QString& uuid);
    // True when `hostId` names a Moonlight host rather than a satellite.
    Q_INVOKABLE bool isMoonlightHost(const QString& hostId) const;
    // Everything the Moonlight session section renders, for one host seen from
    // one binding (slotId may be empty for a binding that does not exist yet):
    // { state, blocksApply, hostName, appId, appName, controllers,
    //   controllerNumber, trust, pairingReason, refusal }. `state` is one of
    // the twenty-two lowercase tokens in core/moonlight/MoonlightSessionUi.h;
    // QML localizes it. `pairingReason` is "" unless `state` is pairingRefused,
    // and then it is the pairingFinished token that says which refusal it was.
    Q_INVOKABLE QVariantMap moonlightSession(const QString& uuid, const QString& slotId) const;
    // What Auto resolves to for this pad: a source with gyro or accelerometer
    // becomes PlayStation, everything else Xbox. Returns the wire type byte.
    Q_INVOKABLE int moonlightResolvedType(const QString& slotId, int candidateType) const;
    // The Moonlight host this slot drives, or empty.
    Q_INVOKABLE QString moonlightBoundHost(const QString& slotId) const;
    // The type a Moonlight binding sends: the pick stored for this pad on this host, Auto while it
    // has none. Per binding, never the host's last pick.
    Q_INVOKABLE int moonlightBindingType(const QString& hostId, const QString& slotId) const;
    // The host's own seed for the next binding's type pick.
    Q_INVOKABLE void setMoonlightControllerType(const QString& uuid, int type);
    // Routes a controller slot's live input to a Moonlight host.
    Q_INVOKABLE void bindMoonlight(const QString& slotId, const QString& uuid);
    Q_INVOKABLE void unbindMoonlight(const QString& slotId);

    // ── Deadzone settings page ───────────────────────────────────────────────
    // Rows of {id,name,hasGyro,stickFlat,triggerFlat,forwardMotion}, re-pulled on
    // deadzonesChanged. setDeadzones both persists the override and pushes it
    // into the live processor.
    Q_INVOKABLE QVariantList deadzoneDevices() const;
    Q_INVOKABLE void setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat);
    Q_INVOKABLE void setMotionEnabled(const QString& deviceId, bool enabled);

    // ── Configure-controls (raw-joystick remap) page ─────────────────────────
    // slotRemap is the EFFECTIVE remap: which raw axis/button/hat each logical
    // output reads, plus the invert states. Persisting an assignment pushes it
    // into the bridge, so it takes effect live. All resolve slotId to (vid,pid)
    // the way setSlotPath does, and no-op when that fails.
    Q_INVOKABLE QVariantMap slotRemap(const QString& slotId) const;
    Q_INVOKABLE void assignSlotInput(const QString& slotId, const QString& target, int kind,
                                     int index);
    Q_INVOKABLE void setSlotInvert(const QString& slotId, const QString& which, bool on);
    Q_INVOKABLE void resetSlotRemap(const QString& slotId);

    // startInputCapture also records which slot is capturing, so the
    // rawInputCaptured relay can filter to it.
    Q_INVOKABLE void startInputCapture(const QString& slotId);
    Q_INVOKABLE void stopInputCapture();

    // ── Bluetooth radio & udev rules ─────────────────────────────────────────
    // Emit only on a real change.
    Q_INVOKABLE void refreshBluetoothState();
    Q_INVOKABLE void openBluetoothSettings();
    Q_INVOKABLE void refreshUdevRuleState();

    // ── The capability surface ───────────────────────────────────────────────
    // One row per feature in fixed render order:
    // { feature, inOk, linkOk, typeOk, hostOk, verdict, failingLayer,
    //   hasFailingLayer }. feature / verdict / failingLayer are lowercase tokens
    // ("motion", "unavailable", "link"): the C++ never vends a sentence, QML
    // localizes. hostKind is "satellite", "bluetooth" or "moonlight", hostId ""
    // means no destination chosen yet, desiredPath is "standard" or "direct"
    // and touchpadMode is 0=off 1=pad 2=mouse.
    //
    // A Moonlight destination waits on no catalog: no host reports what its
    // emulated devices carry, so the type layer is the hard-coded table in
    // core/moonlight/MoonlightPadSlots.h and the host layer always carries.
    Q_INVOKABLE QVariantList capabilityForCandidate(const QString& slotId, int type,
                                                    const QString& hostKind, const QString& hostId,
                                                    const QString& desiredPath, bool motionOn,
                                                    bool rumbleOn, int touchpadMode, bool micOn,
                                                    bool speakerOn) const;
    // The 12 canonical Dish 1.0 features in exact D-70 order for BindingEditorPage.
    Q_INVOKABLE QVariantList canonicalCapabilitiesForCandidate(
        const QString& slotId, int type, const QString& hostKind, const QString& hostId,
        const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
        bool speakerOn) const;

    // { feature, supported } rows for the type picker's preview pills. Empty
    // while the catalog is unresolved: a guessed pill is worse than none.
    Q_INVOKABLE QVariantList typeFeatureSummary(const QString& hostId, int type) const;

    // False means every capability row renders Pending, never a cross.
    Q_INVOKABLE bool catalogResolvedFor(const QString& hostId) const;

    // ── Host slot accounting ─────────────────────────────────────────────────
    // Counts only. A slot NUMBER must never be asserted before bindSlot
    // allocates one.
    Q_INVOKABLE int hostBoundSlotCount(const QString& connectionId) const;
    Q_INVOKABLE int hostSlotCapacity() const;
    Q_INVOKABLE int hostSlotCapacityFor(const QString& connectionId) const;
    // The pad that would be unbound if this host is already full, "" when none.
    Q_INVOKABLE QString displacedSlotName(const QString& connectionId) const;

    // ── Binding-draft helpers ───────────────────────────────────────────────
    // Re-resolve by (vid, pid, unit) immediately before binding: a Direct claim retires
    // the framework slot id for a synthetic twin, so the id the page opened
    // with can already be stale. "" when the pad is genuinely gone.
    Q_INVOKABLE QString resolveSlotIdForBind(const QString& slotId) const;
    // Resolves `slotId` to the currently live twin slot id (Standard <-> Direct
    // or USB replug) while keeping non-bindable slots (such as wireless receivers)
    // intact for detail display.
    Q_INVOKABLE QString resolveCurrentSlotId(const QString& slotId) const;
    // Smart single-ready-PC pre-selection for unbound controllers (D-82): returns
    // { hasSelection, hostId, hostKind, type }.
    Q_INVOKABLE QVariantMap smartBindingDefault(const QString& slotId) const;
    // Whether the raw-HID fast lane knows this model's report layout. Always
    // false over Bluetooth.
    Q_INVOKABLE bool isVerifiedModel(const QString& slotId) const;
    // "off" | "pad" | "mouse" for the host's pick, and "pad" when the user never
    // picked one, because that is what the runtime forwards then.
    Q_INVOKABLE QString touchpadModeFor(const QString& connectionId) const;
    Q_INVOKABLE void setTouchpadMode(const QString& connectionId, const QString& mode);
    // Home and saved inventories share the same live projections.
    Q_INVOKABLE QVariantMap bindingFeatures(const QString& slotId) const;
    Q_INVOKABLE QVariantList savedConnectionCards(bool availableOnly) const;
    // "off" | "pad" | "mouse": what the slot's binding declares, from the
    // runtime's own answer (a satellite descriptor, or a Moonlight arrival), so
    // the binding strip cannot show another routing.
    Q_INVOKABLE QString touchpadRoutingFor(const QString& slotId) const;
    // A Steam Controller slot's trackpads ("none" | "2015" | "2026"), the pick in
    // force for them ("stick" | "pad" | "mouse" | "off"), the picks its model and
    // this client offer, and the draft touchpadMode the pick stands for.
    Q_INVOKABLE QString steamTrackpadsFor(const QString& slotId) const;
    Q_INVOKABLE QString trackpadPickFor(const QString& slotId) const;
    Q_INVOKABLE QStringList trackpadPickChoicesFor(const QString& slotId) const;
    Q_INVOKABLE int trackpadPickDraftModeFor(const QString& slotId) const;
    Q_INVOKABLE void setTrackpadPick(const QString& slotId, const QString& pick);
    // Keyed exactly as setMotionEnabled writes, so a draft seeded from it cannot
    // silently re-enable gyro the user turned off on the Dead zones page.
    Q_INVOKABLE bool motionEnabledFor(const QString& slotId) const;
    Q_INVOKABLE bool rumbleEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setRumbleEnabled(const QString& slotId, bool on);
    // Per-controller light-bar override (D-88), combined with global lightbarFollowGame.
    Q_INVOKABLE bool lightbarEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setLightbarEnabled(const QString& slotId, bool followGame);
    // Controller audio, persisted per slot like motion. Mic defaults OFF
    // (privacy: capture is opt-in per binding), speaker ON.
    Q_INVOKABLE bool micEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setMicEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool speakerEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setSpeakerEnabled(const QString& slotId, bool on);
    // The live mute control (both surfaces' click lands here; the pad's own
    // button reaches the same state through the report decoder). State reads
    // ride the slot model's micArmed/micMuted roles, so there is no getter.
    Q_INVOKABLE void toggleSlotMicMute(const QString& slotId);
    // The app-wide chip's click: mute every armed slot, or unmute every armed
    // slot, whichever micIndicator says. All-or-nothing, like the chip's one
    // state.
    Q_INVOKABLE void toggleAllMics();
    QString micIndicator() const;

    // ── Apply ────────────────────────────────────────────────────────────────
    // The one write the binding surfaces make. Terminates in exactly one
    // applyFinished, and is ignored while a run is already in flight.
    Q_INVOKABLE void applyBinding(const QString& slotId, const QString& connectionId, int type,
                                  const QString& desiredPath, bool motionOn, bool rumbleOn,
                                  int touchpadMode, bool micOn, bool speakerOn);
    // Accepted throughout any in-flight apply phase; rolls back bind/path writes.
    Q_INVOKABLE void cancelApply();

    // The same discovery-source label discoveredServers() vends, by id.
    Q_INVOKABLE QString discoverySourceFor(const QString& serverId) const;

    // ── Licenses page ────────────────────────────────────────────────────────
    // The bundled third-party manifest as {name,version,license,url} rows.
    Q_INVOKABLE QVariantList licenses() const;

    // ── Onboarding + external links ──────────────────────────────────────────
    Q_INVOKABLE void markOnboardingComplete();
    Q_INVOKABLE void openExternalUrl(const QString& url);

    // ── Auto-updater ─────────────────────────────────────────────────────────
    QString updatePhase() const;
    QString updateVersion() const;
    QString updateErrorToken() const;
    QString updateNotesUrl() const;
    bool updateRequired() const { return update_.required; }
    QDateTime updateLastCheck() const;
    bool updateChecksEnabled() const;
    Q_INVOKABLE void setUpdateChecksEnabled(bool enabled);

    Q_INVOKABLE void checkForUpdatesNow();
    Q_INVOKABLE void skipUpdate();
    // Falls back to the releases page when the manifest carried no notes URL.
    Q_INVOKABLE void openReleaseNotes();

    // Triggers a one-shot action (e.g. Undo) registered on a C++-originated toast.
    Q_INVOKABLE void triggerToastAction(const QString& actionToken);

    // ── Diagnostics ──────────────────────────────────────────────────────────
    // One card per remembered or live satellite, keyed and named by its
    // Connections row, with its session's own account of itself. Re-pull on
    // stateChanged / connectionsChanged; use diagnosticsHost(connectionId) to
    // refresh one host card in place without rebuilding the list.
    Q_INVOKABLE QVariantList diagnosticsHosts() const;
    Q_INVOKABLE QVariantMap diagnosticsHost(const QString& connectionId) const;
    // The slot's binding: where it goes, its side of the wire, and the
    // capability rows its own stored settings produce. `bound` is false while
    // it goes nowhere.
    Q_INVOKABLE QVariantMap bindingDiagnostics(const QString& slotId) const;
    // The flight recorder, oldest first. Re-pull on diagnosticsLogChanged.
    Q_INVOKABLE QVariantList diagnosticsLog() const;
    Q_INVOKABLE void copyToClipboard(const QString& text) const;
    // Arms the inspector on one slot until stopInputInspection. Arming another
    // slot re-points it and drops the last one's stick test.
    Q_INVOKABLE void startInputInspection(const QString& slotId);
    Q_INVOKABLE void stopInputInspection();
    // "drift" or "range"; ignored while no inspection is armed. Each is a bench run of its own
    // (`stick.drift`, `stick.range`), asked about once its capture ends.
    Q_INVOKABLE void startStickTest(const QString& kind);
    // ── The bench (docs/diagnostics-bundle.md, "The bench") ──────────────────
    // The items the slot's pad is offered on the path it is on now, by token
    // (DiagnosticsMaps' benchItemsRow). Re-pull on stateChanged.
    Q_INVOKABLE QStringList benchItems(const QString& slotId) const;
    // Starts a test by its outcome name ("rumble.weak", "lightbar.cycle", "mic.level", ...),
    // ending whatever test the pad was running first. A name the contract does not list, or an
    // item the pad is not offered, starts nothing.
    Q_INVOKABLE void startBenchTest(const QString& slotId, const QString& test);
    // Ends the running test now, as if it had run its course: the microphone's level early.
    Q_INVOKABLE void stopBenchTest(const QString& slotId);
    // The answer to "Did it work?" for the slot's ended test; ignored while none is awaited.
    Q_INVOKABLE void answerBenchTest(const QString& slotId, bool worked);
    // DiagnosticsMaps' benchStateRow for the slot. Re-pull on benchChanged.
    Q_INVOKABLE QVariantMap benchState(const QString& slotId) const;
    QVariantMap inputSnapshot() const { return inputSnapshot_; }
    QVariantMap stickTest() const { return stickTest_; }

    // ── The controller database and the levels of Diagnostics ────────────────
    bool controllerDbChecksEnabled() const;
    Q_INVOKABLE void setControllerDbChecksEnabled(bool enabled);
    QVariantMap controllerDb() const;
    // One check now; nothing leaves the PC while the switch is off.
    Q_INVOKABLE void checkControllerDbNow();
    QString machineModel() const;
    QString osVersion() const;
    // The slot's record facts (DiagnosticsMaps' controllerRecordRow) plus `lastWrite`, the Direct
    // claim's last write verdict (writeVerdictRow). Re-pull on stateChanged and telemetryChanged.
    Q_INVOKABLE QVariantMap controllerRecordFacts(const QString& slotId) const;
    // testOutcomeRow of the slot's last answer; {} before any.
    Q_INVOKABLE QVariantMap lastTestOutcome(const QString& slotId) const;
    // One row per controller for the mail's summary and the report's picker: { slotId, name,
    // recordId, chip, usbDirect, bluetooth }, `recordId` "" and `chip` "" for a pad no record
    // lists.
    Q_INVOKABLE QVariantList diagnosticsControllers() const;
    // Writes the bundle under the app's data folder and shows that folder in the file manager.
    // The file's path, or "" when it could not be written.
    Q_INVOKABLE QString saveDiagnostics();
    // ── Report a problem ─────────────────────────────────────────────────────
    bool reportReady() const { return reportReady_; }
    // Asks every live Satellite for its own snapshot of the session, two seconds at most, and
    // reads the PC's power and thermal facts; reportReady turns true when the answers are in.
    Q_INVOKABLE void prepareReport();
    // The file as it would be written: `category` a token (`notRecognised` / `noFeedback` /
    // `connection` / `audio` / `other` / `question`), `text` the person's words, `slotId` the
    // controller it concerns or "".
    Q_INVOKABLE QString reportPreview(const QString& category, const QString& text,
                                      const QString& slotId) const;
    // Writes the file, then opens the person's mail client addressed to support: the subject names
    // `categoryWords` (the category in their language), the body is `text` then `summary`. False
    // when the file could not be written or the last mail's xdg-email has not answered yet.
    Q_INVOKABLE bool sendReport(const QString& category, const QString& categoryWords,
                                const QString& text, const QString& slotId, const QString& summary);
    // A Direct pad's descriptors and its next twenty input reports, taken while it lies still,
    // kept for this run and written only into a report about that pad. False for a pad Dish does
    // not read directly, or while a capture is running.
    Q_INVOKABLE bool captureController(const QString& slotId);
    QVariantMap controllerCapture() const;

    // ── Protocol 6-8: Play, screen, Cast & Multi-Stream ──────────────────────
    PlayUiController* playController() noexcept { return &playUiController_; }
    QVariantList playCards() const;
    QVariantList activeCastSessions() const;
    bool playSurfaceOpen() const;
    bool hasActiveScreenOrSound() const;
    bool pointerLocked() const noexcept { return pointerLock_.isLocked(); }
    Q_INVOKABLE bool togglePlayPointerLock(QObject* windowObj);
    Q_INVOKABLE void releasePlayPointerLock();
    Q_INVOKABLE void setPlayWindowIdleInhibit(QObject* windowObj, bool inhibit);
    Q_INVOKABLE bool supportsMultiStream(const QString& connectionId) const;
    Q_INVOKABLE void refreshMultiStreamState(const QString& connectionId);
    Q_INVOKABLE QVariantMap multiStreamStateFor(const QString& connectionId) const;
    Q_INVOKABLE void joinExistingStream(const QString& connectionId, const QString& streamId);
    Q_INVOKABLE void createVirtualStream(const QString& connectionId,
                                         const QString& appId = QString());
    Q_INVOKABLE void createStreamOnPhysicalDisplay(const QString& connectionId,
                                                   const QString& displayId,
                                                   const QString& appId = QString());
    Q_INVOKABLE void takeOverStream(const QString& connectionId, const QString& streamId,
                                    const QString& appId = QString());
    Q_INVOKABLE void leaveMultiStream(const QString& connectionId, bool stopApp = false);
    Q_INVOKABLE void setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                                          const QString& targetDeviceId, const QString& policy);
    Q_INVOKABLE void setRosterPanicMute(const QString& connectionId, bool muted);
    Q_INVOKABLE void setCastOverlay(const QString& connectionId, const QString& mode);
    Q_INVOKABLE QString castOverlayModeFor(const QString& connectionId) const;
    QString playSurfaceConnectionId() const;
    QString playSurfaceTitle() const;
    QString playSurfaceStatus() const;
    QString playSurfaceStats() const;
    QVariantMap playWindowState() const;
    QVariantMap playTelemetryState() const;
    bool playTelemetryHudEnabled() const;
    Q_INVOKABLE void setPlayTelemetryHudEnabled(bool enabled);
    Q_INVOKABLE QString resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                                bool isFullScreen) const;
    int playWindowWidth() const { return uiPrefs_.playWindowWidth(); }
    int playWindowHeight() const { return uiPrefs_.playWindowHeight(); }

    Q_INVOKABLE QVariantMap clampedPlayWindowSize(int availableWidth, int availableHeight) const;
    Q_INVOKABLE void savePlayWindowSize(int width, int height);
    Q_INVOKABLE void raisePlayWindow();
    Q_INVOKABLE void prepareQuit();
    Q_INVOKABLE QVariantMap screenSectionFor(const QString& connectionId) const;
    Q_INVOKABLE QString screenCastTvName(const QString& connectionId) const;
    Q_INVOKABLE bool screenCastSentBySelf(const QString& connectionId) const;
    Q_INVOKABLE void playScreenApp(const QString& connectionId, const QString& appId);
    Q_INVOKABLE void showScreenHere(const QString& connectionId);
    Q_INVOKABLE void showScreenOn(const QString& connectionId, const QString& target);
    Q_INVOKABLE void stopScreen(const QString& connectionId);
    Q_INVOKABLE void toggleSoundHere(const QString& connectionId);
    Q_INVOKABLE void setScreenSoundRoute(const QString& connectionId, const QString& route);
    Q_INVOKABLE void setScreenSoundLocalMuted(const QString& connectionId, bool muted);
    Q_INVOKABLE void closeScreenApp(const QString& connectionId, const QString& appId);
    Q_INVOKABLE void forceCloseScreenApp(const QString& connectionId, const QString& appId);
    Q_INVOKABLE void dismissStillRunningBanner(const QString& connectionId);
    Q_INVOKABLE void refreshScreenTargets(const QString& connectionId);
    Q_INVOKABLE void leavePlaySurface();
    Q_INVOKABLE void setPlaySurfaceVisible(bool visible);
    Q_INVOKABLE void cancelPendingPlay(const QString& connectionId);

    // ── D-100 Handheld / Gamescope & Steam Shortcut Installer ────────────────
    bool handheldMode() const;
    bool insideGamescope() const;
    bool singleWindowPlay() const;
    QString layoutMode() const { return uiPrefs_.layoutMode(); }
    Q_INVOKABLE void setLayoutMode(const QString& mode);
    void setCliHandheldMode(bool cliHandheld);
    QString activeGamepadFamily() const;
    bool steamInstalledLocally() const;
    Q_INVOKABLE QVariantMap installSteamShortcut();
    Q_INVOKABLE void setPlayOverlayOpen(bool open);
    Q_INVOKABLE void setPlayChromeInteractive(bool interactive);
    Q_INVOKABLE void setMainWindowFocused(bool focused);

    // ── D-103 3-Tier Stream Settings Cascade & Display Probing ───────────────
    QString playTelemetryHudMode() const { return uiPrefs_.playTelemetryHudMode(); }
    Q_INVOKABLE void setPlayTelemetryHudMode(const QString& mode);
    QString resolvedAutoDisplaySummary() const;
    QVariantMap displayCapabilities() const;
    QVariantMap streamQuickSettings() const;
    QVariantMap globalStreamSettings() const;
    QVariantMap liveStreamSettings() const;
    Q_INVOKABLE void setStreamQuickSettings(const QVariantMap& map);
    Q_INVOKABLE void resetStreamQuickSettings();
    Q_INVOKABLE void setGlobalStreamSettings(const QVariantMap& map);
    Q_INVOKABLE void resetGlobalStreamSettings();
    Q_INVOKABLE QVariantMap pcStreamSettings(const QString& pcId) const;
    Q_INVOKABLE void setPcStreamSettings(const QString& pcId, const QVariantMap& patch);
    Q_INVOKABLE void resetPcStreamSettings(const QString& pcId);
    Q_INVOKABLE bool hasPcStreamOverrides(const QString& pcId) const;
    Q_INVOKABLE QVariantMap gameStreamSettings(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void setGameStreamSettings(const QString& pcId, const QString& appId,
                                           const QVariantMap& patch);
    Q_INVOKABLE void resetGameStreamSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE bool hasGameStreamOverrides(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void setLiveStreamSettings(const QVariantMap& patch);
    Q_INVOKABLE void setLiveVideoSettings(const QVariantMap& patch);
    Q_INVOKABLE void setLiveAudioSettings(const QVariantMap& patch);
    Q_INVOKABLE void resetLiveStreamSettings();
    Q_INVOKABLE void resetLiveVideoSettings();
    Q_INVOKABLE void resetLiveAudioSettings();
    Q_INVOKABLE bool saveLiveSettingsForGame();
    Q_INVOKABLE bool saveLiveSettingsForPc();
    Q_INVOKABLE bool saveLiveVideoForGame();
    Q_INVOKABLE bool saveLiveVideoForPc();
    Q_INVOKABLE bool saveLiveAudioForGame();
    Q_INVOKABLE bool saveLiveAudioForPc();
    Q_INVOKABLE void lowerBitrateForCongestion();
    Q_INVOKABLE void switchCodecToH264();
    Q_INVOKABLE bool wakePc(const QString& connectionId, const QString& andPlayAppId = QString());
    Q_INVOKABLE bool putPcToSleep(const QString& connectionId);
    Q_INVOKABLE bool canWakePc(const QString& connectionId) const;
    Q_INVOKABLE bool isWakingPc(const QString& connectionId) const;

    // ── D-99 Game Mode vs. Desktop Mode & App Library ────────────────────────
    QString playInputMode() const;
    Q_INVOKABLE void setPlayInputMode(const QString& mode);
    Q_INVOKABLE void togglePlayInputMode();
    bool clipboardSyncEnabled() const { return uiPrefs_.clipboardSyncEnabled(); }
    Q_INVOKABLE void setClipboardSyncEnabled(bool enabled);
    Q_INVOKABLE void sendPlayKeyEvent(int qtKey, int qtModifiers, bool pressed,
                                      bool autoRepeat = false, int nativeScanCode = 0);
    Q_INVOKABLE void sendPlayTextCommit(const QString& text);
    Q_INVOKABLE void sendPlayClipboard();
    Q_INVOKABLE void sendPlayPointerAbs(double normX, double normY, int buttons, int wheelV = 0,
                                        int wheelH = 0);
    Q_INVOKABLE void sendPlayPointerRel(int dx, int dy, int buttons, int wheelV = 0,
                                        int wheelH = 0);
    Q_INVOKABLE void sendPlayMouseButton(int buttonMask, bool pressed, int moonlightBtn = 0);
    Q_INVOKABLE void sendPlaySpecialKey(const QString& chordId);
    Q_INVOKABLE void sendPlayGuideButton(const QString& connectionId = QString());
    Q_INVOKABLE void releaseAllPlayKeys();
    Q_INVOKABLE void bindAppLibraryPc(const QString& connectionId);
    Q_INVOKABLE void toggleAppFavorite(const QString& connectionId, const QString& appId);
    Q_INVOKABLE bool isAppFavorite(const QString& connectionId, const QString& appId) const;
    Q_INVOKABLE void refreshAppLibrary(const QString& connectionId);
    Q_INVOKABLE bool isAppLibraryScanning(const QString& connectionId) const;
    Q_INVOKABLE QVariantList allAppsFor(const QString& connectionId) const;
    Q_INVOKABLE void requestAppArt(const QString& connectionId, const QString& appId,
                                   const QString& variant = QStringLiteral("cover"));

    // ── D-98 Universal Multi-Protocol Auto-Probe & Moonlight Play ────────────
    Q_INVOKABLE void probeAndConnectAddress(const QString& rawAddress,
                                            const QString& protocolHint = QStringLiteral("auto"),
                                            int customPort = 0, const QString& name = QString());
    Q_INVOKABLE void playMoonlightApp(const QString& hostUuid, const QString& appId,
                                      const QString& appName = QString());
    Q_INVOKABLE void openMoonlightWebUi(const QString& address);
    Q_INVOKABLE QString moonlightVendorLabel(const QString& uuid) const;

  signals:
    // Folds AppModel's stateChanged and the coordinator's connectionsChanged.
    void stateChanged();
    // Lightweight 1 Hz signal when only per-slot live Hz numbers moved.
    void slotRatesChanged();
    void telemetryChanged();
    void telemetryActiveChanged();
    void errorMessage(const QString& message);
    // Fired from AppModel::notifications() so C++ domain code can show
    // actionable toasts (e.g. Undo) that survive page navigation.
    // `severity` is "success" | "warning" | "error".
    void toastRequested(const QString& message, const QString& severity, const QString& actionLabel,
                        const QString& actionToken);

    void themeModeChanged();
    void crashReportingChanged();
    void crashReportChanged();
    void onboardingNeededChanged();
    void runInBackgroundChanged();
    void startAtLoginChanged();
    void trayAvailableChanged();
    // Raised by the tray item's menu, notifications, or single-instance IPC.
    void showWindowRequested(const QString& activationToken = QString());
    void quitRequested(const QString& activationToken = QString());
    void deepLinkRequested(const QVariantMap& route, const QString& activationToken = QString());

    // Folds the manager's discoveredChanged AND a connection-row id-set move:
    // the FOUND list excludes ids that already have a row (the one-spot rule),
    // so a pair landing or a forget has to re-read too.
    void discoveredChanged();
    void moonlightChanged();
    void moonlightScanningChanged();
    // The /applist read for one host moved: in flight, arrived, or failed.
    void moonlightAppsChanged(const QString& uuid);

    void scanningChanged();
    void discoveryActiveChanged();
    void customConnectionStateChanged();
    void customConnectionSucceeded(const QString& transport, bool pairingStarted);
    void editAddressStateChanged();
    void editAddressSucceeded(const QString& oldConnectionId, const QString& newConnectionId);
    void readyPcsChanged();
    void reversePairingChanged();
    void emulateStateChanged();
    void deadzonesChanged();
    void railCollapsedChanged();
    void deviceNameChanged();
    void uiScaleChanged();

    // Folds FeatureSettings::changed so an external mutation re-reads too.
    void lightbarChanged();
    void globalFeaturesChanged();

    void keepAwakePrefsChanged();

    // The rising edge of a connection going live after a pair. Best-effort,
    // fired at most once per live transition.
    void pairingSucceeded();

    // kind is 0=axis 1=button 2=hat; value is the axis int16, 1 for a button, or
    // an SDL_HAT_* bitmask. Re-emitted from AppModel's rawJoystickInput only when
    // the source deviceId maps to the capturing slot.
    void rawInputCaptured(const QString& slotId, int kind, int index, int value);

    void bluetoothChanged();
    void udevRuleInstalledChanged();
    void applyChanged();

    // Fired exactly once per run. reasonToken is "" on success, else "slotGone" |
    // "hostUnreachable" | "bindRejected" | "cancelled". directFellBack means the
    // Direct claim did not land and the pad streams over Standard, a warning
    // rather than an error.
    void applyFinished(bool ok, const QString& reasonToken, bool directFellBack);

    // Keyed by the stable discovered-server id the sheet opened for. reasonToken
    // is "wrongPin" | "versionMismatch" | "unreachable" | "pending". The toast
    // fires as well, and that duplication is intended.
    void pairingFailed(const QString& serverId, const QString& reasonToken);

    void updateChanged();
    void updatePrefsChanged();

    // token is "available" | "unsupported"; edge-detected in the coordinator, so
    // it fires once per version per session. Periodic check FAILURES never reach
    // here: they live in Settings.
    void updateNotice(const QString& token, const QString& version);

    void diagnosticsLogChanged();
    void diagnosticsHostsChanged();
    void inputSnapshotChanged();
    void stickTestChanged();
    void controllerDbChanged();
    void testOutcomesChanged();
    // A bench run started, stepped, ended or was answered, or the microphone's level moved.
    void benchChanged();
    // After sendReport: true when xdg-email handed it to the mail client, false when the mailto:
    // fallback opened. The file manager shows the file's folder either way; `fileName` is the file.
    void diagnosticsMailHandedOff(bool viaMailClient, const QString& fileName);
    void reportReadyChanged();
    void controllerCaptureChanged();
    void screenStateChanged();
    void screenStatsChanged();
    void playTelemetryHudEnabledChanged();
    void playTelemetryHudModeChanged();
    void clipboardSyncChanged();
    void streamQuickSettingsChanged();
    void displayCapabilitiesChanged();
    void handheldModeChanged();
    void activeGamepadFamilyChanged();
    void gamepadNavigate(const QString& direction);
    void gamepadConfirm();
    void gamepadBack();
    void gamepadSecondary();
    void gamepadTertiary();
    void gamepadPrevTab();
    void gamepadNextTab();
    void playOverlayChordTriggered();
    void playModeToggleChordTriggered();
    void playOskToggleRequested();
    void pointerLockedChanged();
    void raisePlayWindowRequested();
    void quitReady();

  private slots:
    void onBluezRadioEvent();

  private:
    void onStateChanged();
    void onSlotRatesChanged();
    void emitDeadzonesIfChanged();
    bool probeUdevRuleInstalled() const;

    // What the header strip reads off the connection list.
    struct ConnectionTally {
        int live = 0;
        int total = 0;
        QString firstLabel;
    };
    static ConnectionTally tallyConnections(const QList<models::ConnectionSummary>& conns);
    QString statusTextFor(const ConnectionTally& tally) const;
    QString summaryTextFor(const ConnectionTally& tally) const;
    void refreshEmptySummaryText();
    QString moonlightCustomError(const QString& host, int httpPort,
                                 reducer::TransportFailure failure, int httpStatus) const;
    void publishSlotCounts(const dish::MainUiState& st);
    void refreshReadyPcCounts();
    void publishPairingTarget(const dish::MainUiState& st);
    void onConnectionsChanged();
    // The composer's derived intent, so the pill cannot claim a hold the
    // preferences no longer ask for.
    void onWakeState(const composer::WakeState& wake);
    void onTelemetryTick();
    void updateTelemetryTimer();
    void onRawJoystickInput(const QString& deviceId, int kind, int index, int value);

    // ── Apply sequencer internals ────────────────────────────────────────────
    // Feeds the pure machine, stops the budgets it has outgrown, and fires
    // applyFinished once on reaching a terminal phase.
    void dispatchApply(const reducer::ApplyEvent& event);
    void beginApplyBind();
    void restoreApplyBindSnapshot();
    void onApplyTick();
    // onApplyTick's two waits: for a claim to settle, and for the satellite to answer a bind.
    void checkPathSettled();
    void checkBindReadback(const models::ControllerSlot& slot);
    const models::ControllerSlot* slotById(const QString& slotId) const;
    std::vector<reducer::SlotIdentityInfo> currentSlotIdentities() const;
    QString effectiveSlotId(const QString& slotId) const;
    std::optional<std::pair<int, int>> resolveSlotVidPidFor(const QString& slotId) const;
    // moonlightSession's two derived parts: which app the binding shows, and its ordinal.
    void addMoonlightAppFields(QVariantMap& m, const QString& uuid) const;
    int moonlightControllerOrdinal(const QString& slotId, int otherControllers) const;

    void syncGamepadOwnership();
    void syncAppLibraryModels();
    QSet<QString> loadFavoritesForPc(const QString& connectionId) const;
    void saveFavoritesForPc(const QString& connectionId, const QSet<QString>& favs) const;

    dish::AppModel* model_;
    PlayUiController playUiController_;
    SlotListModel slotModel_;
    SlotListModel bindingModel_;
    ConnectionListModel connectionModel_;
    AppLibraryModel appLibraryModel_;
    AppLibraryModel appLaunchersModel_;
    QString boundAppLibraryPcId_;
    source::LinuxPointerLock pointerLock_;
    QTimer* telemetryTimer_;

    QString statusText_;
    QString summaryText_;
    int onlineCount_ = 0;
    int connectionCount_ = 0;
    bool busy_ = false;
    int slotCount_ = 0;
    QString defaultPadSlotId_;
    QString defaultUnboundPadSlotId_;
    int boundSlotCount_ = 0;
    int unboundBindableSlotCount_ = 0;
    int streamingSlotCount_ = 0;
    int readyPcCount_ = 0;
    QString firstReadyPcName_;
    QString firstOnlineName_;
    QString keepAwakeReach_ = QStringLiteral("off");
    bool keepAwakeLid_ = false;

    int eventsPerSec_ = 0;
    int sendsPerSec_ = 0;
    qulonglong totalSent_ = 0;
    bool telemetryActive_ = false;
    bool windowVisible_ = true;
    bool mainWindowFocused_ = false;
    bool playSurfaceVisible_ = false;
    bool startInBackground_ = false;
    bool cliHandheldMode_ = false;
    std::optional<reducer::DeepLink> initialDeepLink_;

    bool pairingActive_ = false;
    QString pairingServerName_;
    QString pairingServerId_;
    bool customConnectionBusy_ = false;
    QString customConnectionError_;
    std::uint64_t customConnectionGen_ = 0;
    bool editAddressBusy_ = false;
    QString editAddressError_;
    std::uint64_t editAddressGen_ = 0;

    // Empty when no capture is running. The rawJoystickInput relay filters to it
    // so only the capturing slot's page sees the event.
    QString capturingSlotId_;

    // Edge detector for pairingSucceeded().
    int lastOnlineCount_ = 0;

    // Edge detector only: discoveredServers() re-reads the coordinator's rows on
    // every call, never this cache. A membership move re-emits discoveredChanged
    // because the FOUND list excludes ids that already have a row.
    QSet<QString> connectionRowIds_;

    // Edge detector, so onboardingNeededChanged fires only on a real transition.
    bool onboardingNeeded_ = false;

    // Logical slot identity cache across Standard <-> Direct twin transitions.
    std::unordered_map<std::string, reducer::SlotIdentityInfo> knownSlotIdentities_;
    std::vector<reducer::SlotIdentityInfo> lastSlotIdentities_;
    QHash<QString, bool> lastSlotBound_;
    // Last emitted deadzone rows, so unrelated stateChanged passes do not
    // spam deadzonesChanged() or disturb active slider drags.
    QVariantList lastDeadzoneDevices_;

    // The probe queries BlueZ D-Bus asynchronously, so overlapping calls coalesce.
    bool bluetoothPresent_ = false;
    bool bluetoothEnabled_ = false;
    bool bluetoothProbeInFlight_ = false;
    bool bluetoothProbePending_ = false;
    bool udevRuleInstalled_ = false;

    struct ApplyBindSnapshot {
        bool active = false;
        QString slotId;
        QString effSlotId;
        QString targetConnectionId;
        bool hadPriorRememberedType = false;
        int priorRememberedType = 0;
        std::optional<std::string> priorTouchpadMode;
        bool priorMotionOn = true;
        bool priorRumbleOn = true;
        bool priorMicOn = false;
        bool priorSpeakerOn = true;
        QString priorHubHostId;
        QString priorDisplacedSlotId;
        std::optional<repository::MoonlightBinding> priorMoonlightBinding;
    };
    ApplyBindSnapshot applyBindSnapshot_;

    // ── Apply sequencer state ────────────────────────────────────────────────
    // The run's parameters are held so the Connection step can hand off to the
    // Destination step without the caller re-supplying them.
    reducer::ApplyState apply_;
    QString applySlotId_;
    QString applyConnectionId_;
    int applyType_ = 0;
    // The destination this apply is writing to is a Moonlight host, so the
    // satellite hub is not involved and the outcome is settled locally.
    bool applyIsMoonlight_ = false;
    bool applyMotionOn_ = true;
    bool applyRumbleOn_ = true;
    int applyTouchpadMode_ = 0;
    // The store defaults, restated so an apply that never touched audio writes
    // the same answer the stores would have given.
    bool applyMicOn_ = false;
    bool applySpeakerOn_ = true;
    // The 20 s path budget, the 8 s bind budget, and the 250 ms elapsed tick.
    QTimer* applyPathTimer_ = nullptr;
    QTimer* applyBindTimer_ = nullptr;
    QTimer* applyTickTimer_ = nullptr;

    ExternalOpenSink externalOpenSink_;
    ThemeAppliedSink themeAppliedSink_;
    UdevRuleProbe udevRuleProbeForTest_;

    // Held for the model's lifetime: dropping a subscription stops the store-side
    // republish from reaching the Qt NOTIFYs.
    arch::Observable<source::ThemeMode>::Subscription themeSub_;
    arch::Observable<bool>::Subscription crashSub_;
    arch::Observable<source::OnboardingState>::Subscription onboardingSub_;
    arch::Observable<composer::WakeState>::Subscription keepAwakeSub_;
    arch::Observable<reducer::KeepAwakePreferences>::Subscription keepAwakePrefsSub_;
    arch::Observable<source::BackgroundPreferences>::Subscription backgroundSub_;

    // The updater's whole surface is this one cached slice, republished by the
    // coordinator; the prefs subscription only exists so an external write
    // (the boot gate's quarantine mute) still reaches the toggles.
    reducer::UpdateStatus update_;
    arch::Observable<reducer::UpdateStatus>::Subscription updateSub_;
    arch::Observable<source::UpdatePreferences>::Subscription updatePrefsSub_;

    // Shell-only state, so the store lives here rather than on AppModel.
    source::UiPreferenceStore uiPrefs_;

    // ── Diagnostics internals ────────────────────────────────────────────────
    QVariantMap satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    QVariantMap moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    // One poll: the snapshot, and the stick test's sample and clock.
    void onInspectionTick();
    void dropStickTest();
    void publishInputSnapshot(const QVariantMap& snapshot);
    void publishStickTest(std::int64_t nowMs);

    QTimer* inspectionTimer_ = nullptr;
    QString inspectedSlotId_;
    input::StickBench stickBench_;
    QVariantMap inputSnapshot_;
    QVariantMap stickTest_;
    arch::Observable<std::vector<reducer::DiagnosticsEvent>>::Subscription diagnosticsLogSub_;

    // The bundle's facts, gathered from what the page shows and what each host said, and the file
    // it is written to.
    // `reportSlotId` is the controller the report names, the only one whose capture rides.
    composer::BundleFacts diagnosticsBundleFacts(std::optional<composer::BundleReport> report,
                                                 const QString& reportSlotId = QString()) const;
    std::optional<diagnostics::Json> captureFor(const QString& slotId,
                                                const QString& reportSlotId) const;
    std::optional<composer::BundleReport> reportOf(const QString& category, const QString& text,
                                                   const QString& slotId) const;
    composer::BundleController bundleControllerOf(const models::ControllerSlot& slot) const;
    std::optional<composer::BundleOutput> bundleOutputOf(const models::ControllerSlot& slot) const;
    composer::BundleHost bundleSatelliteOf(const composer::ConnectionRow& link) const;
    composer::BundleSession bundleSessionOf(const net::WifiConnection& conn) const;
    composer::BundleHost bundleMoonlightOf(const source::moon::MoonlightRow& row) const;
    QString writeDiagnosticsBundle(const composer::BundleFacts& facts);
    void onHostSnapshots(int generation, composer::HostSnapshots snapshots);
    // The gateway before the collector, which holds it by reference and must go first.
    std::unique_ptr<source::ConnectionSnapshotGateway> snapshotGateway_;
    std::unique_ptr<composer::HostSnapshotCollector> snapshotCollector_;
    composer::HostSnapshots hostSnapshots_;
    diagnostics::PowerFacts power_;
    std::optional<diagnostics::ThermalState> thermal_;
    bool reportReady_ = false;
    // A preparation answered after a newer one started is not the one on screen.
    int reportGeneration_ = 0;
    // The capture in progress, polled until its reports are in, and the captures taken this run.
    struct StoredCapture {
        diagnostics::UsbHardwareFacts hardware;
        std::vector<diagnostics::RestReport> reports;
    };
    void onCaptureTick();
    void finishCapture(diagnostics::CaptureProgress progress);
    QTimer* captureTimer_ = nullptr;
    QString captureSlotId_;
    int capturePolls_ = 0;
    std::optional<diagnostics::CaptureProgress> captureProgress_;
    std::map<QString, StoredCapture> captures_;
    arch::Observable<source::controllerdb::ControllerDbStatus>::Subscription controllerDbSub_;
    arch::Observable<source::ControllerDbPreferences>::Subscription controllerDbPrefsSub_;
    arch::Observable<source::PadTestOutcomeMap>::Subscription outcomesSub_;
    QPointer<QWindow> trackedPlayWindow_;
    QMetaObject::Connection playWindowScreenConn_;
};

} // namespace dish::qml
