// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Headless QtQuickTest harness (DishQmlFlowTests) hosting ALL 10 real
// production QML sub-facades + 3 Play leaves inside a lean QmlTestAppRoot
// backed by temp-directory stores (retiring the 1,924-line hand-rolled fake
// QmlFlowApp). Runs under QT_QPA_PLATFORM=offscreen + QT_QUICK_BACKEND=software.

#include "Models/Models.h"
#include "UI/Theme.h"
#include "core/model/Protocol.h"
#include "core/screen/StreamQuickSettings.h"
#include "qml/AppLibraryModel.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/ImageProviders.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayInputViewModel.h"
#include "qml/PlayOverlayController.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/SlotListModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/UiPreferenceStore.h"

#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QQmlEngine>
#include <QQmlExtensionPlugin>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
#include <QRectF>
#include <QSettings>
#include <QString>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQuickTest/quicktest.h>
#include <qqml.h>

#include <array>
#include <memory>

Q_IMPORT_QML_PLUGIN(DishKitFacePlugin)

namespace {

class DummyImageProvider final : public QQuickImageProvider {
  public:
    DummyImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString&, QSize* size, const QSize& requestedSize) override {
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
        Q_EMIT hasFrameChanged();
        Q_EMIT frameSizeChanged();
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

  Q_SIGNALS:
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

// Lean QML test root hosting all 10 REAL production sub-facades + 3 Play leaves
// over temporary stores, exposing only the `test*` hooks and counters that
// tst_critical_flows.qml drives.
class QmlTestAppRoot final : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::ConnectionsViewModel* connections READ connections CONSTANT)
    Q_PROPERTY(dish::qml::ControllersViewModel* controllers READ controllers CONSTANT)
    Q_PROPERTY(dish::qml::BindingSetupViewModel* setup READ setup CONSTANT)
    Q_PROPERTY(dish::qml::ApplyBindingViewModel* apply READ apply CONSTANT)
    Q_PROPERTY(dish::qml::SettingsViewModel* settings READ settings CONSTANT)
    Q_PROPERTY(dish::qml::StreamSettingsViewModel* streamSettings READ streamSettings CONSTANT)
    Q_PROPERTY(dish::qml::AppLibraryViewModel* library READ library CONSTANT)
    Q_PROPERTY(dish::qml::PlayViewModel* play READ play CONSTANT)
    Q_PROPERTY(dish::qml::DiagnosticsViewModel* diagnostics READ diagnostics CONSTANT)
    Q_PROPERTY(dish::qml::UpdateViewModel* updates READ updates CONSTANT)

    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString summaryText READ summaryText NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(int protocolVersion READ protocolVersion CONSTANT)
    Q_PROPERTY(bool onboardingNeeded READ onboardingNeeded NOTIFY onboardingNeededChanged)
    Q_PROPERTY(bool startInBackground READ startInBackground CONSTANT)
    Q_PROPERTY(
        bool railCollapsed READ railCollapsed WRITE setRailCollapsed NOTIFY railCollapsedChanged)
    Q_PROPERTY(qreal uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)
    Q_PROPERTY(QString layoutMode READ layoutMode WRITE setLayoutMode NOTIFY handheldModeChanged)
    Q_PROPERTY(bool handheldMode READ handheldMode NOTIFY handheldModeChanged)
    Q_PROPERTY(bool insideGamescope READ insideGamescope NOTIFY handheldModeChanged)
    Q_PROPERTY(int windowWidth READ windowWidth CONSTANT)
    Q_PROPERTY(int windowHeight READ windowHeight CONSTANT)
    Q_PROPERTY(bool windowMaximized READ windowMaximized CONSTANT)

