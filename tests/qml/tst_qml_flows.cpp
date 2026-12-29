// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Headless QtQuickTest harness (DishQmlFlowTests) verifying real QML runtime
// behavior for AppShell navigation, single shell-owned PairingDialog continuity,
// PcCard click isolation, PcDetailPage active-pairing banner, and D-96
// ScreenPlayWindow / PlayCommandOverlay / PlayStatusBanner / PlayTelemetryHud
// flows under QT_QPA_PLATFORM=offscreen + QT_QUICK_BACKEND=software.

#include "UI/Theme.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/StreamQuickSettings.h"
#include "qml/AppLibraryModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/PlayUiController.h"
#include "qml/SlotListModel.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"

#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QQmlEngine>
#include <QQmlExtensionPlugin>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQuickTest/quicktest.h>
#include <qqml.h>

#include <array>
#include <string>
#include <vector>

Q_IMPORT_QML_PLUGIN(DishKitFacePlugin)

namespace {

class DummyImageProvider final : public QQuickImageProvider {
  public:
    DummyImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& /*id*/, QSize* size, const QSize& requestedSize) override {
        const QSize outSize =
            requestedSize.isValid() && !requestedSize.isEmpty() ? requestedSize : QSize(16, 16);
        QImage img(outSize, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        if (size != nullptr) { *size = outSize; }
        return img;
    }
};

class TestScreenVideoItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool hasFrame READ hasFrame WRITE setHasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY frameSizeChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY frameSizeChanged)
    Q_PROPERTY(QRectF videoRect READ videoRect NOTIFY videoRectChanged)
    Q_PROPERTY(QString rendererPath READ rendererPath NOTIFY rendererPathChanged)
    Q_PROPERTY(bool hdrActive READ hdrActive NOTIFY hdrActiveChanged)
    Q_PROPERTY(bool hasRemoteCursor READ hasRemoteCursor NOTIFY hasRemoteCursorChanged)
    Q_PROPERTY(
        int remoteCursorRevision READ remoteCursorRevision NOTIFY remoteCursorRevisionChanged)

  public:
    explicit TestScreenVideoItem(QQuickItem* parent = nullptr) : QQuickItem(parent) {}

    bool hasFrame() const noexcept { return hasFrame_; }
    void setHasFrame(bool v) {
        if (hasFrame_ == v) { return; }
        hasFrame_ = v;
        emit hasFrameChanged();
        emit frameSizeChanged();
    }
    int videoWidth() const noexcept { return hasFrame_ ? 1920 : 0; }
    int videoHeight() const noexcept { return hasFrame_ ? 1080 : 0; }
    QRectF videoRect() const noexcept { return QRectF(0.0, 0.0, width(), height()); }
    QString rendererPath() const { return QStringLiteral("software"); }
    bool hdrActive() const noexcept { return false; }
    bool hasRemoteCursor() const noexcept { return false; }
    int remoteCursorRevision() const noexcept { return 0; }

    Q_INVOKABLE void notifyFrameAvailable() {}
    Q_INVOKABLE void applyRemoteCursorTo(QObject*) const {}
    Q_INVOKABLE void clearRemoteCursor(QObject* = nullptr) {}

  signals:
    void hasFrameChanged();
    void frameSizeChanged();
    void videoRectChanged();
    void rendererPathChanged();
    void hdrActiveChanged();
    void hasRemoteCursorChanged();
    void remoteCursorRevisionChanged();

  private:
    bool hasFrame_ = true;
};

