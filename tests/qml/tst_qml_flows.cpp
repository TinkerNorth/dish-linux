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
#include "qml/ConnectionListModel.h"
#include "qml/SlotListModel.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"

#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QQmlEngine>
#include <QQmlExtensionPlugin>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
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
    QString rendererPath() const { return QStringLiteral("software"); }
    bool hdrActive() const noexcept { return false; }
    bool hasRemoteCursor() const noexcept { return false; }
    int remoteCursorRevision() const noexcept { return 0; }

    Q_INVOKABLE void notifyFrameAvailable() {}
    Q_INVOKABLE void applyRemoteCursorTo(QObject*) const {}

  signals:
    void hasFrameChanged();
    void frameSizeChanged();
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

    Q_PROPERTY(QVariantList playCards READ playCards NOTIFY screenStateChanged)
    Q_PROPERTY(bool playSurfaceOpen READ playSurfaceOpen NOTIFY screenStateChanged)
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
        pinCounter_ = 0;

        discovered_.clear();
        pairedIds_.clear();
        savedConnections_.clear();
        syncModels();

        playOpen_ = false;
        playPcId_.clear();
        playPcLabel_.clear();
        playAppId_.clear();
        playAppKind_.clear();
        playAppName_.clear();
        playStillRunning_ = false;
        playClosingApp_ = false;
        playMutedLocally_ = false;
        playTelemetryHudEnabled_ = false;
        playTelemetryHudMode_ = QStringLiteral("off");
        handheldMode_ = false;
        layoutMode_ = QStringLiteral("auto");
        playInputMode_ = QStringLiteral("game");
        clipboardSyncEnabled_ = false;

        reverseRequestCalls_ = 0;
        cancelReverseCalls_ = 0;
        abandonPairingCalls_ = 0;
        leaveStreamCalls_ = 0;
        closeAppCalls_ = 0;
        forceCloseAppCalls_ = 0;
        dismissStillRunningCalls_ = 0;
        lastCloseAppId_.clear();
        lastForceCloseAppId_.clear();

        emit stateChanged();
        emit discoveredChanged();
        emit reversePairingChanged();
        emit screenStateChanged();
        emit screenStatsChanged();
        emit playTelemetryHudEnabledChanged();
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
    int protocolVersion() const { return 6; }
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
    QVariantList playCards() const { return {}; }
    bool playSurfaceOpen() const { return playOpen_; }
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
    QVariantMap streamQuickSettings() const {
        return {
            {QStringLiteral("maxWidth"), 0},
            {QStringLiteral("maxHeight"), 0},
            {QStringLiteral("maxFps"), 0},
            {QStringLiteral("maxBitrateKbps"), 0},
            {QStringLiteral("hdr"), QStringLiteral("auto")},
            {QStringLiteral("pacing"), QStringLiteral("lowestLatency")},
            {QStringLiteral("codec"), QStringLiteral("auto")},
            {QStringLiteral("audioChannels"), 0},
            {QStringLiteral("isAuto"), true},
        };
    }
    Q_INVOKABLE void setStreamQuickSettings(const QVariantMap&) {
        emit streamQuickSettingsChanged();
    }
    Q_INVOKABLE void resetStreamQuickSettings() { emit streamQuickSettingsChanged(); }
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
    Q_INVOKABLE void sendPlayKeyEvent(int, int, bool, bool = false) {}
    Q_INVOKABLE void sendPlayTextCommit(const QString&) {}
    Q_INVOKABLE void sendPlayPointerAbs(double, double, int, int = 0, int = 0) {}
    Q_INVOKABLE void sendPlayPointerRel(int, int, int, int = 0, int = 0) {}
    Q_INVOKABLE void sendPlayMouseButton(int, bool, int = 1) {}
    Q_INVOKABLE void sendPlaySpecialKey(const QString&) {}
    Q_INVOKABLE void sendPlayGuideButton() {}
    Q_INVOKABLE void releaseAllPlayKeys() {}
    Q_INVOKABLE void refreshAppLibrary(const QString&) {}
    Q_INVOKABLE QVariantList allAppsFor(const QString&) const { return {}; }
    Q_INVOKABLE void playMoonlightApp(const QString&, const QString&, const QString& = QString()) {}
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
    Q_INVOKABLE void setPlaySurfaceVisible(bool) {}
    Q_INVOKABLE void cancelPendingPlay(const QString&) {}
    Q_INVOKABLE void refreshScreenTargets(const QString&) {}
    Q_INVOKABLE void playScreenApp(const QString&, const QString&) {}
    Q_INVOKABLE void showScreenHere(const QString&) {}
    Q_INVOKABLE void showScreenOn(const QString&, const QString&) {}
    Q_INVOKABLE void stopScreen(const QString&) {}
    Q_INVOKABLE void toggleSoundHere(const QString&) {}
    Q_INVOKABLE void setScreenSoundRoute(const QString&, const QString& route) {
        playMutedLocally_ = (route == QLatin1String("none"));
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
    void raisePlayWindowRequested();
    void quitReady();
    void testMetricsChanged();

  private:
    void syncModels() { connectionModel_.setRows(savedConnections_); }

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

    dish::qml::SlotListModel slotModel_;
    dish::qml::SlotListModel bindingModel_;
    dish::qml::ConnectionListModel connectionModel_;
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
    std::size_t pinCounter_ = 0;

    bool playOpen_ = false;
    QString playPcId_;
    QString playPcLabel_;
    QString playAppId_;
    QString playAppKind_;
    QString playAppName_;
    bool playStillRunning_ = false;
    bool playClosingApp_ = false;
    bool playMutedLocally_ = false;
    bool playTelemetryHudEnabled_ = false;
    QString playTelemetryHudMode_ = QStringLiteral("off");
    bool handheldMode_ = false;
    QString layoutMode_ = QStringLiteral("auto");
    QString playInputMode_ = QStringLiteral("game");
    bool clipboardSyncEnabled_ = false;

    int reverseRequestCalls_ = 0;
    int cancelReverseCalls_ = 0;
    int abandonPairingCalls_ = 0;
    int leaveStreamCalls_ = 0;
    int closeAppCalls_ = 0;
    int forceCloseAppCalls_ = 0;
    int dismissStillRunningCalls_ = 0;
    QString lastCloseAppId_;
    QString lastForceCloseAppId_;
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
        static constexpr std::array<QmlEntry, 43> kComponents = {{
            {"AppShell", "AppShell.qml"},
            {"AppLibrarySheet", "AppLibrarySheet.qml"},
            {"HandheldPromptBar", "HandheldPromptBar.qml"},
            {"OnScreenKeyboard", "OnScreenKeyboard.qml"},
            {"PlayCommandOverlay", "PlayCommandOverlay.qml"},
            {"PlayQuickSettingsDrawer", "PlayQuickSettingsDrawer.qml"},
            {"PlayStatusBanner", "PlayStatusBanner.qml"},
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
        }};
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