    // Test counters read directly by tst_critical_flows.qml
    Q_PROPERTY(int closeAppCalls READ closeAppCalls NOTIFY testCountersChanged)
    Q_PROPERTY(int forceCloseAppCalls READ forceCloseAppCalls NOTIFY testCountersChanged)
    Q_PROPERTY(int leaveStreamCalls READ leaveStreamCalls NOTIFY testCountersChanged)
    Q_PROPERTY(int saveForGameCalls READ saveForGameCalls NOTIFY testCountersChanged)
    Q_PROPERTY(QString lastCloseAppId READ lastCloseAppId NOTIFY testCountersChanged)
    Q_PROPERTY(QString lastForceCloseAppId READ lastForceCloseAppId NOTIFY testCountersChanged)

  public:
    explicit QmlTestAppRoot(QObject* parent = nullptr)
        : QObject(parent), uiPrefs_(std::make_unique<QSettings>(
                               tmpDir_.path() + QStringLiteral("/ui.ini"), QSettings::IniFormat)),
          streamStore_(std::make_unique<QSettings>(tmpDir_.path() + QStringLiteral("/stream.ini"),
                                                   QSettings::IniFormat)),
          connections_(dish::qml::ConnectionsViewModel::Deps{}, this),
          controllers_(dish::qml::ControllersViewModel::Deps{}, this),
          setup_(dish::qml::BindingSetupViewModel::Deps{}, this), apply_(nullptr, this),
          settings_(
              dish::qml::SettingsViewModel::Deps{
                  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &uiPrefs_, {}, {}},
              this),
          play_(
              dish::qml::PlayViewModel::Deps{
                  nullptr, nullptr, &uiPrefs_, {}, [this]() { return handheldMode(); }, {}, {}},
              this),
          streamSettings_(
              dish::qml::StreamSettingsViewModel::Deps{
                  nullptr, &streamStore_, {}, [this]() { return play_.playWindowState(); }},
              this),
          library_(nullptr, nullptr, this),
          diagnostics_(dish::qml::DiagnosticsViewModel::Deps{}, this),
          updates_(nullptr, nullptr, []() { return false; }, {}, this) {
        QObject::connect(&connections_, &dish::qml::ConnectionsViewModel::stateChanged, this,
                         &QmlTestAppRoot::stateChanged);
        QObject::connect(&controllers_, &dish::qml::ControllersViewModel::stateChanged, this,
                         &QmlTestAppRoot::stateChanged);
        testReset();
    }

    dish::qml::ConnectionsViewModel* connections() noexcept { return &connections_; }
    dish::qml::ControllersViewModel* controllers() noexcept { return &controllers_; }
    dish::qml::BindingSetupViewModel* setup() noexcept { return &setup_; }
    dish::qml::ApplyBindingViewModel* apply() noexcept { return &apply_; }
    dish::qml::SettingsViewModel* settings() noexcept { return &settings_; }
    dish::qml::StreamSettingsViewModel* streamSettings() noexcept { return &streamSettings_; }
    dish::qml::AppLibraryViewModel* library() noexcept { return &library_; }
    dish::qml::PlayViewModel* play() noexcept { return &play_; }
    dish::qml::DiagnosticsViewModel* diagnostics() noexcept { return &diagnostics_; }
    dish::qml::UpdateViewModel* updates() noexcept { return &updates_; }

    QString statusText() const { return QStringLiteral("No connections yet"); }
    QString summaryText() const { return QStringLiteral("No PCs yet"); }
    bool busy() const noexcept { return false; }
    QString appVersion() const { return QStringLiteral("1.0.0-test"); }
    int protocolVersion() const noexcept { return dish::proto::kProtocolVersion; }
    bool onboardingNeeded() const noexcept { return false; }
    bool startInBackground() const noexcept { return false; }
    bool railCollapsed() const { return uiPrefs_.railCollapsed(); }
    qreal uiScale() const { return uiPrefs_.uiScale(); }
    QString layoutMode() const { return layoutMode_; }
    bool handheldMode() const noexcept { return layoutMode_ == QLatin1String("handheld"); }
    bool insideGamescope() const noexcept { return false; }
    int windowWidth() const noexcept { return 1100; }
    int windowHeight() const noexcept { return 760; }
    bool windowMaximized() const noexcept { return false; }