// Deterministic headless App singleton implementing the Linux QML contract
// exercised by AppShell, HomePage, ControllersPage, ConnectionsPage,
// SettingsPage, PcDetailPage, EditBindingPage, PairingDialog, and
// ScreenPlayWindow.
class QmlFlowApp final : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY stateChanged)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY stateChanged)
    Q_PROPERTY(int connectionCount READ connectionCount NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)

    Q_PROPERTY(int eventsPerSec READ eventsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(int sendsPerSec READ sendsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong totalSent READ totalSent NOTIFY telemetryChanged)
    Q_PROPERTY(bool telemetryActive READ telemetryActive WRITE setTelemetryActive NOTIFY
                   telemetryActiveChanged)

    Q_PROPERTY(bool pairingActive READ pairingActive NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerName READ pairingServerName NOTIFY stateChanged)
    Q_PROPERTY(QString pairingServerId READ pairingServerId NOTIFY stateChanged)

    Q_PROPERTY(dish::qml::SlotListModel* slotModel READ slotModel CONSTANT)
    Q_PROPERTY(dish::qml::SlotListModel* bindingModel READ bindingModel CONSTANT)
    Q_PROPERTY(dish::qml::ConnectionListModel* connectionModel READ connectionModel CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryModel* appLibraryModel READ appLibraryModel CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryModel* appLaunchersModel READ appLaunchersModel CONSTANT)

    Q_PROPERTY(int themeMode READ themeMode WRITE setThemeMode NOTIFY themeModeChanged)
    Q_PROPERTY(bool crashReportingEnabled READ crashReportingEnabled WRITE setCrashReportingEnabled
                   NOTIFY crashReportingChanged)
    Q_PROPERTY(bool hasCrashReport READ hasCrashReport NOTIFY crashReportChanged)
    Q_PROPERTY(bool runningInFlatpak READ runningInFlatpak CONSTANT)

    Q_PROPERTY(bool runInBackground READ runInBackground WRITE setRunInBackground NOTIFY
                   runInBackgroundChanged)
    Q_PROPERTY(bool startAtLogin READ startAtLogin WRITE setStartAtLogin NOTIFY startAtLoginChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool trayWatcherPresent READ trayWatcherPresent NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool startInBackground READ startInBackground CONSTANT)
    Q_PROPERTY(int windowWidth READ windowWidth CONSTANT)
    Q_PROPERTY(int windowHeight READ windowHeight CONSTANT)
    Q_PROPERTY(bool windowMaximized READ windowMaximized CONSTANT)

    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(int protocolVersion READ protocolVersion CONSTANT)
    Q_PROPERTY(bool udevRuleInstalled READ udevRuleInstalled NOTIFY udevRuleInstalledChanged)

    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(QString defaultDeviceName READ defaultDeviceName CONSTANT)
    Q_PROPERTY(qreal uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)

    Q_PROPERTY(QVariantList discoveredServers READ discoveredServers NOTIFY discoveredChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(bool discoveryActive READ discoveryActive NOTIFY discoveryActiveChanged)
    Q_PROPERTY(
        bool customConnectionBusy READ customConnectionBusy NOTIFY customConnectionStateChanged)
    Q_PROPERTY(QString customConnectionError READ customConnectionError NOTIFY
                   customConnectionStateChanged)
    Q_PROPERTY(bool editAddressBusy READ editAddressBusy NOTIFY editAddressStateChanged)
    Q_PROPERTY(QString editAddressError READ editAddressError NOTIFY editAddressStateChanged)

    Q_PROPERTY(QVariantList moonlightHosts READ moonlightHosts NOTIFY moonlightChanged)
    Q_PROPERTY(bool moonlightScanning READ moonlightScanning NOTIFY moonlightScanningChanged)
    Q_PROPERTY(bool moonlightPairingActive READ moonlightPairingActive NOTIFY moonlightChanged)
    Q_PROPERTY(QString moonlightPairingPin READ moonlightPairingPin NOTIFY moonlightChanged)
    Q_PROPERTY(QString moonlightPairingHost READ moonlightPairingHost NOTIFY moonlightChanged)
    Q_PROPERTY(int moonlightAutoType READ moonlightAutoType CONSTANT)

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
    Q_PROPERTY(int satellitePinDigits READ satellitePinDigits CONSTANT)

    Q_PROPERTY(bool emulateLoading READ emulateLoading NOTIFY emulateStateChanged)
    Q_PROPERTY(QString emulateError READ emulateError NOTIFY emulateStateChanged)
    Q_PROPERTY(bool emulateStale READ emulateStale NOTIFY emulateStateChanged)

    Q_PROPERTY(bool onboardingNeeded READ onboardingNeeded NOTIFY onboardingNeededChanged)

    Q_PROPERTY(QString donateSponsorsUrl READ donateSponsorsUrl CONSTANT)
    Q_PROPERTY(QString donateKofiUrl READ donateKofiUrl CONSTANT)
    Q_PROPERTY(QString donateBmacUrl READ donateBmacUrl CONSTANT)

    Q_PROPERTY(int slotCount READ slotCount NOTIFY stateChanged)
    Q_PROPERTY(QString defaultPadSlotId READ defaultPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(QString defaultUnboundPadSlotId READ defaultUnboundPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(int boundSlotCount READ boundSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int unboundBindableSlotCount READ unboundBindableSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int streamingSlotCount READ streamingSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int readyPcCount READ readyPcCount NOTIFY readyPcsChanged)
    Q_PROPERTY(QString firstReadyPcName READ firstReadyPcName NOTIFY readyPcsChanged)
    Q_PROPERTY(QString firstOnlineName READ firstOnlineName NOTIFY stateChanged)
    Q_PROPERTY(int foundCount READ foundCount NOTIFY discoveredChanged)
    Q_PROPERTY(QString keepAwakeReach READ keepAwakeReach NOTIFY stateChanged)
    Q_PROPERTY(bool keepAwakeLid READ keepAwakeLid NOTIFY stateChanged)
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

    Q_PROPERTY(
        int keepAwakeMode READ keepAwakeMode WRITE setKeepAwakeMode NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(int keepAwakeTimeoutMinutes READ keepAwakeTimeoutMinutes WRITE
                   setKeepAwakeTimeoutMinutes NOTIFY keepAwakePrefsChanged)
    Q_PROPERTY(bool keepDisplayAwake READ keepDisplayAwake WRITE setKeepDisplayAwake NOTIFY
                   keepAwakePrefsChanged)
    Q_PROPERTY(bool keepAwakeWithLidClosed READ keepAwakeWithLidClosed WRITE
                   setKeepAwakeWithLidClosed NOTIFY keepAwakePrefsChanged)

    Q_PROPERTY(bool bluetoothPresent READ bluetoothPresent NOTIFY bluetoothChanged)
    Q_PROPERTY(bool bluetoothEnabled READ bluetoothEnabled NOTIFY bluetoothChanged)

    Q_PROPERTY(bool applyInFlight READ applyInFlight NOTIFY applyChanged)
    Q_PROPERTY(QString applyConnectionState READ applyConnectionState NOTIFY applyChanged)
    Q_PROPERTY(QString applyDestinationState READ applyDestinationState NOTIFY applyChanged)
    Q_PROPERTY(int applyElapsedMs READ applyElapsedMs NOTIFY applyChanged)
    Q_PROPERTY(bool applyCancellable READ applyCancellable NOTIFY applyChanged)

    Q_PROPERTY(QString updatePhase READ updatePhase NOTIFY updateChanged)
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    Q_PROPERTY(QString updateErrorToken READ updateErrorToken NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotesUrl READ updateNotesUrl NOTIFY updateChanged)
    Q_PROPERTY(bool updateRequired READ updateRequired NOTIFY updateChanged)
    Q_PROPERTY(QDateTime updateLastCheck READ updateLastCheck NOTIFY updateChanged)
    Q_PROPERTY(bool updateChecksEnabled READ updateChecksEnabled WRITE setUpdateChecksEnabled NOTIFY
                   updatePrefsChanged)

    Q_PROPERTY(bool controllerDbChecksEnabled READ controllerDbChecksEnabled WRITE
                   setControllerDbChecksEnabled NOTIFY controllerDbChanged)
    Q_PROPERTY(QVariantMap controllerDb READ controllerDb NOTIFY controllerDbChanged)
    Q_PROPERTY(QString machineModel READ machineModel CONSTANT)
    Q_PROPERTY(QString osVersion READ osVersion CONSTANT)
    Q_PROPERTY(bool reportReady READ reportReady NOTIFY reportReadyChanged)
    Q_PROPERTY(QVariantMap controllerCapture READ controllerCapture NOTIFY controllerCaptureChanged)
    Q_PROPERTY(QVariantMap inputSnapshot READ inputSnapshot NOTIFY inputSnapshotChanged)
    Q_PROPERTY(QVariantMap stickTest READ stickTest NOTIFY stickTestChanged)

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
    Q_PROPERTY(int playWindowWidth READ playWindowWidth CONSTANT)
    Q_PROPERTY(int playWindowHeight READ playWindowHeight CONSTANT)
    Q_PROPERTY(bool handheldMode READ handheldMode NOTIFY handheldModeChanged)
    Q_PROPERTY(bool insideGamescope READ insideGamescope NOTIFY handheldModeChanged)
    Q_PROPERTY(bool singleWindowPlay READ singleWindowPlay NOTIFY handheldModeChanged)
    Q_PROPERTY(QString layoutMode READ layoutMode WRITE setLayoutMode NOTIFY handheldModeChanged)
    Q_PROPERTY(
        QString activeGamepadFamily READ activeGamepadFamily NOTIFY activeGamepadFamilyChanged)
    Q_PROPERTY(bool steamInstalledLocally READ steamInstalledLocally CONSTANT)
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
    Q_PROPERTY(QString playInputMode READ playInputMode NOTIFY screenStateChanged)
    Q_PROPERTY(bool clipboardSyncEnabled READ clipboardSyncEnabled WRITE setClipboardSyncEnabled
                   NOTIFY clipboardSyncChanged)

    // Test inspection counters
    Q_PROPERTY(int reverseRequestCalls READ reverseRequestCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int cancelReverseCalls READ cancelReverseCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int abandonPairingCalls READ abandonPairingCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int leaveStreamCalls READ leaveStreamCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int closeAppCalls READ closeAppCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int forceCloseAppCalls READ forceCloseAppCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int dismissStillRunningCalls READ dismissStillRunningCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(QString lastCloseAppId READ lastCloseAppId NOTIFY testMetricsChanged)
    Q_PROPERTY(QString lastForceCloseAppId READ lastForceCloseAppId NOTIFY testMetricsChanged)
    Q_PROPERTY(int liveApplyCalls READ liveApplyCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int saveForGameCalls READ saveForGameCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(int saveForPcCalls READ saveForPcCalls NOTIFY testMetricsChanged)
    Q_PROPERTY(QString lastPlayedAppId READ lastPlayedAppId NOTIFY testMetricsChanged)

  public:
    explicit QmlFlowApp(QObject* parent = nullptr) : QObject(parent) { testReset(); }

    // ── Test helpers called from tst_critical_flows.qml ──────────────────────
    Q_INVOKABLE void testReset() {
        deviceName_ = QStringLiteral("Linux Deck");
        pairingActive_ = false;
        pairingServerId_.clear();
        pairingServerName_.clear();
        reversePhase_ = QStringLiteral("idle");
        reversePin_.clear();
        reverseServerId_.clear();
        reverseServerName_.clear();
        reverseRemainingSec_ = 0;
        reverseRetryAfterSec_ = 0;
        pinCounter_ = 0;

        discovered_.clear();
        pairedIds_.clear();
        savedConnections_.clear();
        syncModels();

        playOpen_ = false;
        pointerLocked_ = false;
        playUi_.dismissAll(false);
        multiStreamStatesByPc_.clear();
        multiStreamSupportedIds_.clear();
        playPcId_.clear();
        playPcLabel_.clear();
        playAppId_.clear();
        playAppKind_.clear();
        playAppName_.clear();
        playStillRunning_ = false;
        playClosingApp_ = false;
        playMutedLocally_ = false;
        playSoundElsewhere_ = false;
        playDiagnosticKind_.clear();
        playReconfigureStatus_.clear();
        playReconfigureNotice_.clear();
        playTelemetryHudEnabled_ = false;
        playTelemetryHudMode_ = QStringLiteral("off");
        handheldMode_ = false;
        layoutMode_ = QStringLiteral("auto");
        playInputMode_ = QStringLiteral("game");
        clipboardSyncEnabled_ = false;

        globalSettings_ = dish::screen::StreamQuickSettings{};
        pcOverrides_.clear();
        gameOverrides_.clear();
        liveOverrides_ = dish::screen::StreamSettingsOverride{};
        appsByPc_.clear();
        favoritesByPc_.clear();
        boundLibraryPcId_.clear();
        appLibraryModel_.setSourceApps(QString(), QVariantList{});
        appLaunchersModel_.setSourceApps(QString(), QVariantList{});
        displayProbe_ = dish::screen::DisplayProbeSnapshot{
            .width = 2560,
            .height = 1440,
            .refreshHz = 165,
            .hdr10 = true,
            .chroma444Supported = false,
            .av1Supported = true,
            .hevcSupported = true,
        };

        reverseRequestCalls_ = 0;
        cancelReverseCalls_ = 0;
        abandonPairingCalls_ = 0;
        leaveStreamCalls_ = 0;
        closeAppCalls_ = 0;
        forceCloseAppCalls_ = 0;
        dismissStillRunningCalls_ = 0;
        lastCloseAppId_.clear();
        lastForceCloseAppId_.clear();
        liveApplyCalls_ = 0;
        saveForGameCalls_ = 0;
        saveForPcCalls_ = 0;
        lastPlayedAppId_.clear();

        emit stateChanged();
        emit discoveredChanged();
        emit reversePairingChanged();
        emit screenStateChanged();
        emit screenStatsChanged();
        emit playTelemetryHudEnabledChanged();
        emit streamQuickSettingsChanged();
        emit displayCapabilitiesChanged();
        emit deviceNameChanged();
        emit testMetricsChanged();
    }

    Q_INVOKABLE void testAddDiscoveredPc(const QString& id, const QString& name,
                                         const QString& ip) {
        QVariantMap row;
        row.insert(QStringLiteral("id"), id);
        row.insert(QStringLiteral("name"), name);
        row.insert(QStringLiteral("ip"), ip);
        row.insert(QStringLiteral("source"), QStringLiteral("mDNS"));
        row.insert(QStringLiteral("tier"), QStringLiteral("lan"));
        discovered_.append(row);
        emit discoveredChanged();
        emit stateChanged();
    }

    Q_INVOKABLE void testAddPairedPc(const QString& id, const QString& name, const QString& ip) {
        pairedIds_.insert(id);
        dish::composer::ConnectionRow row;
        row.id = id.toStdString();
        row.label = name.toStdString();
        row.ip = ip.toStdString();
        row.live = dish::reducer::UiLinkState::Connected;
        row.tier = dish::reducer::LinkTier::Fastest;
        row.compat = dish::reducer::ProtocolCompat::Current;
        row.maxControllers = 16;
        savedConnections_.push_back(row);
        for (qsizetype i = discovered_.size() - 1; i >= 0; --i) {
            if (discovered_[i].toMap().value(QStringLiteral("id")).toString() == id) {
                discovered_.removeAt(i);
            }
        }
        syncModels();
        emit stateChanged();
        emit discoveredChanged();
        emit readyPcsChanged();
    }

    Q_INVOKABLE void testTickReverseCountdown(int seconds) {
        if (reversePhase_ != QLatin1String("awaiting")) { return; }
        reverseRemainingSec_ = std::max(0, reverseRemainingSec_ - seconds);
        emit reversePairingChanged();
    }

    Q_INVOKABLE void testSetReverseDeclined() {
        reversePhase_ = QStringLiteral("declined");
        reverseRemainingSec_ = 0;
        reverseRetryAfterSec_ = 0;
        emit reversePairingChanged();
    }

    Q_INVOKABLE void testSetReverseWindowClosed() {
        reversePhase_ = QStringLiteral("windowclosed");
        reverseRemainingSec_ = 0;
        reverseRetryAfterSec_ = 0;
        emit reversePairingChanged();
    }

    Q_INVOKABLE void testSetReverseRateLimited(int retryAfterSec = 0) {
        reversePhase_ = QStringLiteral("ratelimited");
        reverseRemainingSec_ = 0;
        reverseRetryAfterSec_ = std::max(0, retryAfterSec);
        emit reversePairingChanged();
    }

    Q_INVOKABLE void testApproveReversePairing() {
        const QString id = reverseServerId_;
        const QString name = reverseServerName_;
        reversePhase_ = QStringLiteral("approved");
        reverseRemainingSec_ = 0;
        if (!id.isEmpty() && !pairedIds_.contains(id)) {
            testAddPairedPc(id, name.isEmpty() ? id : name, QStringLiteral("10.0.0.42"));
        }
        emit reversePairingChanged();
        emit pairingSucceeded();
    }

    Q_INVOKABLE void testOpenPlayWindow(const QString& appId, const QString& appName,
                                        bool isDesktop) {
        playOpen_ = true;
        playPcId_ = QStringLiteral("mid:den-1");
        playPcLabel_ = QStringLiteral("Den PC");
        playAppId_ = appId;
        playAppKind_ = isDesktop ? QStringLiteral("desktop") : QStringLiteral("steamBigPicture");
        playAppName_ = appName;
        playStillRunning_ = false;
        playClosingApp_ = false;
        playMutedLocally_ = false;
        emit screenStateChanged();
        emit screenStatsChanged();
    }

    Q_INVOKABLE void testSetStillRunning(bool on) {
        playStillRunning_ = on;
        playClosingApp_ = false;
        emit screenStateChanged();
    }

    Q_INVOKABLE void testSetAppsFor(const QString& pcId, const QVariantList& apps) {
        appsByPc_.insert(pcId, apps);
        if (boundLibraryPcId_ == pcId) { syncAppLibraryModels(); }
        emit screenStateChanged();
    }

    Q_INVOKABLE void testSetReconfigureState(const QString& status,
                                             const QString& notice = QString()) {
        playReconfigureStatus_ = status;
        playReconfigureNotice_ = notice;
        emit screenStateChanged();
    }

    Q_INVOKABLE void testSetDiagnostic(const QString& kind) {
        playDiagnosticKind_ = kind;
        emit screenStateChanged();
    }

    Q_INVOKABLE void testTriggerGamepadSecondary() { emit gamepadSecondary(); }
    Q_INVOKABLE void testTriggerGamepadTertiary() { emit gamepadTertiary(); }
    Q_INVOKABLE void testTriggerGamepadBack() { emit gamepadBack(); }
    Q_INVOKABLE void testTriggerPlayOverlayChord() { emit playOverlayChordTriggered(); }
    Q_INVOKABLE void testSetPointerLocked(bool locked) {
        if (pointerLocked_ == locked) { return; }
        pointerLocked_ = locked;
        emit pointerLockedChanged();
    }
    Q_INVOKABLE void testSetMultiStreamState(const QString& pcId, const QVariantMap& st) {
        multiStreamSupportedIds_.insert(pcId);
        multiStreamStatesByPc_.insert(pcId, st);
        emit screenStateChanged();
    }
    Q_INVOKABLE void testSetLightAppearance(bool light) {
        dish::ui::setActiveAppearance(
            light ? dish::ui::Appearance::Light : dish::ui::Appearance::Dark, false);
    }

    // ── Property getters ─────────────────────────────────────────────────────
    QString statusText() const { return QStringLiteral("Ready"); }
    QString summaryText() const { return QString(); }
    int onlineCount() const { return static_cast<int>(savedConnections_.size()); }
    int connectionCount() const { return static_cast<int>(savedConnections_.size()); }
    bool busy() const { return false; }

    int eventsPerSec() const { return 0; }
    int sendsPerSec() const { return 0; }
    qulonglong totalSent() const { return 0; }
    bool telemetryActive() const { return telemetryActive_; }
    Q_INVOKABLE void setTelemetryActive(bool active) {
        if (telemetryActive_ == active) { return; }
        telemetryActive_ = active;
        emit telemetryActiveChanged();
    }

    bool pairingActive() const { return pairingActive_; }
    QString pairingServerName() const { return pairingServerName_; }
    QString pairingServerId() const { return pairingServerId_; }

    dish::qml::SlotListModel* slotModel() { return &slotModel_; }
    dish::qml::SlotListModel* bindingModel() { return &bindingModel_; }
    dish::qml::ConnectionListModel* connectionModel() { return &connectionModel_; }
    dish::qml::AppLibraryModel* appLibraryModel() { return &appLibraryModel_; }
    dish::qml::AppLibraryModel* appLaunchersModel() { return &appLaunchersModel_; }

    int themeMode() const { return 1; }
    Q_INVOKABLE void setThemeMode(int) {}
    bool crashReportingEnabled() const { return false; }
    Q_INVOKABLE void setCrashReportingEnabled(bool) {}
    bool hasCrashReport() const { return false; }
    bool runningInFlatpak() const { return false; }
    bool runInBackground() const { return false; }
    Q_INVOKABLE void setRunInBackground(bool) {}
    bool startAtLogin() const { return false; }
    Q_INVOKABLE void setStartAtLogin(bool) {}
    bool trayAvailable() const { return false; }
    bool trayWatcherPresent() const { return false; }
    bool startInBackground() const { return false; }
    int windowWidth() const { return 1100; }
    int windowHeight() const { return 760; }
    bool windowMaximized() const { return false; }

    QString appVersion() const { return QStringLiteral("2.9.0"); }
    int protocolVersion() const { return 8; }
    bool udevRuleInstalled() const { return true; }

    QString deviceName() const { return deviceName_; }
    QString defaultDeviceName() const { return QStringLiteral("Linux Deck"); }
    Q_INVOKABLE void setDeviceName(const QString& name) {
        if (deviceName_ == name) { return; }
        deviceName_ = name.trimmed().isEmpty() ? defaultDeviceName() : name.trimmed();
        emit deviceNameChanged();
    }
    qreal uiScale() const { return 0.0; }
    Q_INVOKABLE void setUiScale(qreal) {}

    QVariantList discoveredServers() const { return discovered_; }
    bool scanning() const { return false; }
    bool discoveryActive() const { return false; }
    bool customConnectionBusy() const { return false; }
    QString customConnectionError() const { return QString(); }
    bool editAddressBusy() const { return false; }
    QString editAddressError() const { return QString(); }

    QVariantList moonlightHosts() const { return {}; }
    bool moonlightScanning() const { return false; }
    bool moonlightPairingActive() const { return false; }
    QString moonlightPairingPin() const { return QString(); }
    QString moonlightPairingHost() const { return QString(); }
    int moonlightAutoType() const { return 0xFF; }

    QString reversePairingPhase() const { return reversePhase_; }
    QString reversePairingPin() const { return reversePin_; }
    QString reversePairingServerName() const { return reverseServerName_; }
    QString reversePairingServerId() const { return reverseServerId_; }
    int reversePairingRemainingSec() const { return reverseRemainingSec_; }
    int reversePairingRetryAfterSec() const { return reverseRetryAfterSec_; }
    int satellitePinDigits() const { return 4; }

    bool emulateLoading() const { return false; }
    QString emulateError() const { return QString(); }
    bool emulateStale() const { return false; }
    bool onboardingNeeded() const { return false; }
    QString donateSponsorsUrl() const { return QStringLiteral("https://example.invalid"); }
    QString donateKofiUrl() const { return QStringLiteral("https://example.invalid"); }
    QString donateBmacUrl() const { return QStringLiteral("https://example.invalid"); }

    int slotCount() const { return 0; }
    QString defaultPadSlotId() const { return QString(); }
    QString defaultUnboundPadSlotId() const { return QString(); }
    int boundSlotCount() const { return 0; }
    int unboundBindableSlotCount() const { return 0; }
    int streamingSlotCount() const { return 0; }
    int readyPcCount() const { return static_cast<int>(savedConnections_.size()); }
    QString firstReadyPcName() const {
        return savedConnections_.empty() ? QString()
                                         : QString::fromStdString(savedConnections_.front().label);
    }
    QString firstOnlineName() const { return firstReadyPcName(); }
    int foundCount() const { return static_cast<int>(discovered_.size()); }
    QString keepAwakeReach() const { return QStringLiteral("off"); }
    bool keepAwakeLid() const { return false; }
    QString micIndicator() const { return QStringLiteral("hidden"); }
    bool railCollapsed() const { return railCollapsed_; }
    Q_INVOKABLE void setRailCollapsed(bool c) {
        if (railCollapsed_ == c) { return; }
        railCollapsed_ = c;
        emit railCollapsedChanged();
    }
    bool lightbarFollowGame() const { return true; }
    Q_INVOKABLE void setLightbarFollowGame(bool) {}
    bool globalMotionEnabled() const { return true; }
    Q_INVOKABLE void setGlobalMotionEnabled(bool) {}
    bool globalRumbleEnabled() const { return true; }
    Q_INVOKABLE void setGlobalRumbleEnabled(bool) {}
    bool globalTouchpadEnabled() const { return true; }
    Q_INVOKABLE void setGlobalTouchpadEnabled(bool) {}

    int keepAwakeMode() const { return 1; }
    Q_INVOKABLE void setKeepAwakeMode(int) {}
    int keepAwakeTimeoutMinutes() const { return 15; }
    Q_INVOKABLE void setKeepAwakeTimeoutMinutes(int) {}
    bool keepDisplayAwake() const { return false; }
    Q_INVOKABLE void setKeepDisplayAwake(bool) {}
    bool keepAwakeWithLidClosed() const { return false; }
    Q_INVOKABLE void setKeepAwakeWithLidClosed(bool) {}

    bool bluetoothPresent() const { return true; }
    bool bluetoothEnabled() const { return true; }
    bool applyInFlight() const { return false; }
    QString applyConnectionState() const { return QStringLiteral("done"); }
    QString applyDestinationState() const { return QStringLiteral("done"); }
    int applyElapsedMs() const { return 0; }
    bool applyCancellable() const { return false; }

    QString updatePhase() const { return QStringLiteral("upToDate"); }
    QString updateVersion() const { return QString(); }
    QString updateErrorToken() const { return QString(); }
    QString updateNotesUrl() const { return QString(); }
    bool updateRequired() const { return false; }
    QDateTime updateLastCheck() const { return QDateTime(); }
    bool updateChecksEnabled() const { return true; }
    Q_INVOKABLE void setUpdateChecksEnabled(bool) {}

    bool controllerDbChecksEnabled() const { return true; }
    Q_INVOKABLE void setControllerDbChecksEnabled(bool) {}
    QVariantMap controllerDb() const {
        return {{QStringLiteral("bundledVersion"), QStringLiteral("1")},
                {QStringLiteral("activeVersion"), QStringLiteral("1")},
                {QStringLiteral("source"), QStringLiteral("bundled")},
                {QStringLiteral("lastCheckAtMs"), 0},
                {QStringLiteral("lastCheckResult"), QString()},
                {QStringLiteral("checking"), false}};
    }
    QString machineModel() const { return QStringLiteral("Linux Test"); }
    QString osVersion() const { return QStringLiteral("Linux"); }
    bool reportReady() const { return true; }
    QVariantMap controllerCapture() const { return {}; }
    QVariantMap inputSnapshot() const { return {}; }
    QVariantMap stickTest() const { return {}; }

    // ── Play window & D-96 telemetry ─────────────────────────────────────────
    dish::qml::PlayUiController* playController() noexcept { return &playUi_; }
    QVariantList playCards() const { return {}; }
    QVariantList activeCastSessions() const { return {}; }
    bool playSurfaceOpen() const { return playOpen_; }
    bool hasActiveScreenOrSound() const { return playOpen_; }
    bool pointerLocked() const noexcept { return pointerLocked_; }
    Q_INVOKABLE bool togglePlayPointerLock(QObject*) {
        pointerLocked_ = !pointerLocked_;
        emit pointerLockedChanged();
        return pointerLocked_;
    }
    Q_INVOKABLE void releasePlayPointerLock() {
        if (pointerLocked_) {
            pointerLocked_ = false;
            emit pointerLockedChanged();
        }
    }
    Q_INVOKABLE void setPlayWindowIdleInhibit(QObject*, bool) {}
    Q_INVOKABLE void setPlayChromeInteractive(bool) {}
    Q_INVOKABLE void setMainWindowFocused(bool) {}
    Q_INVOKABLE bool supportsMultiStream(const QString& pcId) const {
        return multiStreamSupportedIds_.contains(pcId);
    }
    Q_INVOKABLE void refreshMultiStreamState(const QString&) {}
    Q_INVOKABLE QVariantMap multiStreamStateFor(const QString& pcId) const {
        return multiStreamStatesByPc_.value(pcId);
    }
    Q_INVOKABLE void joinExistingStream(const QString&, const QString&) {}
    Q_INVOKABLE void createVirtualStream(const QString&, const QString& = QString()) {}
    Q_INVOKABLE void createStreamOnPhysicalDisplay(const QString&, const QString&,
                                                   const QString& = QString()) {}
    Q_INVOKABLE void takeOverStream(const QString&, const QString&, const QString& = QString()) {}
    Q_INVOKABLE void leaveMultiStream(const QString&, bool = false) {}
    Q_INVOKABLE void setStreamInputPolicy(const QString&, const QString&, const QString&,
                                          const QString&) {}
    Q_INVOKABLE void setRosterPanicMute(const QString&, bool) {}
    Q_INVOKABLE void setCastOverlay(const QString&, const QString&) {}
    Q_INVOKABLE QString castOverlayModeFor(const QString&) const { return QStringLiteral("intro"); }
    Q_INVOKABLE QString screenCastTvName(const QString&) const { return {}; }
    Q_INVOKABLE bool screenCastSentBySelf(const QString&) const { return false; }
    QString playSurfaceConnectionId() const { return playPcId_; }
    QString playSurfaceTitle() const {
        return playAppName_.isEmpty() ? playPcLabel_
                                      : QStringLiteral("%1 · %2").arg(playAppName_, playPcLabel_);
    }
    QString playSurfaceStatus() const {
        if (playStillRunning_) { return QStringLiteral("%1 is still running.").arg(playAppName_); }
        return QString();
    }
    QString playSurfaceStats() const { return QStringLiteral("1920 × 1080 · 60 fps · 4 ms"); }
    QVariantMap playWindowState() const {
        QVariantMap m;
        m.insert(QStringLiteral("open"), playOpen_);
        m.insert(QStringLiteral("pcId"), playPcId_);
        m.insert(QStringLiteral("pcLabel"), playPcLabel_);
        m.insert(QStringLiteral("appId"), playAppId_);
        m.insert(QStringLiteral("appKind"), playAppKind_);
        m.insert(QStringLiteral("appName"), playAppName_);
        m.insert(QStringLiteral("title"), playSurfaceTitle());
        m.insert(QStringLiteral("appStarting"), false);
        m.insert(QStringLiteral("hasFirstFrame"), true);
        m.insert(QStringLiteral("viewerStalled"), false);
        m.insert(QStringLiteral("cannotCapture"), false);
        m.insert(QStringLiteral("closingApp"), playClosingApp_);
        m.insert(QStringLiteral("appStillRunning"), playStillRunning_);
        m.insert(QStringLiteral("stillRunningAppId"), playStillRunning_ ? playAppId_ : QString());
        m.insert(QStringLiteral("stillRunningAppName"),
                 playStillRunning_ ? playAppName_ : QString());
        m.insert(QStringLiteral("stillRunningTransient"), playStillRunning_);
        m.insert(QStringLiteral("soundFailedTransient"), false);
        m.insert(QStringLiteral("soundOffTransient"), false);
        m.insert(QStringLiteral("mutedLocally"), playMutedLocally_);
        m.insert(QStringLiteral("soundMuted"), playMutedLocally_);
        m.insert(QStringLiteral("soundElsewhere"), playSoundElsewhere_);
        m.insert(QStringLiteral("diagnosticKind"), playDiagnosticKind_);
        m.insert(QStringLiteral("reconfigureStatus"), playReconfigureStatus_);
        m.insert(QStringLiteral("reconfigureNotice"), playReconfigureNotice_);
        const QString soundAct =
            playMutedLocally_ ? QStringLiteral("unmute") : QStringLiteral("mute");
        m.insert(QStringLiteral("pillSoundAction"), soundAct);
        m.insert(QStringLiteral("soundAction"), soundAct);
        m.insert(QStringLiteral("showCloseApp"),
                 !playAppId_.isEmpty() && playAppKind_ != QLatin1String("desktop"));
        m.insert(QStringLiteral("hdrActive"), false);
        return m;
    }
    QVariantMap playTelemetryState() const {
        QVariantMap m;
        m.insert(QStringLiteral("line1"), QStringLiteral("1920x1080 \u00B7 60 fps"));
        m.insert(QStringLiteral("line2"), QStringLiteral("HEVC \u00B7 Virtual"));
        m.insert(QStringLiteral("line3"), QStringLiteral("12 ms \u00B7 RTT 2 ms \u00B7 dec 2 ms"));
        m.insert(QStringLiteral("line4"),
                 playMutedLocally_ ? QStringLiteral("18.4 Mbps \u00B7 0.0% loss \u00B7 Sound off")
                                   : QStringLiteral("18.4 Mbps \u00B7 0.0% loss \u00B7 Sound on"));
        return m;
    }
    bool playTelemetryHudEnabled() const { return playTelemetryHudEnabled_; }
    Q_INVOKABLE void setPlayTelemetryHudEnabled(bool enabled) {
        setPlayTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
    }
    QString playTelemetryHudMode() const { return playTelemetryHudMode_; }
    Q_INVOKABLE void setPlayTelemetryHudMode(const QString& mode) {
        const QString norm = (mode == QLatin1String("compact") || mode == QLatin1String("full"))
                                 ? mode
                                 : QStringLiteral("off");
        const bool nextEnabled = norm != QLatin1String("off");
        const bool modeMoved = norm != playTelemetryHudMode_;
        const bool enabledMoved = nextEnabled != playTelemetryHudEnabled_;
        playTelemetryHudMode_ = norm;
        playTelemetryHudEnabled_ = nextEnabled;
        if (modeMoved) { emit playTelemetryHudModeChanged(); }
        if (enabledMoved) { emit playTelemetryHudEnabledChanged(); }
    }
    bool handheldMode() const { return handheldMode_; }
    bool insideGamescope() const { return false; }
    bool singleWindowPlay() const { return handheldMode_; }
    QString layoutMode() const { return layoutMode_; }
    Q_INVOKABLE void setLayoutMode(const QString& mode) {
        layoutMode_ = mode;
        handheldMode_ = (mode == QLatin1String("handheld"));
        emit handheldModeChanged();
    }
    QString activeGamepadFamily() const { return QStringLiteral("xbox"); }
    bool steamInstalledLocally() const { return false; }
    Q_INVOKABLE QVariantMap installSteamShortcut() {
        return {{QStringLiteral("ok"), true}, {QStringLiteral("alreadyPresent"), false}};
    }
    Q_INVOKABLE void setPlayOverlayOpen(bool) {}
    QString resolvedAutoDisplaySummary() const {
        return QString::fromStdString(dish::screen::formatDisplayProbeSummary(displayProbe_));
    }
    QVariantMap displayCapabilities() const {
        return {
            {QStringLiteral("width"), displayProbe_.width},
            {QStringLiteral("height"), displayProbe_.height},
            {QStringLiteral("refreshHz"), displayProbe_.refreshHz},
            {QStringLiteral("hdr10"), displayProbe_.hdr10},
            {QStringLiteral("hdrCapable"), displayProbe_.hdr10},
            {QStringLiteral("chroma444Supported"), displayProbe_.chroma444Supported},
            {QStringLiteral("chroma444Capable"), displayProbe_.chroma444Supported},
            {QStringLiteral("av1Supported"), displayProbe_.av1Supported},
            {QStringLiteral("hevcSupported"), displayProbe_.hevcSupported},
            {QStringLiteral("pyrowaveSupported"), false},
            {QStringLiteral("summary"), resolvedAutoDisplaySummary()},
        };
    }
    QVariantMap streamQuickSettings() const {
        return playOpen_ ? liveStreamSettings() : globalStreamSettings();
    }
    QVariantMap globalStreamSettings() const { return settingsToMap(globalSettings_, {}, false); }
    QVariantMap liveStreamSettings() const {
        const auto pcOv =
            pcOverrides_.contains(playPcId_)
                ? std::optional<dish::screen::StreamSettingsOverride>(pcOverrides_.value(playPcId_))
                : std::nullopt;
        const QString gKey = gameKey(playPcId_, playAppId_);
        const auto gameOv =
            gameOverrides_.contains(gKey)
                ? std::optional<dish::screen::StreamSettingsOverride>(gameOverrides_.value(gKey))
                : std::nullopt;
        const auto liveOpt =
            liveOverrides_.isEmpty()
                ? std::nullopt
                : std::optional<dish::screen::StreamSettingsOverride>(liveOverrides_);
        const auto resolved = dish::screen::resolveStreamSettings(displayProbe_, globalSettings_,
                                                                  pcOv, gameOv, liveOpt);
        return settingsToMap(resolved.effective, liveOverrides_, !liveOverrides_.isEmpty());
    }
    Q_INVOKABLE void setStreamQuickSettings(const QVariantMap& patch) {
        if (playOpen_) {
            setLiveStreamSettings(patch);
        } else {
            setGlobalStreamSettings(patch);
        }
    }
    Q_INVOKABLE void resetStreamQuickSettings() {
        if (playOpen_) {
            resetLiveStreamSettings();
        } else {
            resetGlobalStreamSettings();
        }
    }
    Q_INVOKABLE void setGlobalStreamSettings(const QVariantMap& patch) {
        applyPatchToBase(globalSettings_, patch);
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE void resetGlobalStreamSettings() {
        globalSettings_ = dish::screen::StreamQuickSettings{};
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE QVariantMap pcStreamSettings(const QString& pcId) const {
        const auto ov = pcOverrides_.value(pcId);
        const auto opt =
            ov.isEmpty() ? std::nullopt : std::optional<dish::screen::StreamSettingsOverride>(ov);
        const auto resolved = dish::screen::resolveStreamSettings(displayProbe_, globalSettings_,
                                                                  opt, std::nullopt, std::nullopt);
        return settingsToMap(resolved.effective, ov, !ov.isEmpty());
    }
    Q_INVOKABLE void setPcStreamSettings(const QString& pcId, const QVariantMap& patch) {
        auto ov = pcOverrides_.value(pcId);
        applyPatchToOverride(ov, patch);
        if (ov.isEmpty()) {
            pcOverrides_.remove(pcId);
        } else {
            pcOverrides_.insert(pcId, ov);
        }
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE void resetPcStreamSettings(const QString& pcId) {
        pcOverrides_.remove(pcId);
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE bool hasPcStreamOverrides(const QString& pcId) const {
        return !pcOverrides_.value(pcId).isEmpty();
    }
    Q_INVOKABLE QVariantMap gameStreamSettings(const QString& pcId, const QString& appId) const {
        const auto pcOv = pcOverrides_.value(pcId);
        const auto gameOv = gameOverrides_.value(gameKey(pcId, appId));
        const auto pcOpt = pcOv.isEmpty()
                               ? std::nullopt
                               : std::optional<dish::screen::StreamSettingsOverride>(pcOv);
        const auto gameOpt = gameOv.isEmpty()
                                 ? std::nullopt
                                 : std::optional<dish::screen::StreamSettingsOverride>(gameOv);
        const auto resolved = dish::screen::resolveStreamSettings(displayProbe_, globalSettings_,
                                                                  pcOpt, gameOpt, std::nullopt);
        return settingsToMap(resolved.effective, gameOv, !gameOv.isEmpty());
    }
    Q_INVOKABLE void setGameStreamSettings(const QString& pcId, const QString& appId,
                                           const QVariantMap& patch) {
        const QString key = gameKey(pcId, appId);
        auto ov = gameOverrides_.value(key);
        applyPatchToOverride(ov, patch);
        if (ov.isEmpty()) {
            gameOverrides_.remove(key);
        } else {
            gameOverrides_.insert(key, ov);
        }
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE void resetGameStreamSettings(const QString& pcId, const QString& appId) {
        gameOverrides_.remove(gameKey(pcId, appId));
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE bool hasGameStreamOverrides(const QString& pcId, const QString& appId) const {
        return !gameOverrides_.value(gameKey(pcId, appId)).isEmpty();
    }
    Q_INVOKABLE void setLiveStreamSettings(const QVariantMap& patch) {
        ++liveApplyCalls_;
        applyPatchToOverride(liveOverrides_, patch);
        emit streamQuickSettingsChanged();
        emit testMetricsChanged();
    }
    Q_INVOKABLE void setLiveVideoSettings(const QVariantMap& patch) {
        setLiveStreamSettings(patch);
    }
    Q_INVOKABLE void setLiveAudioSettings(const QVariantMap& patch) {
        setLiveStreamSettings(patch);
    }
    Q_INVOKABLE void resetLiveStreamSettings() {
        liveOverrides_ = dish::screen::StreamSettingsOverride{};
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE void resetLiveVideoSettings() {
        liveOverrides_.resolution.reset();
        liveOverrides_.maxFps.reset();
        liveOverrides_.hdr.reset();
        liveOverrides_.maxBitrateKbps.reset();
        liveOverrides_.pacing.reset();
        liveOverrides_.codec.reset();
        liveOverrides_.chroma.reset();
        liveOverrides_.displayStrategy.reset();
        liveOverrides_.sessionMode.reset();
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE void resetLiveAudioSettings() {
        liveOverrides_.audioChannels.reset();
        liveOverrides_.soundStrategy.reset();
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE bool saveLiveSettingsForGame() {
        if (!playOpen_ || playPcId_.isEmpty() || playAppId_.isEmpty()) { return false; }
        ++saveForGameCalls_;
        const QString key = gameKey(playPcId_, playAppId_);
        auto ov = gameOverrides_.value(key);
        mergeOverride(ov, liveOverrides_);
        gameOverrides_.insert(key, ov);
        liveOverrides_ = dish::screen::StreamSettingsOverride{};
        emit streamQuickSettingsChanged();
        emit testMetricsChanged();
        return true;
    }
    Q_INVOKABLE bool saveLiveSettingsForPc() {
        if (!playOpen_ || playPcId_.isEmpty()) { return false; }
        ++saveForPcCalls_;
        auto ov = pcOverrides_.value(playPcId_);
        mergeOverride(ov, liveOverrides_);
        pcOverrides_.insert(playPcId_, ov);
        liveOverrides_ = dish::screen::StreamSettingsOverride{};
        emit streamQuickSettingsChanged();
        emit testMetricsChanged();
        return true;
    }
    Q_INVOKABLE bool saveLiveVideoForGame() { return saveLiveSettingsForGame(); }
    Q_INVOKABLE bool saveLiveVideoForPc() { return saveLiveSettingsForPc(); }
    Q_INVOKABLE bool saveLiveAudioForGame() { return saveLiveSettingsForGame(); }
    Q_INVOKABLE bool saveLiveAudioForPc() { return saveLiveSettingsForPc(); }
    Q_INVOKABLE void lowerBitrateForCongestion() {}
    Q_INVOKABLE void switchCodecToH264() {}
    Q_INVOKABLE bool wakePc(const QString&, const QString& = QString()) { return false; }
    Q_INVOKABLE bool putPcToSleep(const QString&) { return false; }
    Q_INVOKABLE bool canWakePc(const QString&) const { return false; }
    Q_INVOKABLE bool isWakingPc(const QString&) const { return false; }
    QString playInputMode() const { return playInputMode_; }
    Q_INVOKABLE void setPlayInputMode(const QString& mode) {
        playInputMode_ = mode;
        emit screenStateChanged();
    }
    Q_INVOKABLE void togglePlayInputMode() {
        playInputMode_ = playInputMode_ == QLatin1String("desktop") ? QStringLiteral("game")
                                                                    : QStringLiteral("desktop");
        emit screenStateChanged();
    }
    bool clipboardSyncEnabled() const { return clipboardSyncEnabled_; }
    Q_INVOKABLE void setClipboardSyncEnabled(bool enabled) {
        clipboardSyncEnabled_ = enabled;
        emit clipboardSyncChanged();
    }
    Q_INVOKABLE void sendPlayKeyEvent(int, int, bool, bool = false, int = 0) {}
    Q_INVOKABLE void sendPlayTextCommit(const QString&) {}
    Q_INVOKABLE void sendPlayClipboard() {}
    Q_INVOKABLE void sendPlayPointerAbs(double, double, int, int = 0, int = 0) {}
    Q_INVOKABLE void sendPlayPointerRel(int, int, int, int = 0, int = 0) {}
    Q_INVOKABLE void sendPlayMouseButton(int, bool, int = 1) {}
    Q_INVOKABLE void sendPlaySpecialKey(const QString&) {}
    Q_INVOKABLE void sendPlayGuideButton(const QString& = QString()) {}
    Q_INVOKABLE void releaseAllPlayKeys() {}
    Q_INVOKABLE void bindAppLibraryPc(const QString& pcId) {
        boundLibraryPcId_ = pcId;
        appLibraryModel_.setLocalFavorites(favoritesByPc_.value(pcId));
        appLaunchersModel_.setLocalFavorites(favoritesByPc_.value(pcId));
        syncAppLibraryModels();
    }
    Q_INVOKABLE void toggleAppFavorite(const QString& pcId, const QString& appId) {
        auto favs = favoritesByPc_.value(pcId);
        if (favs.contains(appId)) {
            favs.remove(appId);
        } else {
            favs.insert(appId);
        }
        favoritesByPc_.insert(pcId, favs);
        if (pcId == boundLibraryPcId_) {
            appLibraryModel_.setLocalFavorites(favs);
            appLaunchersModel_.setLocalFavorites(favs);
        }
    }
    Q_INVOKABLE bool isAppFavorite(const QString& pcId, const QString& appId) const {
        return favoritesByPc_.value(pcId).contains(appId);
    }
    Q_INVOKABLE void refreshAppLibrary(const QString&) {}
    Q_INVOKABLE bool isAppLibraryScanning(const QString&) const { return false; }
    Q_INVOKABLE QVariantList allAppsFor(const QString& pcId) const { return appsByPc_.value(pcId); }
    Q_INVOKABLE void requestAppArt(const QString&, const QString&,
                                   const QString& = QStringLiteral("cover")) {}
    Q_INVOKABLE void playMoonlightApp(const QString&, const QString& appId,
                                      const QString& = QString()) {
        lastPlayedAppId_ = appId;
        emit testMetricsChanged();
    }
    Q_INVOKABLE void openMoonlightWebUi(const QString&) {}
    Q_INVOKABLE QString moonlightVendorLabel(const QString&) const {
        return QStringLiteral("Sunshine");
    }
    Q_INVOKABLE void probeAndConnectAddress(const QString&, const QString& = QStringLiteral("auto"),
                                            int = 0, const QString& = QString()) {}
    Q_INVOKABLE QString resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                                bool isFullScreen) const {
        switch (dish::screen::resolvePlayEscape(confirmOpen, overlayOpen, isFullScreen)) {
        case dish::screen::PlayEscapeAction::CloseDialog:
            return QStringLiteral("closeDialog");
        case dish::screen::PlayEscapeAction::DismissOverlay:
            return QStringLiteral("dismissOverlay");
        case dish::screen::PlayEscapeAction::ExitFullScreen:
            return QStringLiteral("exitFullScreen");
        case dish::screen::PlayEscapeAction::SummonOverlay:
            return QStringLiteral("summonOverlay");
        }
        return QStringLiteral("summonOverlay");
    }
    int playWindowWidth() const { return 1280; }
    int playWindowHeight() const { return 720; }

    // ── Metrics getters ──────────────────────────────────────────────────────
    int reverseRequestCalls() const { return reverseRequestCalls_; }
    int cancelReverseCalls() const { return cancelReverseCalls_; }
    int abandonPairingCalls() const { return abandonPairingCalls_; }
    int leaveStreamCalls() const { return leaveStreamCalls_; }
    int closeAppCalls() const { return closeAppCalls_; }
    int forceCloseAppCalls() const { return forceCloseAppCalls_; }
    int dismissStillRunningCalls() const { return dismissStillRunningCalls_; }
    QString lastCloseAppId() const { return lastCloseAppId_; }
    QString lastForceCloseAppId() const { return lastForceCloseAppId_; }
    int liveApplyCalls() const { return liveApplyCalls_; }
    int saveForGameCalls() const { return saveForGameCalls_; }
    int saveForPcCalls() const { return saveForPcCalls_; }
    QString lastPlayedAppId() const { return lastPlayedAppId_; }

    // ── Invokables used across pages ─────────────────────────────────────────
    Q_INVOKABLE void setDiscoverySurfaceActive(bool) {}
    Q_INVOKABLE void rescanAll() {}
    Q_INVOKABLE void startDiscovery() {}
    Q_INVOKABLE void scanMoonlight() {}
    Q_INVOKABLE void clearPairingTarget() {
        pairingActive_ = false;
        emit stateChanged();
    }
    Q_INVOKABLE void requestReversePairing(const QString& serverId) {
        ++reverseRequestCalls_;
        static constexpr std::array<const char*, 4> kPins = {"4821", "9173", "3056", "7642"};
        const QString nextPin = QString::fromLatin1(kPins[pinCounter_ % kPins.size()]);
        ++pinCounter_;
        reverseServerId_ = serverId;
        reverseServerName_ = nameForServerId(serverId);
        reversePin_ = nextPin;
        reversePhase_ = QStringLiteral("awaiting");
        reverseRemainingSec_ = 120;
        reverseRetryAfterSec_ = 0;
        emit reversePairingChanged();
        emit testMetricsChanged();
    }
    Q_INVOKABLE void cancelReversePairing() {
        ++cancelReverseCalls_;
        reversePhase_ = QStringLiteral("idle");
        reversePin_.clear();
        reverseServerId_.clear();
        reverseServerName_.clear();
        reverseRemainingSec_ = 0;
        reverseRetryAfterSec_ = 0;
        emit reversePairingChanged();
        emit testMetricsChanged();
    }
    Q_INVOKABLE void abandonPairing(const QString& /*serverId*/) {
        ++abandonPairingCalls_;
        reversePhase_ = QStringLiteral("idle");
        reversePin_.clear();
        reverseServerId_.clear();
        reverseServerName_.clear();
        reverseRemainingSec_ = 0;
        reverseRetryAfterSec_ = 0;
        emit reversePairingChanged();
        emit testMetricsChanged();
    }
    Q_INVOKABLE void pairByServerId(const QString& serverId, const QString& pin) {
        if (pin == QStringLiteral("9999")) {
            testApproveReversePairing();
            return;
        }
        // Wrong Path A PIN MUST NOT cancel Path B countdown or phase.
        emit pairingFailed(serverId, QStringLiteral("wrongPin"));
    }
    Q_INVOKABLE bool isPairingInFlight(const QString&) const { return false; }

    Q_INVOKABLE void pairMoonlight(const QString&) {}
    Q_INVOKABLE void cancelMoonlightPairing() {}
    Q_INVOKABLE void probeMoonlightHost(const QString&) {}
    Q_INVOKABLE void refreshMoonlightApps(const QString&) {}
    Q_INVOKABLE QVariantList moonlightApps(const QString&) const { return {}; }
    Q_INVOKABLE void setMoonlightApp(const QString&, const QString&, const QString&) {}
    Q_INVOKABLE void quitMoonlightApp(const QString&) {}
    Q_INVOKABLE QVariantMap moonlightSession(const QString&, const QString&) const { return {}; }
    Q_INVOKABLE QString moonlightBoundHost(const QString&) const { return QString(); }
    Q_INVOKABLE int moonlightBindingType(const QString&, const QString&) const { return 0xFF; }
    Q_INVOKABLE int moonlightResolvedType(const QString&, int t) const { return t; }

    Q_INVOKABLE QVariantList savedConnectionCards(bool /*availableOnly*/) const {
        QVariantList out;
        for (const auto& c : savedConnections_) {
            const QString id = QString::fromStdString(c.id);
            const QString label = QString::fromStdString(c.label);
            const QString ip = QString::fromStdString(c.ip);
            const bool isLive = c.live == dish::reducer::UiLinkState::Connected;
            QVariantMap row;
            row.insert(QStringLiteral("pcKey"), QStringLiteral("sat:") + id);
            row.insert(QStringLiteral("kind"), QStringLiteral("satellite"));
            row.insert(QStringLiteral("connectionId"), id);
            row.insert(QStringLiteral("label"), label);
            row.insert(QStringLiteral("ip"), ip);
            row.insert(QStringLiteral("liveLink"), isLive);
            row.insert(QStringLiteral("linkState"), QStringLiteral("live"));
            row.insert(QStringLiteral("dotColor"), QStringLiteral("success"));
            row.insert(QStringLiteral("chip"), QStringLiteral("online"));
            row.insert(QStringLiteral("latencyText"), QStringLiteral("2 ms"));
            row.insert(QStringLiteral("maxControllers"), c.maxControllers);
            row.insert(QStringLiteral("yourSlots"), 0);
            row.insert(QStringLiteral("otherSlots"), 0);
            row.insert(QStringLiteral("updateReady"), false);
            row.insert(QStringLiteral("sessionFailure"), QString());
            row.insert(QStringLiteral("pointerRefused"), false);
            row.insert(QStringLiteral("mouseControlState"), QStringLiteral("granted"));
            row.insert(QStringLiteral("uuid"), QString());
            row.insert(QStringLiteral("address"), ip);
            row.insert(QStringLiteral("paired"), true);
            row.insert(QStringLiteral("discovered"), true);
            row.insert(QStringLiteral("link"), QStringLiteral("live"));
            row.insert(QStringLiteral("appName"), QString());
            out.append(row);
        }
        return out;
    }

    Q_INVOKABLE QVariantMap connectionDetail(const QString& connectionId) const {
        QVariantMap m;
        for (const auto& c : savedConnections_) {
            const QString id = QString::fromStdString(c.id);
            if (id == connectionId) {
                const bool isLive = c.live == dish::reducer::UiLinkState::Connected;
                m.insert(QStringLiteral("exists"), true);
                m.insert(QStringLiteral("connectionId"), id);
                m.insert(QStringLiteral("kind"), QStringLiteral("satellite"));
                m.insert(QStringLiteral("label"), QString::fromStdString(c.label));
                m.insert(QStringLiteral("address"), QString::fromStdString(c.ip));
                m.insert(QStringLiteral("paired"), true);
                m.insert(QStringLiteral("live"), isLive);
                m.insert(QStringLiteral("linkState"), QStringLiteral("live"));
                m.insert(QStringLiteral("chip"), QStringLiteral("online"));
                m.insert(QStringLiteral("dotColor"), QStringLiteral("success"));
                m.insert(QStringLiteral("maxControllers"), c.maxControllers);
                m.insert(QStringLiteral("yourSlots"), 0);
                m.insert(QStringLiteral("otherSlots"), 0);
                return m;
            }
        }
        for (const QVariant& v : discovered_) {
            const QVariantMap d = v.toMap();
            if (d.value(QStringLiteral("id")).toString() == connectionId) {
                m.insert(QStringLiteral("exists"), true);
                m.insert(QStringLiteral("connectionId"), connectionId);
                m.insert(QStringLiteral("kind"), QStringLiteral("satellite"));
                m.insert(QStringLiteral("label"), d.value(QStringLiteral("name")).toString());
                m.insert(QStringLiteral("address"), d.value(QStringLiteral("ip")).toString());
                m.insert(QStringLiteral("paired"), false);
                m.insert(QStringLiteral("live"), false);
                m.insert(QStringLiteral("linkState"), QStringLiteral("found"));
                m.insert(QStringLiteral("chip"), QStringLiteral("found"));
                m.insert(QStringLiteral("dotColor"), QStringLiteral("muted"));
                m.insert(QStringLiteral("maxControllers"), 16);
                m.insert(QStringLiteral("yourSlots"), 0);
                m.insert(QStringLiteral("otherSlots"), 0);
                return m;
            }
        }
        m.insert(QStringLiteral("exists"), false);
        return m;
    }

    Q_INVOKABLE QVariantMap screenSectionFor(const QString&) const {
        return {{QStringLiteral("visible"), false}};
    }
    Q_INVOKABLE QVariantList carriedPads(const QString&) const { return {}; }
    Q_INVOKABLE QVariantList liveSessionEntries() const { return {}; }
    Q_INVOKABLE QVariantMap directOffer() const { return {{QStringLiteral("visible"), false}}; }
    Q_INVOKABLE QVariantMap slotDetail(const QString& slotId) const {
        if (slotId == QStringLiteral("pad-1")) {
            return {{QStringLiteral("exists"), true},
                    {QStringLiteral("slotId"), slotId},
                    {QStringLiteral("name"), QStringLiteral("DualSense")},
                    {QStringLiteral("bindable"), true},
                    {QStringLiteral("bound"), false},
                    {QStringLiteral("bluetooth"), false},
                    {QStringLiteral("usbDirect"), false},
                    {QStringLiteral("pathSupported"), true},
                    {QStringLiteral("desiredPath"), QStringLiteral("standard")}};
        }
        return {{QStringLiteral("exists"), false}};
    }
    Q_INVOKABLE QVariantMap smartBindingDefault(const QString&) const {
        return {{QStringLiteral("hasSelection"), false}};
    }
    Q_INVOKABLE int hostBoundSlotCount(const QString&) const { return 0; }
    Q_INVOKABLE int hostSlotCapacityFor(const QString&) const { return 16; }
    Q_INVOKABLE QString displacedSlotName(const QString&) const { return QString(); }
    Q_INVOKABLE bool hasRememberedTypeForHost(const QString&, const QString&) const {
        return false;
    }
    Q_INVOKABLE void refreshEmulateForHost(const QString&, bool = false) {}
    Q_INVOKABLE QVariantList emulateTypesForHost(const QString&) const { return {}; }
    Q_INVOKABLE int emulateCurrentTypeForHost(const QString&, const QString&) const { return 0; }
    Q_INVOKABLE bool motionEnabledFor(const QString&) const { return true; }
    Q_INVOKABLE bool rumbleEnabledFor(const QString&) const { return true; }
    Q_INVOKABLE bool micEnabledFor(const QString&) const { return false; }
    Q_INVOKABLE bool speakerEnabledFor(const QString&) const { return true; }
    Q_INVOKABLE QString steamTrackpadsFor(const QString&) const { return QStringLiteral("none"); }
    Q_INVOKABLE QVariantList canonicalCapabilitiesForCandidate(const QString&, int, const QString&,
                                                               const QString&, const QString&, bool,
                                                               bool, int, bool, bool) const {
        return {};
    }
    Q_INVOKABLE QVariantList capabilityForCandidate(const QString&, int, const QString&,
                                                    const QString&, const QString&, bool, bool, int,
                                                    bool, bool) const {
        return {};
    }
    Q_INVOKABLE QVariantMap bindingFeatures(const QString&) const { return {}; }
    Q_INVOKABLE QString touchpadModeFor(const QString&) const { return QStringLiteral("pad"); }
    Q_INVOKABLE void setTouchpadMode(const QString&, const QString&) {}
    Q_INVOKABLE void setMotionEnabled(const QString&, bool) {}
    Q_INVOKABLE void setRumbleEnabled(const QString&, bool) {}
    Q_INVOKABLE void setLightbarEnabled(const QString&, bool) {}
    Q_INVOKABLE void setMicEnabled(const QString&, bool) {}
    Q_INVOKABLE void setSpeakerEnabled(const QString&, bool) {}
    Q_INVOKABLE void applyBinding(const QString&, const QString&, int, const QString&, bool, bool,
                                  int, bool, bool) {}
    Q_INVOKABLE void cancelApply() {}
    Q_INVOKABLE void unbindSlot(const QString&) {}
    Q_INVOKABLE void disconnectConnection(const QString&) {}
    Q_INVOKABLE void reconnectConnection(const QString&) {}
    Q_INVOKABLE void forgetConnection(const QString&) {}
    Q_INVOKABLE void forgetMoonlight(const QString&) {}
    Q_INVOKABLE void reconnectAllDisconnected() {}
    Q_INVOKABLE void toggleAllMics() {}
    Q_INVOKABLE void copyToClipboard(const QString&) const {}
    Q_INVOKABLE void openExternalUrl(const QString&) {}
    Q_INVOKABLE void checkForUpdatesNow() {}
    Q_INVOKABLE void skipUpdate() {}
    Q_INVOKABLE void openReleaseNotes() {}
    Q_INVOKABLE void checkControllerDbNow() {}
    Q_INVOKABLE void refreshBluetoothState() {}
    Q_INVOKABLE void refreshUdevRuleState() {}
    Q_INVOKABLE void openBluetoothSettings() {}
    Q_INVOKABLE void clearCustomConnectionState() {}
    Q_INVOKABLE void cancelCustomConnection() {}
    Q_INVOKABLE bool addCustomConnection(const QString&, const QString& = QStringLiteral("auto"),
                                         const QString& = QString(), int = 0) {
        return false;
    }
    Q_INVOKABLE void clearEditConnectionAddressState() {}
    Q_INVOKABLE void cancelEditConnectionAddress() {}
    Q_INVOKABLE bool editConnectionAddress(const QString&, const QString&, int = 0,
                                           const QString& = QString()) {
        return false;
    }
    Q_INVOKABLE void triggerToastAction(const QString&) {}

    // Play window invokables
    Q_INVOKABLE QVariantMap clampedPlayWindowSize(int, int) const {
        return {{QStringLiteral("width"), 960}, {QStringLiteral("height"), 540}};
    }
    Q_INVOKABLE void savePlayWindowSize(int, int) {}
    Q_INVOKABLE void activateWindow(QObject*, const QString& = QString()) {}
    Q_INVOKABLE void preparePlayWindowFormat(QObject*, bool) {}
    Q_INVOKABLE void setActivePlayWindow(QObject*) {}
    Q_INVOKABLE void setPlaySurfaceVisible(bool) {}
    Q_INVOKABLE void cancelPendingPlay(const QString&) {}
    Q_INVOKABLE void refreshScreenTargets(const QString&) {}
    Q_INVOKABLE void playScreenApp(const QString&, const QString& appId) {
        lastPlayedAppId_ = appId;
        emit testMetricsChanged();
    }
    Q_INVOKABLE void showScreenHere(const QString&) {}
    Q_INVOKABLE void showScreenOn(const QString&, const QString&) {}
    Q_INVOKABLE void stopScreen(const QString&) {}
    Q_INVOKABLE void toggleSoundHere(const QString&) {}
    Q_INVOKABLE void setScreenSoundRoute(const QString&, const QString& route) {
        playMutedLocally_ = (route == QLatin1String("none") || route == QLatin1String("off") ||
                             route == QLatin1String("pc_only"));
        emit screenStateChanged();
        emit screenStatsChanged();
    }
    Q_INVOKABLE void setScreenSoundLocalMuted(const QString&, bool muted) {
        playMutedLocally_ = muted;
        emit screenStateChanged();
        emit screenStatsChanged();
    }
    Q_INVOKABLE void closeScreenApp(const QString&, const QString& appId) {
        ++closeAppCalls_;
        lastCloseAppId_ = appId;
        playClosingApp_ = true;
        emit screenStateChanged();
        emit testMetricsChanged();
    }
    Q_INVOKABLE void forceCloseScreenApp(const QString&, const QString& appId) {
        ++forceCloseAppCalls_;
        lastForceCloseAppId_ = appId;
        playStillRunning_ = false;
        playClosingApp_ = false;
        playOpen_ = false;
        emit screenStateChanged();
        emit testMetricsChanged();
    }
    Q_INVOKABLE void dismissStillRunningBanner(const QString&) {
        ++dismissStillRunningCalls_;
        playStillRunning_ = false;
        emit screenStateChanged();
        emit testMetricsChanged();
    }
    Q_INVOKABLE void leavePlaySurface() {
        ++leaveStreamCalls_;
        playOpen_ = false;
        emit screenStateChanged();
        emit testMetricsChanged();
    }

  signals:
    void stateChanged();
    void slotRatesChanged();
    void telemetryChanged();
    void telemetryActiveChanged();
    void errorMessage(const QString& message);
    void toastRequested(const QString& message, const QString& severity, const QString& actionLabel,
                        const QString& actionToken);
    void themeModeChanged();
    void crashReportingChanged();
    void crashReportChanged();
    void onboardingNeededChanged();
    void runInBackgroundChanged();
    void startAtLoginChanged();
    void trayAvailableChanged();
    void showWindowRequested(const QString& activationToken = QString());
    void quitRequested(const QString& activationToken = QString());
    void deepLinkRequested(const QVariantMap& route, const QString& activationToken = QString());
    void discoveredChanged();
    void moonlightChanged();
    void moonlightScanningChanged();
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
    void lightbarChanged();
    void globalFeaturesChanged();
    void keepAwakePrefsChanged();
    void pairingSucceeded();
    void rawInputCaptured(const QString& slotId, int kind, int index, int value);
    void bluetoothChanged();
    void udevRuleInstalledChanged();
    void applyChanged();
    void applyFinished(bool ok, const QString& reasonToken, bool directFellBack);
    void pairingFailed(const QString& serverId, const QString& reasonToken);
    void updateChanged();
    void updatePrefsChanged();
    void updateNotice(const QString& token, const QString& version);
    void diagnosticsLogChanged();
    void diagnosticsHostsChanged();
    void inputSnapshotChanged();
    void stickTestChanged();
    void controllerDbChanged();
    void testOutcomesChanged();
    void benchChanged();
    void diagnosticsMailHandedOff(bool viaMailClient, const QString& fileName);
    void reportReadyChanged();
    void controllerCaptureChanged();
    void screenStateChanged();
    void screenStatsChanged();
    void playTelemetryHudEnabledChanged();
    void playTelemetryHudModeChanged();
    void handheldModeChanged();
    void activeGamepadFamilyChanged();
    void streamQuickSettingsChanged();
    void displayCapabilitiesChanged();
    void clipboardSyncChanged();
    void gamepadNavigate(const QString& dir);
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
    void testMetricsChanged();

  private:
    static QString gameKey(const QString& pcId, const QString& appId) {
        return pcId + QLatin1Char('\x1f') + appId;
    }

    QVariantMap settingsToMap(const dish::screen::StreamQuickSettings& s,
                              const dish::screen::StreamSettingsOverride& ov,
                              bool hasOverrides) const {
        QVariantMap customFields;
        customFields.insert(QStringLiteral("resolution"), ov.resolution.has_value());
        customFields.insert(QStringLiteral("maxFps"), ov.maxFps.has_value());
        customFields.insert(QStringLiteral("hdr"), ov.hdr.has_value());
        customFields.insert(QStringLiteral("maxBitrateKbps"), ov.maxBitrateKbps.has_value());
        customFields.insert(QStringLiteral("pacing"), ov.pacing.has_value());
        customFields.insert(QStringLiteral("codec"), ov.codec.has_value());
        customFields.insert(QStringLiteral("chroma"), ov.chroma.has_value());
        customFields.insert(QStringLiteral("audioChannels"), ov.audioChannels.has_value());
        customFields.insert(QStringLiteral("soundStrategy"), ov.soundStrategy.has_value());
        customFields.insert(QStringLiteral("displayStrategy"), ov.displayStrategy.has_value());
        customFields.insert(QStringLiteral("sessionMode"), ov.sessionMode.has_value());
        const auto support = dish::screen::computeStreamOptionSupport(
            displayProbe_, dish::screen::HostStreamCapabilitySummary{}, s.displayStrategy, false);
        QVariantMap allowedOptions;
        allowedOptions.insert(QStringLiteral("codec"),
                              QVariantMap{{QStringLiteral("auto"), true},
                                          {QStringLiteral("av1"), support.codecAv1},
                                          {QStringLiteral("hevc"), support.codecHevc},
                                          {QStringLiteral("h264"), support.codecH264},
                                          {QStringLiteral("pyrowave"), support.codecPyrowave}});
        allowedOptions.insert(
            QStringLiteral("chroma"),
            QVariantMap{{QStringLiteral("420"), true}, {QStringLiteral("444"), support.chroma444}});
        return {
            {QStringLiteral("resolution"),
             QString::fromLatin1(dish::screen::resolutionPresetWireToken(s.resolution).data())},
            {QStringLiteral("maxWidth"), s.maxWidth},
            {QStringLiteral("maxHeight"), s.maxHeight},
            {QStringLiteral("maxFps"), s.maxFps},
            {QStringLiteral("maxBitrateKbps"), s.maxBitrateKbps},
            {QStringLiteral("hdr"),
             QString::fromLatin1(dish::screen::hdrPreferenceWireToken(s.hdr).data())},
            {QStringLiteral("pacing"),
             QString::fromLatin1(dish::screen::pacingModeWireToken(s.pacing).data())},
            {QStringLiteral("codec"),
             QString::fromLatin1(dish::screen::codecPreferenceWireToken(s.codec).data())},
            {QStringLiteral("chroma"),
             QString::fromLatin1(dish::screen::chromaWireToken(s.chroma).data())},
            {QStringLiteral("audioChannels"), s.audioChannels},
            {QStringLiteral("soundStrategy"),
             QString::fromLatin1(dish::screen::soundStrategyWireToken(s.soundStrategy).data())},
            {QStringLiteral("displayStrategy"),
             QString::fromLatin1(dish::screen::displayStrategyWireToken(s.displayStrategy).data())},
            {QStringLiteral("sessionMode"),
             QString::fromLatin1(dish::screen::sessionModeWireToken(s.sessionMode).data())},
            {QStringLiteral("isAuto"), s.isDefaultAuto()},
            {QStringLiteral("hasOverrides"), hasOverrides},
            {QStringLiteral("customFields"), customFields},
            {QStringLiteral("allowedOptions"), allowedOptions},
        };
    }

    static void applyPatchToBase(dish::screen::StreamQuickSettings& s, const QVariantMap& patch) {
        if (patch.contains(QStringLiteral("resolution"))) {
            s.resolution = dish::screen::parseResolutionPreset(
                patch.value(QStringLiteral("resolution")).toString().toStdString());
            s.syncDimensionsFromPreset();
        }
        if (patch.contains(QStringLiteral("maxFps"))) {
            s.maxFps = patch.value(QStringLiteral("maxFps")).toInt();
        }
        if (patch.contains(QStringLiteral("hdr"))) {
            s.hdr = dish::screen::parseHdrPreference(
                patch.value(QStringLiteral("hdr")).toString().toStdString());
        }
        if (patch.contains(QStringLiteral("maxBitrateKbps"))) {
            s.maxBitrateKbps = patch.value(QStringLiteral("maxBitrateKbps")).toInt();
        }
        if (patch.contains(QStringLiteral("pacing"))) {
            s.pacing = dish::screen::parsePacingMode(
                patch.value(QStringLiteral("pacing")).toString().toStdString());
        }
        if (patch.contains(QStringLiteral("codec"))) {
            s.codec = dish::screen::parseCodecPreference(
                patch.value(QStringLiteral("codec")).toString().toStdString());
        }
        if (patch.contains(QStringLiteral("chroma"))) {
            s.chroma = dish::screen::parseChromaSubsampling(
                patch.value(QStringLiteral("chroma")).toString().toStdString());
        }
        if (patch.contains(QStringLiteral("audioChannels"))) {
            s.audioChannels = patch.value(QStringLiteral("audioChannels")).toInt();
        }
        if (patch.contains(QStringLiteral("soundStrategy"))) {
            s.soundStrategy = dish::screen::parseSoundStrategy(
                patch.value(QStringLiteral("soundStrategy")).toString().toStdString());
        }
        if (patch.contains(QStringLiteral("displayStrategy"))) {
            s.displayStrategy = dish::screen::parseDisplayStrategy(
                patch.value(QStringLiteral("displayStrategy")).toString().toStdString());
        }
        if (patch.contains(QStringLiteral("sessionMode"))) {
            s.sessionMode = dish::screen::parseSessionModePreference(
                patch.value(QStringLiteral("sessionMode")).toString().toStdString());
        }
        s.clamp();
    }

    static void applyPatchToOverride(dish::screen::StreamSettingsOverride& ov,
                                     const QVariantMap& patch) {
        const auto isInherit = [&](const QString& key) {
            return patch.value(key).toString() == QLatin1String("__inherit__");
        };
        if (patch.contains(QStringLiteral("resolution"))) {
            if (isInherit(QStringLiteral("resolution"))) {
                ov.resolution.reset();
            } else {
                ov.resolution = dish::screen::parseResolutionPreset(
                    patch.value(QStringLiteral("resolution")).toString().toStdString());
            }
        }
        if (patch.contains(QStringLiteral("maxFps"))) {
            if (isInherit(QStringLiteral("maxFps"))) {
                ov.maxFps.reset();
            } else {
                ov.maxFps = patch.value(QStringLiteral("maxFps")).toInt();
            }
        }
        if (patch.contains(QStringLiteral("hdr"))) {
            if (isInherit(QStringLiteral("hdr"))) {
                ov.hdr.reset();
            } else {
                ov.hdr = dish::screen::parseHdrPreference(
                    patch.value(QStringLiteral("hdr")).toString().toStdString());
            }
        }
        if (patch.contains(QStringLiteral("maxBitrateKbps"))) {
            if (isInherit(QStringLiteral("maxBitrateKbps"))) {
                ov.maxBitrateKbps.reset();
            } else {
                ov.maxBitrateKbps = patch.value(QStringLiteral("maxBitrateKbps")).toInt();
            }
        }
        if (patch.contains(QStringLiteral("pacing"))) {
            if (isInherit(QStringLiteral("pacing"))) {
                ov.pacing.reset();
            } else {
                ov.pacing = dish::screen::parsePacingMode(
                    patch.value(QStringLiteral("pacing")).toString().toStdString());
            }
        }
        if (patch.contains(QStringLiteral("codec"))) {
            if (isInherit(QStringLiteral("codec"))) {
                ov.codec.reset();
            } else {
                ov.codec = dish::screen::parseCodecPreference(
                    patch.value(QStringLiteral("codec")).toString().toStdString());
            }
        }
        if (patch.contains(QStringLiteral("chroma"))) {
            if (isInherit(QStringLiteral("chroma"))) {
                ov.chroma.reset();
            } else {
                ov.chroma = dish::screen::parseChromaSubsampling(
                    patch.value(QStringLiteral("chroma")).toString().toStdString());
            }
        }
        if (patch.contains(QStringLiteral("audioChannels"))) {
            if (isInherit(QStringLiteral("audioChannels"))) {
                ov.audioChannels.reset();
            } else {
                ov.audioChannels = patch.value(QStringLiteral("audioChannels")).toInt();
            }
        }
        if (patch.contains(QStringLiteral("soundStrategy"))) {
            if (isInherit(QStringLiteral("soundStrategy"))) {
                ov.soundStrategy.reset();
            } else {
                ov.soundStrategy = dish::screen::parseSoundStrategy(
                    patch.value(QStringLiteral("soundStrategy")).toString().toStdString());
            }
        }
        if (patch.contains(QStringLiteral("displayStrategy"))) {
            if (isInherit(QStringLiteral("displayStrategy"))) {
                ov.displayStrategy.reset();
            } else {
                ov.displayStrategy = dish::screen::parseDisplayStrategy(
                    patch.value(QStringLiteral("displayStrategy")).toString().toStdString());
            }
        }
        if (patch.contains(QStringLiteral("sessionMode"))) {
            if (isInherit(QStringLiteral("sessionMode"))) {
                ov.sessionMode.reset();
            } else {
                ov.sessionMode = dish::screen::parseSessionModePreference(
                    patch.value(QStringLiteral("sessionMode")).toString().toStdString());
            }
        }
    }

    static void mergeOverride(dish::screen::StreamSettingsOverride& dst,
                              const dish::screen::StreamSettingsOverride& src) {
        if (src.resolution.has_value()) { dst.resolution = src.resolution; }
        if (src.maxFps.has_value()) { dst.maxFps = src.maxFps; }
        if (src.hdr.has_value()) { dst.hdr = src.hdr; }
        if (src.maxBitrateKbps.has_value()) { dst.maxBitrateKbps = src.maxBitrateKbps; }
        if (src.pacing.has_value()) { dst.pacing = src.pacing; }
        if (src.codec.has_value()) { dst.codec = src.codec; }
        if (src.chroma.has_value()) { dst.chroma = src.chroma; }
        if (src.audioChannels.has_value()) { dst.audioChannels = src.audioChannels; }
        if (src.soundStrategy.has_value()) { dst.soundStrategy = src.soundStrategy; }
        if (src.displayStrategy.has_value()) { dst.displayStrategy = src.displayStrategy; }
        if (src.sessionMode.has_value()) { dst.sessionMode = src.sessionMode; }
    }

    void syncModels() { connectionModel_.setRows(savedConnections_); }
    void syncAppLibraryModels() {
        const QVariantList apps = appsByPc_.value(boundLibraryPcId_);
        appLibraryModel_.setSourceApps(boundLibraryPcId_, apps);
        appLaunchersModel_.setSourceApps(boundLibraryPcId_, apps);
    }

    QString nameForServerId(const QString& id) const {
        for (const QVariant& v : discovered_) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toString() == id) {
                return m.value(QStringLiteral("name")).toString();
            }
        }
        for (const auto& c : savedConnections_) {
            if (QString::fromStdString(c.id) == id) { return QString::fromStdString(c.label); }
        }
        return id;
    }

    dish::qml::PlayUiController playUi_{nullptr, nullptr, this};
    dish::qml::SlotListModel slotModel_;
    dish::qml::SlotListModel bindingModel_;
    dish::qml::ConnectionListModel connectionModel_;
    dish::qml::AppLibraryModel appLibraryModel_{QStringLiteral("games")};
    dish::qml::AppLibraryModel appLaunchersModel_{QStringLiteral("launchers")};
    QString boundLibraryPcId_;
    QHash<QString, QSet<QString>> favoritesByPc_;
    QVariantList discovered_;
    QSet<QString> pairedIds_;
    std::vector<dish::composer::ConnectionRow> savedConnections_;

    QString deviceName_;
    bool telemetryActive_ = false;
    bool railCollapsed_ = false;
    bool pairingActive_ = false;
    QString pairingServerId_;
    QString pairingServerName_;
    QString reversePhase_ = QStringLiteral("idle");
    QString reversePin_;
    QString reverseServerId_;
    QString reverseServerName_;
    int reverseRemainingSec_ = 0;
    int reverseRetryAfterSec_ = 0;
    std::size_t pinCounter_ = 0;

    bool playOpen_ = false;
    bool pointerLocked_ = false;
    QSet<QString> multiStreamSupportedIds_;
    QHash<QString, QVariantMap> multiStreamStatesByPc_;
    QString playPcId_;
    QString playPcLabel_;
    QString playAppId_;
    QString playAppKind_;
    QString playAppName_;
    bool playStillRunning_ = false;
    bool playClosingApp_ = false;
    bool playMutedLocally_ = false;
    bool playSoundElsewhere_ = false;
    QString playDiagnosticKind_;
    QString playReconfigureStatus_;
    QString playReconfigureNotice_;
    bool playTelemetryHudEnabled_ = false;
    QString playTelemetryHudMode_ = QStringLiteral("off");
    bool handheldMode_ = false;
    QString layoutMode_ = QStringLiteral("auto");
    QString playInputMode_ = QStringLiteral("game");
    bool clipboardSyncEnabled_ = false;

    dish::screen::StreamQuickSettings globalSettings_;
    QHash<QString, dish::screen::StreamSettingsOverride> pcOverrides_;
    QHash<QString, dish::screen::StreamSettingsOverride> gameOverrides_;
    dish::screen::StreamSettingsOverride liveOverrides_;
    QHash<QString, QVariantList> appsByPc_;
    dish::screen::DisplayProbeSnapshot displayProbe_{};

    int reverseRequestCalls_ = 0;
    int cancelReverseCalls_ = 0;
    int abandonPairingCalls_ = 0;
    int leaveStreamCalls_ = 0;
    int closeAppCalls_ = 0;
    int forceCloseAppCalls_ = 0;
    int dismissStillRunningCalls_ = 0;
    QString lastCloseAppId_;
    QString lastForceCloseAppId_;
    int liveApplyCalls_ = 0;
    int saveForGameCalls_ = 0;
    int saveForPcCalls_ = 0;
    QString lastPlayedAppId_;
};

class QuickFlowSetup final : public QObject {
    Q_OBJECT

  public:
    explicit QuickFlowSetup(QObject* parent = nullptr) : QObject(parent) {}

  public slots:
    void applicationAvailable() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        dish::ui::setActiveAppearance(dish::ui::Appearance::Dark, false);

        qmlRegisterUncreatableType<dish::qml::SlotListModel>(
            "Dish.Chrome", 1, 0, "SlotListModel",
            QStringLiteral("SlotListModel is owned by QmlFlowApp"));
        qmlRegisterUncreatableType<dish::qml::ConnectionListModel>(
            "Dish.Chrome", 1, 0, "ConnectionListModel",
            QStringLiteral("ConnectionListModel is owned by QmlFlowApp"));
        qmlRegisterUncreatableType<dish::qml::AppLibraryModel>(
            "Dish.Chrome", 1, 0, "AppLibraryModel",
            QStringLiteral("AppLibraryModel is owned by QmlFlowApp"));
        qmlRegisterUncreatableType<dish::qml::PlayUiController>(
            "Dish.Chrome", 1, 0, "PlayUiController",
            QStringLiteral("PlayUiController is owned by QmlFlowApp"));
        qmlRegisterType<TestScreenVideoItem>("Dish.Chrome", 1, 0, "ScreenVideoItem");

        theme_ = new dish::chrome::ThemeBridge(this);
        tokens_ = new dish::chrome::TokensBridge(this);
        app_ = new QmlFlowApp(this);
        QQmlEngine::setObjectOwnership(theme_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(tokens_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_, QQmlEngine::CppOwnership);

        qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Theme", theme_);
        qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Tokens", tokens_);
        qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "App", app_);

        const QString base = QStringLiteral(DISH_QML_SRC_DIR) + QLatin1Char('/');
        struct QmlEntry {
            const char* name;
            const char* rel;
        };
        static constexpr auto kComponents = std::to_array<QmlEntry>({
            {"AppShell", "AppShell.qml"},
            {"AppLibraryPage", "pages/AppLibraryPage.qml"},
            {"CastingLiveCard", "CastingLiveCard.qml"},
            {"HandheldPromptBar", "HandheldPromptBar.qml"},
            {"MultiStreamJoinDialog", "MultiStreamJoinDialog.qml"},
            {"MultiStreamRosterDrawer", "MultiStreamRosterDrawer.qml"},
            {"OnScreenKeyboard", "OnScreenKeyboard.qml"},
            {"PlayAudioStreamDrawer", "PlayAudioStreamDrawer.qml"},
            {"PlayCommandOverlay", "PlayCommandOverlay.qml"},
            {"PlayDestinationSheet", "PlayDestinationSheet.qml"},
            {"PlayQuickSettingsDrawer", "PlayQuickSettingsDrawer.qml"},
            {"PlayStatusBanner", "PlayStatusBanner.qml"},
            {"PlaySurfaceHost", "PlaySurfaceHost.qml"},
            {"PlayTelemetryHud", "PlayTelemetryHud.qml"},
            {"ScreenPlaySurface", "ScreenPlaySurface.qml"},
            {"ScreenPlayWindow", "ScreenPlayWindow.qml"},
            {"SessionPopover", "SessionPopover.qml"},
            {"UpdatePill", "UpdatePill.qml"},
            {"UpdatePopover", "UpdatePopover.qml"},
            {"BindingContextMenu", "shared/BindingContextMenu.qml"},
            {"BindingDraft", "shared/BindingDraft.qml"},
            {"ControllerContextMenu", "shared/ControllerContextMenu.qml"},
            {"ControllerDbVocabulary", "shared/ControllerDbVocabulary.qml"},
            {"LinkVocabulary", "shared/LinkVocabulary.qml"},
            {"PcContextMenu", "shared/PcContextMenu.qml"},
            {"StreamSettingsEditor", "shared/StreamSettingsEditor.qml"},
            {"HomePage", "pages/HomePage.qml"},
            {"ControllerGrid", "pages/ControllerGrid.qml"},
            {"SavedConnectionGrid", "pages/SavedConnectionGrid.qml"},
            {"ControllersPage", "pages/ControllersPage.qml"},
            {"ConnectionsPage", "pages/ConnectionsPage.qml"},
            {"SettingsPage", "pages/SettingsPage.qml"},
            {"PcDetailPage", "pages/PcDetailPage.qml"},
            {"ControllerPage", "pages/ControllerPage.qml"},
            {"EditBindingPage", "pages/EditBindingPage.qml"},
            {"DeadzoneSettingsPage", "pages/DeadzoneSettingsPage.qml"},
            {"CrashReportPage", "pages/CrashReportPage.qml"},
            {"DonatePage", "pages/DonatePage.qml"},
            {"LicensesPage", "pages/LicensesPage.qml"},
            {"ControlsRemapPage", "pages/ControlsRemapPage.qml"},
            {"DiagnosticsPage", "pages/DiagnosticsPage.qml"},
            {"InputInspectorPage", "pages/InputInspectorPage.qml"},
            {"ReportProblemPage", "pages/ReportProblemPage.qml"},
            {"PairingDialog", "pages/PairingDialog.qml"},
            {"CustomConnectionDialog", "pages/CustomConnectionDialog.qml"},
            {"MoonlightPairingDialog", "pages/MoonlightPairingDialog.qml"},
            {"SetupWizardPage", "wizard/SetupWizardPage.qml"},
            {"WizardInputPage", "wizard/WizardInputPage.qml"},
            {"WizardDestinationPage", "wizard/WizardDestinationPage.qml"},
            {"WizardSessionPage", "wizard/WizardSessionPage.qml"},
        });
        for (const QmlEntry& entry : kComponents) {
            qmlRegisterType(QUrl::fromLocalFile(base + QString::fromLatin1(entry.rel)),
                            "Dish.Chrome", 1, 0, entry.name);
        }
        const QDir kitDir(base + QStringLiteral("kit"));
        for (const QString& qmlFile : kitDir.entryList({QStringLiteral("*.qml")}, QDir::Files)) {
            const QByteArray typeName = QFileInfo(qmlFile).completeBaseName().toUtf8();
            qmlRegisterType(QUrl::fromLocalFile(kitDir.filePath(qmlFile)), "Dish.Chrome", 1, 0,
                            typeName.constData());
        }
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        // Strip any build-tree path containing Dish/Chrome/qmldir so QML resolves
        // Dish.Chrome via the direct local registrations above rather than Dish's
        // embedded qrc resources (which DishQmlFlowTests intentionally omits).
        QStringList importPaths;
        importPaths.append(QStringLiteral(DISH_QML_IMPORT_DIR));
        for (const QString& path : engine->importPathList()) {
            if (QFileInfo::exists(path + QStringLiteral("/Dish/Chrome/qmldir"))) { continue; }
            if (!importPaths.contains(path)) { importPaths.append(path); }
        }
        engine->setImportPathList(importPaths);
        engine->addImageProvider(QStringLiteral("brand"), new DummyImageProvider);
        engine->addImageProvider(QStringLiteral("dishart"), new DummyImageProvider);
    }

  private:
    dish::chrome::ThemeBridge* theme_ = nullptr;
    dish::chrome::TokensBridge* tokens_ = nullptr;
    QmlFlowApp* app_ = nullptr;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(DishQmlFlowTests, QuickFlowSetup)

#include "tst_qml_flows.moc"