    int closeAppCalls() const noexcept { return closeAppCalls_; }
    int forceCloseAppCalls() const noexcept { return forceCloseAppCalls_; }
    int leaveStreamCalls() const noexcept { return leaveStreamCalls_; }
    int saveForGameCalls() const noexcept { return saveForGameCalls_; }
    QString lastCloseAppId() const { return lastCloseAppId_; }
    QString lastForceCloseAppId() const { return lastForceCloseAppId_; }

    Q_INVOKABLE void setRailCollapsed(bool collapsed) {
        uiPrefs_.setRailCollapsed(collapsed);
        Q_EMIT railCollapsedChanged();
    }
    Q_INVOKABLE void setUiScale(qreal scale) {
        uiPrefs_.setUiScale(scale);
        Q_EMIT uiScaleChanged();
    }
    Q_INVOKABLE void setLayoutMode(const QString& mode) {
        if (layoutMode_ == mode) { return; }
        layoutMode_ = mode;
        Q_EMIT handheldModeChanged();
        Q_EMIT play_.handheldModeChanged();
    }
    Q_INVOKABLE void saveWindowGeometry(int, int, bool) {}
    Q_INVOKABLE void activateWindow(QObject*, const QString& = QString()) {}
    Q_INVOKABLE QVariantMap takeInitialDeepLink() { return {}; }
    Q_INVOKABLE bool requestWindowClose() { return false; }
    Q_INVOKABLE void setWindowVisible(bool) {}
    Q_INVOKABLE void setMainWindowFocused(bool) {}
    Q_INVOKABLE void markOnboardingComplete() {}
    Q_INVOKABLE void openExternalUrl(const QString&) {}
    Q_INVOKABLE void copyToClipboard(const QString&) const {}
    Q_INVOKABLE void triggerToastAction(const QString&) {}
    Q_INVOKABLE void prepareQuit() { Q_EMIT quitReady(); }

    // ── Headless test harness controls ───────────────────────────────────────
    Q_INVOKABLE void testReset() {
        layoutMode_ = QStringLiteral("auto");
        uiPrefs_.setDeviceName(QStringLiteral("Test Linux"));
        uiPrefs_.setPlayTelemetryHudMode(QStringLiteral("off"));
        streamStore_.resetToAuto();
        streamStore_.resetPcOverride(QStringLiteral("mid:den-1"));
        streamStore_.resetGameOverride(QStringLiteral("mid:den-1"),
                                       QStringLiteral("steam:1091500"));
        streamStore_.resetGameOverride(QStringLiteral("mid:den-1"), QStringLiteral("gog:witcher3"));

        connections_.clearTestOverrides();
        play_.clearTestOverrides();
        library_.clearTestOverrides();
        streamSettings_.clearTestOverrides();

        dish::models::ControllerSlot defaultPad;
        defaultPad.id = QStringLiteral("pad-1");
        defaultPad.name = QStringLiteral("DualSense");
        defaultPad.vendorId = 0x054c;
        defaultPad.productId = 0x0ce6;
        defaultPad.bindable = true;
        defaultPad.pathSupported = true;
        controllers_.applySlotsState(QList<dish::models::ControllerSlot>{defaultPad});

        dish::screen::DisplayProbeSnapshot probe;
        probe.width = 2560;
        probe.height = 1440;
        probe.refreshHz = 165;
        probe.hdr10 = true;
        probe.maxLuminanceNits = 1000;
        streamSettings_.setTestDisplayProbe(probe);

        closeAppCalls_ = 0;
        forceCloseAppCalls_ = 0;
        leaveStreamCalls_ = 0;
        saveForGameCalls_ = 0;
        lastCloseAppId_.clear();
        lastForceCloseAppId_.clear();
        playStateMap_.clear();

        play_.setTestCloseAppCounter([this](const QString&, const QString& appId, bool force) {
            if (force) {
                ++forceCloseAppCalls_;
                lastForceCloseAppId_ = appId;
                playStateMap_[QStringLiteral("open")] = false;
                play_.setTestPlayWindowState(playStateMap_);
                play_.overlay()->dismissAll(false);
            } else {
                ++closeAppCalls_;
                lastCloseAppId_ = appId;
            }
            Q_EMIT testCountersChanged();
        });
        play_.setTestLeaveStreamHook([this](const QString&, bool) {
            ++leaveStreamCalls_;
            Q_EMIT testCountersChanged();
        });
        streamSettings_.setTestSaveForGameHook([this]() {
            ++saveForGameCalls_;
            Q_EMIT testCountersChanged();
        });

        Q_EMIT settings_.deviceNameChanged();
        Q_EMIT settings_.playTelemetryHudModeChanged();
        Q_EMIT settings_.playTelemetryHudEnabledChanged();
        Q_EMIT handheldModeChanged();
        Q_EMIT play_.handheldModeChanged();
        Q_EMIT testCountersChanged();
        Q_EMIT stateChanged();
    }

    Q_INVOKABLE void testAddPairedPc(const QString& id, const QString& label, const QString& ip) {
        connections_.testAddPairedPc(id, label, ip);
    }

    Q_INVOKABLE void testAddDiscoveredPc(const QString& id, const QString& name,
                                         const QString& ip) {
        connections_.testAddDiscoveredPc(id, name, ip);
    }

    Q_INVOKABLE void testTickReverseCountdown(int deltaSec) {
        QVariantMap rp = connections_.reversePairing();
        const int cur = rp.value(QStringLiteral("remainingSec")).toInt();
        rp[QStringLiteral("remainingSec")] = std::max(0, cur - deltaSec);
        connections_.testSetReversePairing(rp);
    }

    Q_INVOKABLE void testSetReverseWindowClosed() {
        QVariantMap rp = connections_.reversePairing();
        rp[QStringLiteral("phase")] = QStringLiteral("windowclosed");
        rp[QStringLiteral("remainingSec")] = 0;
        connections_.testSetReversePairing(rp);
    }

    Q_INVOKABLE void testSetReverseRateLimited(int retryAfterSec) {
        QVariantMap rp = connections_.reversePairing();
        rp[QStringLiteral("phase")] = QStringLiteral("ratelimited");
        rp[QStringLiteral("remainingSec")] = 0;
        rp[QStringLiteral("retryAfterSec")] = retryAfterSec;
        connections_.testSetReversePairing(rp);
    }

    Q_INVOKABLE void testSetReverseDeclined() {
        QVariantMap rp = connections_.reversePairing();
        rp[QStringLiteral("phase")] = QStringLiteral("declined");
        rp[QStringLiteral("remainingSec")] = 0;
        connections_.testSetReversePairing(rp);
    }

    Q_INVOKABLE void testApproveReversePairing() {
        QVariantMap rp = connections_.reversePairing();
        const QString id = rp.value(QStringLiteral("serverId")).toString();
        const QString name = rp.value(QStringLiteral("serverName")).toString();
        rp[QStringLiteral("phase")] = QStringLiteral("approved");
        rp[QStringLiteral("remainingSec")] = 0;
        connections_.testSetReversePairing(rp);
        connections_.testAddPairedPc(id, name, QStringLiteral("10.0.0.42"));
        Q_EMIT connections_.pairingSucceeded();
    }

    Q_INVOKABLE void testOpenPlayWindow(const QString& appId, const QString& appName,
                                        bool isMoonlight) {
        playStateMap_ = QVariantMap{
            {QStringLiteral("open"), true},
            {QStringLiteral("pcId"), QStringLiteral("mid:den-1")},
            {QStringLiteral("pcLabel"), QStringLiteral("Den PC")},
            {QStringLiteral("appId"), appId},
            {QStringLiteral("appName"), appName},
            {QStringLiteral("appKind"), QStringLiteral("game")},
            {QStringLiteral("showCloseApp"), true},
            {QStringLiteral("hasFirstFrame"), true},
            {QStringLiteral("appStarting"), false},
            {QStringLiteral("isMoonlight"), isMoonlight},
            {QStringLiteral("reconnecting"), false},
            {QStringLiteral("hdrActive"), false},
            {QStringLiteral("soundPlaying"), true},
            {QStringLiteral("soundAction"), QStringLiteral("mute")},
            {QStringLiteral("pillSoundAction"), QStringLiteral("mute")},
            {QStringLiteral("appStillRunning"), false},
            {QStringLiteral("stillRunning"), false},
            {QStringLiteral("stillRunningAppId"), appId},
            {QStringLiteral("stillRunningAppName"), appName},
            {QStringLiteral("reconfigureStatus"), QString()},
            {QStringLiteral("reconfigureNotice"), QString()},
            {QStringLiteral("line1"), QStringLiteral("1920x1080 \u00B7 60 fps")},
            {QStringLiteral("telemetryLine1"), QStringLiteral("1920x1080 \u00B7 60 fps")},
            {QStringLiteral("line2"), QStringLiteral("HEVC \u00B7 Virtual")},
            {QStringLiteral("telemetryLine2"), QStringLiteral("HEVC \u00B7 Virtual")},
            {QStringLiteral("line3"), QStringLiteral("RTT 2 ms \u00B7 Decode 1 ms")},
            {QStringLiteral("telemetryLine3"), QStringLiteral("RTT 2 ms \u00B7 Decode 1 ms")},
            {QStringLiteral("line4"), QStringLiteral("Sound on \u00B7 Opus 48 kHz")},
            {QStringLiteral("telemetryLine4"), QStringLiteral("Sound on \u00B7 Opus 48 kHz")},
            {QStringLiteral("audioChain"), QStringLiteral("Opus 48 kHz")},
        };
        play_.setTestPlayWindowState(playStateMap_);
    }

    Q_INVOKABLE void testSetStillRunning(bool stillRunning) {
        playStateMap_[QStringLiteral("appStillRunning")] = stillRunning;
        playStateMap_[QStringLiteral("stillRunning")] = stillRunning;
        play_.setTestPlayWindowState(playStateMap_);
    }

    Q_INVOKABLE void testSetReconfigureState(const QString& status, const QString& notice) {
        playStateMap_[QStringLiteral("reconfigureStatus")] = status;
        playStateMap_[QStringLiteral("reconfigureNotice")] = notice;
        play_.setTestPlayWindowState(playStateMap_);
    }

    Q_INVOKABLE void testSetAppsFor(const QString& connectionId, const QVariantList& apps) {
        library_.setTestAppsFor(connectionId, apps);
    }

    Q_INVOKABLE void testSetMultiStreamState(const QString& connectionId,
                                             const QVariantMap& state) {
        play_.setTestMultiStreamState(connectionId, state);
    }

    Q_INVOKABLE void testSetPointerLocked(bool locked) {
        play_.input()->setPointerLockedForTest(locked);
    }

    Q_INVOKABLE void testSetLightAppearance(bool light) {
        dish::ui::setActiveAppearance(
            light ? dish::ui::Appearance::Light : dish::ui::Appearance::Dark, false);
    }

    Q_INVOKABLE void testTriggerGamepadBack() { Q_EMIT gamepadBack(); }
    Q_INVOKABLE void testTriggerGamepadSecondary() { Q_EMIT gamepadSecondary(); }
    Q_INVOKABLE void testTriggerPlayOverlayChord() { Q_EMIT playOverlayChordTriggered(); }

    Q_INVOKABLE QVariantMap testVerifyBrandGlyphProvider() {
        dish::qml::BrandGlyphImageProvider provider;
        QSize sz;
        const QImage valid =
            provider.requestImage(QStringLiteral("satellite/ffffff"), &sz, QSize(32, 32));
        QSize cachedSz;
        const QImage cached =
            provider.requestImage(QStringLiteral("satellite/ffffff"), &cachedSz, QSize(32, 32));
        QSize clampedSz;
        const QImage clamped = provider.requestImage(QStringLiteral("satellite/ffffff"), &clampedSz,
                                                     QSize(4096, 2048));
        const QImage badTraversal =
            provider.requestImage(QStringLiteral("../etc/passwd"), nullptr, QSize(32, 32));
        const QImage badMissing =
            provider.requestImage(QStringLiteral("nonexistent-glyph"), nullptr, QSize(32, 32));
        return QVariantMap{
            {QStringLiteral("asyncFlag"),
             provider.flags().testFlag(QQmlImageProviderBase::ForceAsynchronousImageLoading)},
            {QStringLiteral("validOk"), !valid.isNull() && sz == QSize(32, 32)},
            {QStringLiteral("cachedOk"), !cached.isNull() && cachedSz == QSize(32, 32)},
            {QStringLiteral("clampedWidth"), clampedSz.width()},
            {QStringLiteral("clampedHeight"), clampedSz.height()},
            {QStringLiteral("maxExtent"), dish::qml::BrandGlyphImageProvider::kMaxGlyphExtentPx},
            {QStringLiteral("rejectsTraversal"), badTraversal.isNull()},
            {QStringLiteral("rejectsMissing"), badMissing.isNull()},
        };
    }

  Q_SIGNALS:
    void stateChanged();
    void onboardingNeededChanged();
    void railCollapsedChanged();
    void uiScaleChanged();
    void handheldModeChanged();
    void errorMessage(const QString& message);
    void toastRequested(const QString& message, const QString& severity, const QString& actionLabel,
                        const QString& actionToken);
    void showWindowRequested(const QString& activationToken);
    void deepLinkRequested(const QVariantMap& link, const QString& activationToken);
    void quitRequested();
    void quitReady();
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
    void testCountersChanged();

  private:
    QTemporaryDir tmpDir_;
    dish::source::UiPreferenceStore uiPrefs_;
    dish::source::StreamQuickSettingsStore streamStore_;

    dish::qml::ConnectionsViewModel connections_;
    dish::qml::ControllersViewModel controllers_;
    dish::qml::BindingSetupViewModel setup_;
    dish::qml::ApplyBindingViewModel apply_;
    dish::qml::SettingsViewModel settings_;
    dish::qml::PlayViewModel play_;
    dish::qml::StreamSettingsViewModel streamSettings_;
    dish::qml::AppLibraryViewModel library_;
    dish::qml::DiagnosticsViewModel diagnostics_;
    dish::qml::UpdateViewModel updates_;

    QString layoutMode_ = QStringLiteral("auto");
    QVariantMap playStateMap_;
    int closeAppCalls_ = 0;
    int forceCloseAppCalls_ = 0;
    int leaveStreamCalls_ = 0;
    int saveForGameCalls_ = 0;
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
            "Dish.Chrome", 1, 0, "SlotListModel", QStringLiteral("Owned by ControllersViewModel"));
        qmlRegisterUncreatableType<dish::qml::ConnectionListModel>(
            "Dish.Chrome", 1, 0, "ConnectionListModel",
            QStringLiteral("Owned by ConnectionsViewModel"));
        qmlRegisterUncreatableType<dish::qml::AppLibraryModel>(
            "Dish.Chrome", 1, 0, "AppLibraryModel", QStringLiteral("Owned by AppLibraryViewModel"));
        qmlRegisterUncreatableType<dish::qml::ConnectionsViewModel>(
            "Dish.Chrome", 1, 0, "ConnectionsViewModel", QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::ControllersViewModel>(
            "Dish.Chrome", 1, 0, "ControllersViewModel", QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::BindingSetupViewModel>(
            "Dish.Chrome", 1, 0, "BindingSetupViewModel",
            QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::ApplyBindingViewModel>(
            "Dish.Chrome", 1, 0, "ApplyBindingViewModel",
            QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::SettingsViewModel>(
            "Dish.Chrome", 1, 0, "SettingsViewModel", QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::StreamSettingsViewModel>(
            "Dish.Chrome", 1, 0, "StreamSettingsViewModel",
            QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::AppLibraryViewModel>(
            "Dish.Chrome", 1, 0, "AppLibraryViewModel", QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::PlayViewModel>(
            "Dish.Chrome", 1, 0, "PlayViewModel", QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::PlayTelemetryModel>(
            "Dish.Chrome", 1, 0, "PlayTelemetryModel", QStringLiteral("Owned by PlayViewModel"));
        qmlRegisterUncreatableType<dish::qml::PlayOverlayController>(
            "Dish.Chrome", 1, 0, "PlayOverlayController", QStringLiteral("Owned by PlayViewModel"));
        qmlRegisterUncreatableType<dish::qml::PlayInputViewModel>(
            "Dish.Chrome", 1, 0, "PlayInputViewModel", QStringLiteral("Owned by PlayViewModel"));
        qmlRegisterUncreatableType<dish::qml::DiagnosticsViewModel>(
            "Dish.Chrome", 1, 0, "DiagnosticsViewModel", QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterUncreatableType<dish::qml::UpdateViewModel>(
            "Dish.Chrome", 1, 0, "UpdateViewModel", QStringLiteral("Owned by QmlTestAppRoot"));
        qmlRegisterType<TestScreenVideoItem>("Dish.Chrome", 1, 0, "ScreenVideoItem");

        theme_ = new dish::chrome::ThemeBridge(this);
        tokens_ = new dish::chrome::TokensBridge(this);
        app_ = new QmlTestAppRoot(this);
        QQmlEngine::setObjectOwnership(theme_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(tokens_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->connections(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->connections()->connectionModel(),
                                       QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->controllers(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->controllers()->slotModel(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->controllers()->bindingModel(),
                                       QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->setup(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->apply(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->settings(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->streamSettings(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->library(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->library()->appLibraryModel(),
                                       QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->library()->appLaunchersModel(),
                                       QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->play(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->play()->telemetry(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->play()->overlay(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->play()->input(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->diagnostics(), QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(app_->updates(), QQmlEngine::CppOwnership);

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
            {"AppShellDialogs", "AppShellDialogs.qml"},
            {"AppShellHeader", "AppShellHeader.qml"},
            {"AppShellRail", "AppShellRail.qml"},
            {"AppLibraryPage", "pages/AppLibraryPage.qml"},
            {"AppLibraryDetailDrawer", "pages/AppLibraryDetailDrawer.qml"},
            {"AppLibraryDialogs", "pages/AppLibraryDialogs.qml"},
            {"AppLibraryHeaderBar", "pages/AppLibraryHeaderBar.qml"},
            {"AppLibraryLauncherRow", "pages/AppLibraryLauncherRow.qml"},
            {"AppLibraryPosterCard", "pages/AppLibraryPosterCard.qml"},
            {"CastingLiveCard", "CastingLiveCard.qml"},
            {"HandheldPromptBar", "HandheldPromptBar.qml"},
            {"MultiStreamJoinDialog", "MultiStreamJoinDialog.qml"},
            {"MultiStreamRosterDrawer", "MultiStreamRosterDrawer.qml"},
            {"OnScreenKeyboard", "OnScreenKeyboard.qml"},
            {"PlayAudioStreamDrawer", "PlayAudioStreamDrawer.qml"},
            {"PlayAudioStreamControls", "PlayAudioStreamControls.qml"},
            {"PlayCommandOverlay", "PlayCommandOverlay.qml"},
            {"PlayOverlayControlsBar", "PlayOverlayControlsBar.qml"},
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
            {"StreamSettingsAudioSection", "shared/StreamSettingsAudioSection.qml"},
            {"StreamSettingsBitrateGuide", "shared/StreamSettingsBitrateGuide.qml"},
            {"HomePage", "pages/HomePage.qml"},
            {"HomeBindingsSection", "pages/HomeBindingsSection.qml"},
            {"ControllerGrid", "pages/ControllerGrid.qml"},
            {"SavedConnectionGrid", "pages/SavedConnectionGrid.qml"},
            {"ControllersPage", "pages/ControllersPage.qml"},
            {"ConnectionsPage", "pages/ConnectionsPage.qml"},
            {"SettingsPage", "pages/SettingsPage.qml"},
            {"SettingsDeviceAndStreamingColumn", "pages/SettingsDeviceAndStreamingColumn.qml"},
            {"SettingsSystemColumn", "pages/SettingsSystemColumn.qml"},
            {"PcDetailPage", "pages/PcDetailPage.qml"},
            {"PcDetailConnectionSection", "pages/PcDetailConnectionSection.qml"},
            {"PcDetailDialogs", "pages/PcDetailDialogs.qml"},
            {"PcDetailScreenSection", "pages/PcDetailScreenSection.qml"},
            {"PcDetailTelemetryAndAppsSection", "pages/PcDetailTelemetryAndAppsSection.qml"},
            {"ControllerPage", "pages/ControllerPage.qml"},
            {"ControllerFeaturesSection", "pages/ControllerFeaturesSection.qml"},
            {"EditBindingPage", "pages/EditBindingPage.qml"},
            {"EditBindingDestinationSection", "pages/EditBindingDestinationSection.qml"},
            {"EditBindingDialogs", "pages/EditBindingDialogs.qml"},
            {"EditBindingEmulateSection", "pages/EditBindingEmulateSection.qml"},
            {"EditBindingFooter", "pages/EditBindingFooter.qml"},
            {"DeadzoneSettingsPage", "pages/DeadzoneSettingsPage.qml"},
            {"CrashReportPage", "pages/CrashReportPage.qml"},
            {"DonatePage", "pages/DonatePage.qml"},
            {"LicensesPage", "pages/LicensesPage.qml"},
            {"ControlsRemapPage", "pages/ControlsRemapPage.qml"},
            {"ControlsRemapFooter", "pages/ControlsRemapFooter.qml"},
            {"DiagnosticsPage", "pages/DiagnosticsPage.qml"},
            {"DiagnosticsControllersSection", "pages/DiagnosticsControllersSection.qml"},
            {"DiagnosticsHostsSection", "pages/DiagnosticsHostsSection.qml"},
            {"InputInspectorPage", "pages/InputInspectorPage.qml"},
            {"InputInspectorBenchSection", "pages/InputInspectorBenchSection.qml"},
            {"ReportProblemPage", "pages/ReportProblemPage.qml"},
            {"PairingDialog", "pages/PairingDialog.qml"},
            {"CustomConnectionDialog", "pages/CustomConnectionDialog.qml"},
            {"MoonlightPairingDialog", "pages/MoonlightPairingDialog.qml"},
            {"SetupWizardPage", "wizard/SetupWizardPage.qml"},
            {"SetupWizardDialogs", "wizard/SetupWizardDialogs.qml"},
            {"SetupWizardFooter", "wizard/SetupWizardFooter.qml"},
            {"WizardInputPage", "wizard/WizardInputPage.qml"},
            {"WizardDestinationPage", "wizard/WizardDestinationPage.qml"},
            {"WizardTypePage", "wizard/WizardTypePage.qml"},
            {"WizardSessionPage", "wizard/WizardSessionPage.qml"},
            {"WizardFeelPage", "wizard/WizardFeelPage.qml"},
            {"WizardReviewPage", "wizard/WizardReviewPage.qml"},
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
        QStringList importPaths;
        importPaths.append(QStringLiteral(DISH_QML_IMPORT_DIR));
        for (const QString& path : engine->importPathList()) {
            if (QFileInfo::exists(path + QStringLiteral("/Dish/Chrome/qmldir"))) { continue; }
            if (!importPaths.contains(path)) { importPaths.append(path); }
        }
        engine->setImportPathList(importPaths);
        engine->addImageProvider(QStringLiteral("brand"), new dish::qml::BrandGlyphImageProvider);
        engine->addImageProvider(QStringLiteral("dishart"), new DummyImageProvider);
    }

  private:
    dish::chrome::ThemeBridge* theme_ = nullptr;
    dish::chrome::TokensBridge* tokens_ = nullptr;
    QmlTestAppRoot* app_ = nullptr;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(DishQmlFlowTests, QuickFlowSetup)

#include "tst_qml_flows.moc"
