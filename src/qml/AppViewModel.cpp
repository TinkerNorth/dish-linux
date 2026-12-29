// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppViewModel.h"

#include "qml/HomeCards.h"
#include "qml/RenderTokens.h"

#include "app/AppModel.h"
#include "app/FeatureSettings.h"
#include "Util/Sandbox.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/JoystickMapping.h"
#include "Input/SDLGamepadBridge.h"
#include "Network/WifiConnectionManager.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionCoordinator.h"
#include "composer/DiagnosticsRecorder.h"
#include "composer/StreamingSlotCount.h"
#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/HostSnapshot.h"
#include "core/diagnostics/MailHandoff.h"
#include "core/diagnostics/PadLanes.h"
#include "core/diagnostics/ReportForm.h"
#include "core/input/HidTransport.h"
#include "core/model/Protocol.h"
#include "core/reducer/FeedbackRouting.h"
#include "core/reducer/SessionDiagnostics.h"
#include "UI/CrashReport.h"
#include "Models/CatalogAdapters.h"
#include "core/catalog/BundledCatalog.h"
#include "core/input/Deadzones.h"
#include "core/input/InputReadout.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightSessionUi.h"
#include "repository/MoonlightHostRepository.h"
#include "source/moonlight/MoonlightManager.h"
#include "core/reducer/CapabilitySolver.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/CarriedPads.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/FoundVisibility.h"
#include "core/reducer/HostBuiltInPad.h"
#include "core/reducer/HostDedup.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/PickerVisibility.h"
#include "core/reducer/SlotIdentity.h"
#include "core/reducer/SlotPathFields.h"
#include "source/store/SlotSwitches.h"
#include "source/usb/UsbGamepadManager.h"
#include "qml/AppSettingsMaps.h"
#include "qml/DiagnosticsMaps.h"
#include "repository/DeadzoneRepository.h"
#include "source/store/AudioEnabledStore.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/MotionEnabledStore.h"
#include "source/store/RumbleEnabledStore.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/ControllerTypeStore.h"
#include "source/store/ThemePreferenceStore.h"
#include "source/store/TouchpadModeStore.h"
#include "core/net/CustomConnectionParse.h"
#include "core/net/IpLiterals.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/diagnostics/UsbHost.h"
#include "core/input/BluetoothServices.h"
#include "source/system/BluetoothLinkReader.h"
#include "source/system/DiagnosticsHandoff.h"
#include "source/system/PowerStatus.h"
#include "source/usb/UsbSysfs.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "app/SlotRouter.h"
#include "UI/Theme.h"
#include "UI/licenses/LicenseManifest.h"

#include <QColorSpace>
#include <QDateTime>
#include <QClipboard>
#include <QDesktopServices>
#include <QFile>
#include <QGuiApplication>
#include <QHostInfo>
#include <QLocale>
#include <QPointer>
#include <QProcess>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QSurfaceFormat>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <QWindow>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/reducer/LinuxPlatformPolicy.h"
#include "source/system/BluetoothRadioProbe.h"
#include "core/reducer/HandheldEnvironment.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/system/SteamShortcutInstaller.h"
#include "source/system/WindowActivator.h"

#include <QDBusConnection>

#ifndef DISH_VERSION
#define DISH_VERSION "0.0.0"
#endif

namespace dish::qml {

namespace {

// reducer::UiLinkState is the Qt-free mirror of models::LinkState: same seven
// values in the same order, so the cast is the crossing.
reducer::UiLinkState toUiLinkState(models::LinkState s) {
    return static_cast<reducer::UiLinkState>(s);
}

// The tokens ConnectionListModel exposes, so a bind-chooser row and a
// Connections-page row cannot render differently.
QString dotColorToken(models::LinkState s) {
    switch (reducer::dotColorForState(toUiLinkState(s))) {
    case reducer::DotColor::Success:
        return QStringLiteral("success");
    case reducer::DotColor::Primary:
        return QStringLiteral("primary");
    case reducer::DotColor::Warning:
        return QStringLiteral("warning");
    case reducer::DotColor::Muted:
        return QStringLiteral("muted");
    }
    return {};
}

QString glyphToken(models::LinkState s) {
    switch (reducer::glyphForConnection(reducer::ConnectionKind::Satellite, toUiLinkState(s))) {
    case reducer::ConnectionGlyph::SatelliteBase:
        return QStringLiteral("satelliteBase");
    case reducer::ConnectionGlyph::SatelliteConnected:
        return QStringLiteral("satelliteConnected");
    case reducer::ConnectionGlyph::SatelliteOff:
        return QStringLiteral("satelliteOff");
    }
    return {};
}

// ── Configure-controls token maps ────────────────────────────────────────────
// The strings match the JoystickRemap field names. An unknown one returns
// nullopt so the caller no-ops, letting a newer page name a target this build
// does not have.
std::optional<input::RemapTarget> remapTargetFromString(const QString& t) {
    using T = input::RemapTarget;
    static const std::map<QString, T> kMap{
        {QStringLiteral("a"), T::A},
        {QStringLiteral("b"), T::B},
        {QStringLiteral("x"), T::X},
        {QStringLiteral("y"), T::Y},
        {QStringLiteral("dpadUp"), T::DpadUp},
        {QStringLiteral("dpadDown"), T::DpadDown},
        {QStringLiteral("dpadLeft"), T::DpadLeft},
        {QStringLiteral("dpadRight"), T::DpadRight},
        {QStringLiteral("leftShoulder"), T::LeftShoulder},
        {QStringLiteral("rightShoulder"), T::RightShoulder},
        {QStringLiteral("back"), T::Back},
        {QStringLiteral("start"), T::Start},
        {QStringLiteral("leftThumb"), T::LeftThumb},
        {QStringLiteral("rightThumb"), T::RightThumb},
        {QStringLiteral("leftStickX"), T::LeftStickX},
        {QStringLiteral("leftStickY"), T::LeftStickY},
        {QStringLiteral("rightStickX"), T::RightStickX},
        {QStringLiteral("rightStickY"), T::RightStickY},
        {QStringLiteral("leftTrigger"), T::LeftTrigger},
        {QStringLiteral("rightTrigger"), T::RightTrigger},
    };
    const auto it = kMap.find(t);
    if (it == kMap.end()) { return std::nullopt; }
    return it->second;
}

// {kind:"axis"|"button", index:int}
QVariantMap triggerSourceToMap(const input::TriggerSource& src) {
    QVariantMap m;
    m[QStringLiteral("kind")] = src.kind == input::TriggerSourceKind::Button
                                    ? QStringLiteral("button")
                                    : QStringLiteral("axis");
    m[QStringLiteral("index")] = src.index;
    return m;
}

// ── Capability vocabulary → QML tokens ───────────────────────────────────────
// Lowercase tokens only: every user-facing word is composed in QML so the
// strings stay in the qsTr catalogues.

QString capFeatureToken(reducer::CapFeature f) {
    switch (f) {
    case reducer::CapFeature::Gamepad:
        return QStringLiteral("gamepad");
    case reducer::CapFeature::Triggers:
        return QStringLiteral("triggers");
    case reducer::CapFeature::Motion:
        return QStringLiteral("motion");
    case reducer::CapFeature::Touchpad:
        return QStringLiteral("touchpad");
    case reducer::CapFeature::Mouse:
        return QStringLiteral("mouse");
    case reducer::CapFeature::Rumble:
        return QStringLiteral("rumble");
    case reducer::CapFeature::Lightbar:
        return QStringLiteral("lightbar");
    case reducer::CapFeature::TriggerEffects:
        return QStringLiteral("triggerEffects");
    case reducer::CapFeature::PlayerLeds:
        return QStringLiteral("playerLeds");
    case reducer::CapFeature::Mic:
        return QStringLiteral("mic");
    case reducer::CapFeature::Speaker:
        return QStringLiteral("speaker");
    case reducer::CapFeature::TriggerRumble:
        return QStringLiteral("triggerRumble");
    case reducer::CapFeature::ExtendedButtons:
        return QStringLiteral("extendedButtons");
    case reducer::CapFeature::MicLed:
        return QStringLiteral("micLed");
    case reducer::CapFeature::HapticAudio:
        return QStringLiteral("hapticAudio");
    }
    return {};
}

QString capVerdictToken(reducer::CapVerdict v) {
    switch (v) {
    case reducer::CapVerdict::Available:
        return QStringLiteral("available");
    case reducer::CapVerdict::Unavailable:
        return QStringLiteral("unavailable");
    case reducer::CapVerdict::Pending:
        return QStringLiteral("pending");
    case reducer::CapVerdict::Off:
        return QStringLiteral("off");
    }
    return {};
}

QString capLayerToken(reducer::CapLayer l) {
    switch (l) {
    case reducer::CapLayer::Input:
        return QStringLiteral("input");
    case reducer::CapLayer::Link:
        return QStringLiteral("link");
    case reducer::CapLayer::Type:
        return QStringLiteral("type");
    case reducer::CapLayer::Host:
        return QStringLiteral("host");
    }
    return {};
}

QString applyStepToken(reducer::ApplyStepState s) {
    switch (s) {
    case reducer::ApplyStepState::Pending:
        return QStringLiteral("pending");
    case reducer::ApplyStepState::Active:
        return QStringLiteral("active");
    case reducer::ApplyStepState::Done:
        return QStringLiteral("done");
    case reducer::ApplyStepState::Failed:
        return QStringLiteral("failed");
    case reducer::ApplyStepState::Skipped:
        return QStringLiteral("skipped");
    }
    return {};
}

// ── Updater vocabulary → QML tokens ──────────────────────────────────────────

QString updatePhaseToken(reducer::UpdatePhase phase) {
    switch (phase) {
    case reducer::UpdatePhase::Disabled:
        return QStringLiteral("disabled");
    case reducer::UpdatePhase::Idle:
        return QStringLiteral("idle");
    case reducer::UpdatePhase::Checking:
        return QStringLiteral("checking");
    case reducer::UpdatePhase::UpToDate:
        return QStringLiteral("upToDate");
    case reducer::UpdatePhase::Available:
        return QStringLiteral("available");
    case reducer::UpdatePhase::Failed:
        return QStringLiteral("failed");
    }
    return {};
}

QString updateErrorTokenFor(reducer::UpdateError error) {
    switch (error) {
    case reducer::UpdateError::None:
        return {};
    case reducer::UpdateError::Offline:
        return QStringLiteral("offline");
    case reducer::UpdateError::Http:
        return QStringLiteral("http");
    case reducer::UpdateError::ManifestInvalid:
        return QStringLiteral("manifestInvalid");
    }
    return {};
}

QString updateNoticeToken(reducer::UpdateNotice notice) {
    switch (notice) {
    case reducer::UpdateNotice::Available:
        return QStringLiteral("available");
    case reducer::UpdateNotice::Unsupported:
        return QStringLiteral("unsupported");
    }
    return {};
}

QString deepLinkTargetToken(reducer::DeepLinkTarget target) {
    switch (target) {
    case reducer::DeepLinkTarget::Home:
        return QStringLiteral("home");
    case reducer::DeepLinkTarget::BindingDetail:
        return QStringLiteral("binding");
    case reducer::DeepLinkTarget::Controllers:
        return QStringLiteral("controllers");
    case reducer::DeepLinkTarget::ControllerDetail:
        return QStringLiteral("controller");
    case reducer::DeepLinkTarget::Connections:
        return QStringLiteral("connections");
    case reducer::DeepLinkTarget::PcDetail:
        return QStringLiteral("pc");
    case reducer::DeepLinkTarget::Settings:
        return QStringLiteral("settings");
    case reducer::DeepLinkTarget::Diagnostics:
        return QStringLiteral("diagnostics");
    case reducer::DeepLinkTarget::Setup:
        return QStringLiteral("setup");
    case reducer::DeepLinkTarget::Scan:
        return QStringLiteral("scan");
    case reducer::DeepLinkTarget::CustomConnection:
        return QStringLiteral("customConnection");
    case reducer::DeepLinkTarget::PairRelay:
        return QStringLiteral("pairRelay");
    }
    return QStringLiteral("home");
}

QVariantMap deepLinkToVariantMap(const reducer::DeepLink& link) {
    QVariantMap m;
    m.insert(QStringLiteral("target"), deepLinkTargetToken(link.target));
    m.insert(QStringLiteral("id"), QString::fromStdString(link.id));
    m.insert(QStringLiteral("address"), QString::fromStdString(link.address));
    m.insert(QStringLiteral("transport"), QString::fromStdString(link.transport));
    m.insert(QStringLiteral("name"), QString::fromStdString(link.name));
    m.insert(QStringLiteral("pin"), QString::fromStdString(link.pin));
    m.insert(QStringLiteral("udpPort"), link.udpPort);
    return m;
}

// Where the popover sends the user, and the fallback when a manifest carried no
// releaseNotesUrl (the field is advisory and may be dropped by validation).
constexpr const char* kReleasesPageUrl =
    "https://github.com/TinkerNorth/dish-linux/releases/latest";

// Satellite supports up to 16 virtual slots dynamically (D-66); Moonlight caps at 4.
constexpr int kDefaultSatelliteSlotCapacity = 16;
constexpr int kMoonlightSlotCapacity = 4;
// A raw-HID claim can hold the device while the kernel releases it; a REST
// round-trip that has not answered in 8 s means an unreachable host.
constexpr int kPathBudgetMs = 20'000;
constexpr int kBindBudgetMs = 8'000;
constexpr int kApplyTickMs = 250;

// The input inspector's poll: about thirty readings a second, the rate
// dish-android's inspector draws at.
constexpr int kInspectionPollMs = 33;
// "Capture this controller" asks the claim for what it kept this often, this many times.
constexpr int kCapturePollMs = 100;
constexpr int kCapturePolls = 20;

// The stick tests' clock. Monotonic, so a wall-clock step cannot end a capture.
std::int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The host row a Moonlight binding rides. A copy: rows() hands out a fresh list.
std::optional<source::moon::MoonlightRow> moonlightRowFor(dish::AppModel* model,
                                                          const QString& hostId) {
    for (const auto& row : model->moonlight()->rows()) {
        if (row.uuid == hostId) { return row; }
    }
    return std::nullopt;
}

// The support report's GET of one live session's snapshot; a link that could not be asked answers
// at once with nothing, so the collector is never left waiting for it.
void fetchSnapshotThrough(dish::AppModel* model, const QString& connectionKey, int timeoutMs,
                          const source::ConnectionSnapshotGateway::RawReply& reply) {
    const bool asked = model->wifi()->fetchConnectionDiagnostics(connectionKey, timeoutMs, reply);
    if (!asked) { reply(0, false, QByteArray()); }
}

} // namespace

AppViewModel::AppViewModel(dish::AppModel* model, QObject* parent)
    : QObject(parent), model_(model),
      playUiController_(model != nullptr ? model->multiStream() : nullptr,
                        model != nullptr ? model->notifications() : nullptr, this),
      slotModel_(this), bindingModel_(this), connectionModel_(this),
      appLibraryModel_(QStringLiteral("games"), this),
      appLaunchersModel_(QStringLiteral("launchers"), this), pointerLock_(this) {
    pointerLock_.setRelativeDeltaHandler([this](int dx, int dy) {
        if (model_->multiStream() != nullptr) {
            model_->multiStream()->input().sendPlayPointerRel(dx, dy, 0U, 0, 0,
                                                              /*includeButtons=*/false);
        }
    });
    QObject::connect(&playUiController_, &PlayUiController::overlayStackChanged, this,
                     &AppViewModel::syncGamepadOwnership);
    QObject::connect(&pointerLock_, &source::LinuxPointerLock::lockedChanged, this,
                     [this](bool) { emit pointerLockedChanged(); });
    model_->wifi()->setHandheldFormFactor(handheldMode());
    QObject::connect(model_, &dish::AppModel::stateChanged, this, &AppViewModel::onStateChanged);
    QObject::connect(model_, &dish::AppModel::slotRatesChanged, this,
                     &AppViewModel::onSlotRatesChanged);
    QObject::connect(model_, &dish::AppModel::errorMessage, this, &AppViewModel::errorMessage);
    QObject::connect(model_->notifications(), &source::DishNotifications::notificationPosted, this,
                     [this](const models::DishNotification& n) {
                         QString sev = QStringLiteral("error");
                         if (n.severity == models::DishNotification::Severity::Success ||
                             n.severity == models::DishNotification::Severity::Info) {
                             sev = QStringLiteral("success");
                         } else if (n.severity == models::DishNotification::Severity::Warn) {
                             sev = QStringLiteral("warning");
                         }
                         emit toastRequested(n.message, sev, n.actionLabel, n.actionToken);
                     });
    QObject::connect(model_->connections(), &composer::ConnectionCoordinator::connectionsChanged,
                     this, &AppViewModel::onConnectionsChanged);
    QObject::connect(model_, &dish::AppModel::rawJoystickInput, this,
                     &AppViewModel::onRawJoystickInput);

    QObject::connect(model_->wifi(), &net::WifiConnectionManager::discoveredChanged, this,
                     [this] { emit discoveredChanged(); });
    QObject::connect(model_->wifi(), &net::WifiConnectionManager::scanningChanged, this, [this] {
        refreshEmptySummaryText();
        emit scanningChanged();
    });
    QObject::connect(model_, &dish::AppModel::discoveryActiveChanged, this, [this] {
        refreshEmptySummaryText();
        emit discoveryActiveChanged();
    });

    // The Moonlight subsystem folds all of its changes (rows,
    // pairing PIN/phase) into moonlightChanged(), while scanning toggles
    // emit moonlightScanningChanged() to avoid unnecessary row teardown.
    QObject::connect(model_->moonlight(), &source::moon::MoonlightManager::rowsChanged, this,
                     [this] {
                         refreshReadyPcCounts();
                         emit moonlightChanged();
                     });
    QObject::connect(model_->moonlight(), &source::moon::MoonlightManager::scanningChanged, this,
                     [this] {
                         refreshEmptySummaryText();
                         emit moonlightScanningChanged();
                     });
    QObject::connect(model_->moonlight(), &source::moon::MoonlightManager::pairingChanged, this,
                     [this] { emit moonlightChanged(); });
    // No toast on a refusal: the binding flow and the pairing sheet both render
    // the refused state with copy that says what to do about it, and a second,
    // vaguer sentence over the top of it is noise.
    QObject::connect(model_->moonlight(), &source::moon::MoonlightManager::pairingFinished, this,
                     [this](const QString&, bool, const QString&) { emit moonlightChanged(); });
    QObject::connect(model_->moonlight(), &source::moon::MoonlightManager::probeFinished, this,
                     [this](const QString&) { emit moonlightChanged(); });
    QObject::connect(model_->moonlight(), &source::moon::MoonlightManager::appsChanged, this,
                     [this](const QString& uuid) {
                         emit moonlightAppsChanged(uuid);
                         emit moonlightChanged();
                     });
    QObject::connect(model_->wifi(), &net::WifiConnectionManager::reversePairingChanged, this,
                     [this] { emit reversePairingChanged(); });
    QObject::connect(model_, &dish::AppModel::catalogStateChanged, this,
                     [this] { emit emulateStateChanged(); });

    // The settings stores republish through StateSource Observables, not Qt
    // signals, so subscribe to turn a republish into our Qt NOTIFY.
    // emitCurrent=false: the getters read the initial values lazily.
    themeSub_ = model_->themeStore()->state().subscribe(
        [this](const source::ThemeMode&) { emit themeModeChanged(); }, false);
    crashSub_ = model_->crashStore()->state().subscribe(
        [this](bool) { emit crashReportingChanged(); }, false);
    backgroundSub_ = model_->backgroundStore()->state().subscribe(
        [this](const source::BackgroundPreferences&) {
            emit runInBackgroundChanged();
            emit startAtLoginChanged();
        },
        false);
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::showWindowRequested,
                     this, &AppViewModel::showWindowRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::openDiagnosticsRequested, this,
                     [this](const QString& activationToken) {
                         const reducer::DeepLink link{
                             reducer::DeepLinkTarget::Diagnostics, {}, {}, "auto", {}, 0};
                         emit deepLinkRequested(deepLinkToVariantMap(link), activationToken);
                     });
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::openSettingsRequested,
                     this, [this](const QString& activationToken) {
                         const reducer::DeepLink link{
                             reducer::DeepLinkTarget::Settings, {}, {}, "auto", {}, 0};
                         emit deepLinkRequested(deepLinkToVariantMap(link), activationToken);
                     });
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::quitRequested, this,
                     &AppViewModel::quitRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::trayAvailabilityChanged, this,
                     [this](bool) { emit trayAvailableChanged(); });
    onboardingSub_ = model_->onboardingStore()->state().subscribe(
        [this](const source::OnboardingState&) {
            const bool needed = !model_->onboardingStore()->welcomeCompleted();
            if (needed != onboardingNeeded_) {
                onboardingNeeded_ = needed;
                emit onboardingNeededChanged();
            }
        },
        false);
    onboardingNeeded_ = !model_->onboardingStore()->welcomeCompleted();

    // The updater publishes ONE slice; every update property reads this cache,
    // so the whole surface can never disagree with itself mid-frame.
    updateSub_ = model_->updates()->status().subscribe(
        [this](const reducer::UpdateStatus& status) {
            const bool prefsMoved = status.checksEnabled != update_.checksEnabled;
            update_ = status;
            emit updateChanged();
            if (prefsMoved) { emit updatePrefsChanged(); }
        },
        true);
    updatePrefsSub_ = model_->updatePreferenceStore()->state().subscribe(
        [this](const source::UpdatePreferences&) { emit updatePrefsChanged(); }, false);
    QObject::connect(model_->updates(), &update::UpdateChecker::notice, this,
                     [this](reducer::UpdateNotice notice, const QString& version) {
                         if (runningInFlatpak()) { return; }
                         emit updateNotice(updateNoticeToken(notice), version);
                     });

    keepAwakeSub_ = model_->wakeState().subscribe(
        [this](const composer::WakeState& wake) { onWakeState(wake); }, true);

    keepAwakePrefsSub_ = model_->keepAwakeStore()->state().subscribe(
        [this](const reducer::KeepAwakePreferences&) { emit keepAwakePrefsChanged(); }, false);

    QObject::connect(model_->featureSettings(), &FeatureSettings::changed, this, [this] {
        emit lightbarChanged();
        emit globalFeaturesChanged();
    });
    model_->wifi()->setDeviceName(uiPrefs_.deviceName());

    // WifiConnection::idFor(server) is already the stable id the sheet knows, so
    // the rejected-PIN forward is verbatim.
    QObject::connect(model_, &dish::AppModel::pairingFailed, this,
                     [this](const QString& connectionId, const QString& reason) {
                         emit pairingFailed(connectionId, reason);
                     });

    // The satellite refusing a controller descriptor is the authoritative
    // negative edge for the apply sequencer's Destination step.
    QObject::connect(model_->wifi(), &net::WifiConnectionManager::slotRegistrationFailed, this,
                     [this](const QString& slotId) {
                         if (apply_.phase != reducer::ApplyPhase::Binding ||
                             slotId != applySlotId_) {
                             return;
                         }
                         dispatchApply(reducer::apply_event::BindRejected{/*unreachable=*/false});
                     });

    // Only System follows the OS scheme; an explicit Light/Dark pick ignores it.
    if (auto* hints = QGuiApplication::styleHints()) {
        QObject::connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (model_->themeStore()->mode() != source::ThemeMode::System) { return; }
            ui::setActiveAppearance(ui::detectSystemAppearance());
            if (themeAppliedSink_) {
                themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark);
            }
            emit themeModeChanged();
        });
    }

    // ── Apply budgets ────────────────────────────────────────────────────────
    applyPathTimer_ = new QTimer(this);
    applyPathTimer_->setSingleShot(true);
    applyPathTimer_->setInterval(kPathBudgetMs);
    QObject::connect(applyPathTimer_, &QTimer::timeout, this,
                     [this] { dispatchApply(reducer::apply_event::PathTimedOut{}); });
    applyBindTimer_ = new QTimer(this);
    applyBindTimer_->setSingleShot(true);
    applyBindTimer_->setInterval(kBindBudgetMs);
    QObject::connect(applyBindTimer_, &QTimer::timeout, this,
                     [this] { dispatchApply(reducer::apply_event::BindTimedOut{}); });
    applyTickTimer_ = new QTimer(this);
    applyTickTimer_->setInterval(kApplyTickMs);
    QObject::connect(applyTickTimer_, &QTimer::timeout, this, &AppViewModel::onApplyTick);

    bluetoothPresent_ = source::bluetoothSysfsPresent();
    refreshBluetoothState();
    udevRuleInstalled_ = probeUdevRuleInstalled();

    QDBusConnection systemBus = QDBusConnection::systemBus();
    if (systemBus.isConnected()) {
        systemBus.connect(QStringLiteral("org.bluez"), QString(),
                          QStringLiteral("org.freedesktop.DBus.Properties"),
                          QStringLiteral("PropertiesChanged"),
                          QStringList{QStringLiteral("org.bluez.Adapter1")}, QString(), this,
                          SLOT(onBluezRadioEvent()));
        systemBus.connect(QStringLiteral("org.bluez"), QStringLiteral("/"),
                          QStringLiteral("org.freedesktop.DBus.ObjectManager"),
                          QStringLiteral("InterfacesAdded"), this, SLOT(onBluezRadioEvent()));
        systemBus.connect(QStringLiteral("org.bluez"), QStringLiteral("/"),
                          QStringLiteral("org.freedesktop.DBus.ObjectManager"),
                          QStringLiteral("InterfacesRemoved"), this, SLOT(onBluezRadioEvent()));
    }

    telemetryTimer_ = new QTimer(this);
    telemetryTimer_->setInterval(1'000);
    QObject::connect(telemetryTimer_, &QTimer::timeout, this, &AppViewModel::onTelemetryTick);

    // The recorder writes on the main thread, so the relay needs no hop.
    diagnosticsLogSub_ = model_->diagnosticsLog().subscribe(
        [this](const std::vector<reducer::DiagnosticsEvent>&) { emit diagnosticsLogChanged(); },
        false);
    controllerDbSub_ = model_->controllerDbStatus().subscribe(
        [this](const source::controllerdb::ControllerDbStatus&) { emit controllerDbChanged(); },
        false);
    controllerDbPrefsSub_ = model_->controllerDbPrefs()->state().subscribe(
        [this](const source::ControllerDbPreferences&) { emit controllerDbChanged(); }, false);
    outcomesSub_ = model_->padOutcomes()->state().subscribe(
        [this](const source::PadTestOutcomeMap&) { emit testOutcomesChanged(); }, false);
    QObject::connect(model_->bench(), &composer::FeedbackBenchCoordinator::benchChanged, this,
                     &AppViewModel::benchChanged);
    QObject::connect(model_->diagnosticsHandoff(), &source::DiagnosticsHandoff::handedOff, this,
                     &AppViewModel::diagnosticsMailHandedOff);
    QObject::connect(model_, &dish::AppModel::raiseWindowRequested, this,
                     [this] { emit showWindowRequested(QString()); });
    if (auto* screen = model_->multiStream()) {
        QObject::connect(screen, &composer::MultiStreamController::stateChanged, this,
                         [this, screen] {
                             const bool playOpen = screen->playSurfaceOpen();
                             if (!playOpen && pointerLock_.isLocked()) { pointerLock_.release(); }
                             syncGamepadOwnership();
                             syncAppLibraryModels();
                             emit screenStateChanged();
                         });
        QObject::connect(screen, &composer::MultiStreamController::appArtReady, this,
                         [this](const QString& connId, const QStringList& appIds) {
                             if (connId != boundAppLibraryPcId_ || appIds.isEmpty()) { return; }
                             const QVariantList fresh = playUiController_.allAppsFor(connId);
                             QHash<QString, QVariantMap> byId;
                             byId.reserve(appIds.size());
                             for (const QVariant& item : fresh) {
                                 const QVariantMap m = item.toMap();
                                 const QString id = m.value(QStringLiteral("appId")).toString();
                                 if (appIds.contains(id)) { byId.insert(id, m); }
                             }
                             if (byId.isEmpty()) { return; }
                             const auto updater = [&byId](AppLibraryRow& row) {
                                 const auto it = byId.constFind(row.appId);
                                 if (it == byId.constEnd()) { return; }
                                 const QVariantMap& m = it.value();
                                 row.hasArt = m.value(QStringLiteral("hasArt")).toBool();
                                 row.artAvailable =
                                     m.value(QStringLiteral("artAvailable")).toBool();
                                 row.artAspect = m.value(QStringLiteral("artAspect")).toString();
                                 row.artUrl = m.value(QStringLiteral("artUrl")).toString();
                                 row.hasHeroArt = m.value(QStringLiteral("hasHeroArt")).toBool();
                                 row.heroArtUrl = m.value(QStringLiteral("heroArtUrl")).toString();
                                 row.hasLogoArt = m.value(QStringLiteral("hasLogoArt")).toBool();
                                 row.logoArtUrl = m.value(QStringLiteral("logoArtUrl")).toString();
                             };
                             appLibraryModel_.notifyArtReady(connId, appIds, updater);
                             appLaunchersModel_.notifyArtReady(connId, appIds, updater);
                         });
        QObject::connect(screen, &composer::MultiStreamController::statsChanged, this,
                         &AppViewModel::screenStatsChanged);
        QObject::connect(screen, &composer::MultiStreamController::displayCapabilitiesChanged, this,
                         &AppViewModel::displayCapabilitiesChanged);
        QObject::connect(screen, &composer::MultiStreamController::streamSettingsChanged, this,
                         &AppViewModel::streamQuickSettingsChanged);
        QObject::connect(screen, &composer::MultiStreamController::raisePlayWindowRequested, this,
                         &AppViewModel::raisePlayWindowRequested);
    }
    if (auto* nav = model_->gamepadNav()) {
        QObject::connect(nav, &source::nav::GamepadNavBridge::activeFamilyChanged, this,
                         &AppViewModel::activeGamepadFamilyChanged);
        QObject::connect(nav, &source::nav::GamepadNavBridge::navigateDirection, this,
                         &AppViewModel::gamepadNavigate);
        QObject::connect(nav, &source::nav::GamepadNavBridge::confirmPressed, this,
                         &AppViewModel::gamepadConfirm);
        QObject::connect(nav, &source::nav::GamepadNavBridge::backPressed, this,
                         &AppViewModel::gamepadBack);
        QObject::connect(nav, &source::nav::GamepadNavBridge::secondaryActionPressed, this,
                         &AppViewModel::gamepadSecondary);
        QObject::connect(nav, &source::nav::GamepadNavBridge::tertiaryActionPressed, this,
                         &AppViewModel::gamepadTertiary);
        QObject::connect(nav, &source::nav::GamepadNavBridge::prevTabPressed, this,
                         &AppViewModel::gamepadPrevTab);
        QObject::connect(nav, &source::nav::GamepadNavBridge::nextTabPressed, this,
                         &AppViewModel::gamepadNextTab);
        QObject::connect(nav, &source::nav::GamepadNavBridge::playOverlayChordTriggered, this,
                         &AppViewModel::playOverlayChordTriggered);
        QObject::connect(nav, &source::nav::GamepadNavBridge::playModeToggleChordTriggered, this,
                         [this] {
                             togglePlayInputMode();
                             emit playModeToggleChordTriggered();
                         });
        QObject::connect(nav, &source::nav::GamepadNavBridge::sendGuideChordTriggered, this,
                         [this] { sendPlayGuideButton(); });
        QObject::connect(nav, &source::nav::GamepadNavBridge::oskToggleRequested, this,
                         &AppViewModel::playOskToggleRequested);
    }
    snapshotGateway_ = std::make_unique<source::ConnectionSnapshotGateway>(
        [model = model_](const QString& key, int timeoutMs,
                         const source::ConnectionSnapshotGateway::RawReply& reply) {
            fetchSnapshotThrough(model, key, timeoutMs, reply);
        });
    snapshotCollector_ = std::make_unique<composer::HostSnapshotCollector>(*snapshotGateway_);
    // Idle until a page arms an inspection.
    inspectionTimer_ = new QTimer(this);
    inspectionTimer_->setInterval(kInspectionPollMs);
    QObject::connect(inspectionTimer_, &QTimer::timeout, this, &AppViewModel::onInspectionTick);
    // Idle until the report page asks for a capture.
    captureTimer_ = new QTimer(this);
    captureTimer_->setInterval(kCapturePollMs);
    QObject::connect(captureTimer_, &QTimer::timeout, this, &AppViewModel::onCaptureTick);

    onStateChanged();
    onConnectionsChanged();
    onTelemetryTick();
    updateTelemetryTimer();
    syncGamepadOwnership();
}

// What the header strip reads off the connection list: how many are live, how many exist, and the
// name of the first live one, which is the label a single connection is shown by.
AppViewModel::ConnectionTally
AppViewModel::tallyConnections(const QList<models::ConnectionSummary>& conns) {
    ConnectionTally tally;
    for (const auto& c : conns) {
        if (c.live != models::LinkState::Connected) { continue; }
        ++tally.live;
        if (tally.firstLabel.isEmpty()) { tally.firstLabel = c.label; }
    }
    tally.total = static_cast<int>(conns.size());
    return tally;
}

// One live connection is shown by its own name rather than a count, because the count would say
// less than the label does.
QString AppViewModel::statusTextFor(const ConnectionTally& tally) const {
    if (tally.live == 0 && tally.total == 0) { return tr("No connections yet"); }
    if (tally.live == 0) { return tr("%n paired", "", tally.total); }
    if (tally.live == 1) { return tally.firstLabel; }
    return tr("%n online", "", tally.live);
}

// The plural rides the TOTAL, matching Android's status_connected_of: "1 of 1 online" reads
// singular, "2 of 5 online" plural.
QString AppViewModel::summaryTextFor(const ConnectionTally& tally) const {
    if (tally.live == 0 && tally.total == 0) {
        const bool searching = model_->discoveryActive() || model_->wifi()->isScanning() ||
                               model_->moonlight()->isScanning();
        return searching ? tr("Looking for PCs on your network…") : tr("No PCs yet");
    }
    if (tally.live == 0) { return tr("%n paired", "", tally.total); }
    return tr("%1 of %n online", "", tally.total).arg(tally.live);
}

void AppViewModel::refreshEmptySummaryText() {
    if (connectionCount_ != 0) { return; }
    const QString next = summaryTextFor(tallyConnections(model_->state().connections));
    if (next == summaryText_) { return; }
    summaryText_ = next;
    refreshReadyPcCounts();
    emit stateChanged();
}

namespace {

// Over the slots that can carry a binding: a receiver's card is never the pad to set up.
QString defaultPadSlotIdFor(const QList<models::ControllerSlot>& slotList, bool preferBuiltIn) {
    std::vector<const models::ControllerSlot*> candidates;
    std::vector<bool> hostBuiltIn;
    for (const auto& s : slotList) {
        if (!s.bindable) { continue; }
        candidates.push_back(&s);
        hostBuiltIn.push_back(s.hostBuiltIn);
    }
    const int index = reducer::defaultPadIndex(hostBuiltIn, preferBuiltIn);
    return index < 0 ? QString() : candidates[static_cast<std::size_t>(index)]->id;
}

QString defaultUnboundPadSlotIdFor(const QList<models::ControllerSlot>& slotList,
                                   bool preferBuiltIn) {
    std::vector<const models::ControllerSlot*> candidates;
    std::vector<bool> hostBuiltIn;
    for (const auto& s : slotList) {
        if (!s.bindable || s.waitingForController || s.boundConnectionId.has_value()) { continue; }
        candidates.push_back(&s);
        hostBuiltIn.push_back(s.hostBuiltIn);
    }
    const int index = reducer::defaultPadIndex(hostBuiltIn, preferBuiltIn);
    return index < 0 ? QString() : candidates[static_cast<std::size_t>(index)]->id;
}

} // namespace

void AppViewModel::publishSlotCounts(const MainUiState& st) {
    slotCount_ = static_cast<int>(st.slotList.size());
    const bool preferBuiltIn = handheldMode();
    defaultPadSlotId_ = defaultPadSlotIdFor(st.slotList, preferBuiltIn);
    defaultUnboundPadSlotId_ = defaultUnboundPadSlotIdFor(st.slotList, preferBuiltIn);
    int bound = 0;
    int unboundBindable = 0;
    for (const auto& s : st.slotList) {
        if (s.boundConnectionId.has_value()) {
            ++bound;
        } else if (s.bindable && !s.waitingForController) {
            ++unboundBindable;
        }
    }
    boundSlotCount_ = bound;
    unboundBindableSlotCount_ = unboundBindable;
    streamingSlotCount_ = composer::streamingSlotCount(st.slotList);
    updateTelemetryTimer();
    syncGamepadOwnership();
}

void AppViewModel::refreshReadyPcCounts() {
    int count = 0;
    QString firstName;
    for (const auto& r : model_->connections()->connections().value()) {
        const QString id = QString::fromStdString(r.id);
        if (!model_->wifi()->hasPersistedPairing(id)) { continue; }
        if (reducer::isLiveLink(r.live) || r.live == reducer::UiLinkState::Ready) {
            ++count;
            if (firstName.isEmpty()) { firstName = QString::fromStdString(r.label); }
        }
    }
    for (const auto& moon : model_->moonlight()->rows()) {
        const bool ready =
            moon.paired &&
            (moon.discovered || moon.link == source::moon::MoonlightLinkState::Live) &&
            moon.phase != moonlight::HostPhase::Failed;
        if (ready) {
            ++count;
            if (firstName.isEmpty()) { firstName = moon.name.isEmpty() ? moon.address : moon.name; }
        }
    }
    if (count == readyPcCount_ && firstName == firstReadyPcName_) { return; }
    readyPcCount_ = count;
    firstReadyPcName_ = firstName;
    emit readyPcsChanged();
}

void AppViewModel::publishPairingTarget(const MainUiState& st) {
    pairingActive_ = st.pairingTarget.has_value();
    pairingServerName_ = pairingActive_ ? st.pairingTarget->name : QString();
    pairingServerId_ = pairingActive_ ? st.pairingTarget->id() : QString();
}

void AppViewModel::onStateChanged() {
    const auto& st = model_->state();

    const ConnectionTally tally = tallyConnections(st.connections);
    onlineCount_ = tally.live;
    connectionCount_ = tally.total;
    firstOnlineName_ = tally.firstLabel;
    statusText_ = statusTextFor(tally);
    summaryText_ = summaryTextFor(tally);
    busy_ = st.busy;

    publishSlotCounts(st);
    publishPairingTarget(st);

    const std::vector<reducer::SlotIdentityInfo> currentIdentities = currentSlotIdentities();
    for (const auto& info : currentIdentities) {
        if (!info.id.empty()) { knownSlotIdentities_[info.id] = info; }
    }

    QSet<QString> currentIdSet;
    currentIdSet.reserve(st.slotList.size());
    QHash<QString, bool> nextBound;
    for (const auto& s : st.slotList) {
        currentIdSet.insert(s.id);
        nextBound.insert(s.id, s.boundConnectionId.has_value());
    }

    for (const auto& prev : lastSlotIdentities_) {
        const QString prevId = QString::fromStdString(prev.id);
        if (currentIdSet.contains(prevId)) { continue; }
        const std::string migrated = reducer::resolveSlotIdentity(prev.id, knownSlotIdentities_,
                                                                  currentIdentities, false, false);
        if (migrated.empty() || migrated == prev.id) { continue; }
        const QString toId = QString::fromStdString(migrated);
        bool wasAlreadyPresent = false;
        for (const auto& oldS : lastSlotIdentities_) {
            if (oldS.id == migrated) {
                wasAlreadyPresent = true;
                break;
            }
        }
        if (wasAlreadyPresent) { continue; }

        if (!lastSlotBound_.value(prevId, false) && !nextBound.value(toId, false)) {
            source::SlotSwitchStores stores{
                *model_->motionEnabledStore(), *model_->rumbleEnabledStore(),
                *model_->micEnabledStore(), *model_->speakerEnabledStore()};
            source::carrySlotSwitches(stores, prev.id, migrated);
            model_->featureSettings()->carrySlotLightbar(prevId, toId);
        }
        const std::optional<std::string> prevPick = model_->trackpadPickStore()->pickFor(prev.id);
        const std::optional<std::string> migratedPick =
            model_->trackpadPickStore()->pickFor(migrated);
        if (prevPick.has_value() && !prevPick->empty() &&
            (!migratedPick.has_value() || migratedPick->empty())) {
            model_->setSlotTrackpadPick(toId, *prevPick);
        }
    }
    lastSlotIdentities_ = currentIdentities;
    lastSlotBound_ = std::move(nextBound);

    slotModel_.setState(st.slotList);
    QList<models::ControllerSlot> boundOnly;
    boundOnly.reserve(st.slotList.size());
    for (const auto& s : st.slotList) {
        if (s.boundConnectionId.has_value()) { boundOnly.append(s); }
    }
    bindingModel_.setState(boundOnly);

    // Best-effort: the sheet reads a rising online count as "a pair just landed".
    if (tally.live > lastOnlineCount_) { emit pairingSucceeded(); }
    lastOnlineCount_ = tally.live;

    // Emit deadzonesChanged() only when the deadzone device list or values actually moved.
    emitDeadzonesIfChanged();

    refreshReadyPcCounts();
    emit stateChanged();
}

void AppViewModel::onSlotRatesChanged() {
    const auto& allSlots = model_->state().slotList;
    slotModel_.updateLiveRates(allSlots);
    QList<models::ControllerSlot> boundOnly;
    boundOnly.reserve(allSlots.size());
    for (const auto& s : allSlots) {
        if (s.boundConnectionId.has_value()) { boundOnly.append(s); }
    }
    bindingModel_.updateLiveRates(boundOnly);
    emit slotRatesChanged();
}

void AppViewModel::emitDeadzonesIfChanged() {
    const QVariantList next = deadzoneDevices();
    if (next == lastDeadzoneDevices_) { return; }
    lastDeadzoneDevices_ = next;
    emit deadzonesChanged();
}

void AppViewModel::onConnectionsChanged() {
    const auto rows = model_->connections()->connections().value();
    const bool hostsMoved = connectionModel_.setRows(rows);
    // The slot models' bound-satellite join reads the same derived rows.
    slotModel_.setConnectionRows(rows);
    bindingModel_.setConnectionRows(rows);

    // Keyed on the PERSISTED paired id SET rather than transient unpaired
    // connections created mid-pairing, so unpaired discovered PCs remain in
    // "Found on network" until pairing succeeds.
    QSet<QString> ids;
    ids.reserve(static_cast<qsizetype>(rows.size()));
    for (const auto& row : rows) {
        const QString id = QString::fromStdString(row.id);
        if (model_->wifi()->hasPersistedPairing(id)) { ids.insert(id); }
    }
    if (ids != connectionRowIds_) {
        connectionRowIds_ = std::move(ids);
        emit discoveredChanged();
    }
    if (hostsMoved) { emit diagnosticsHostsChanged(); }
    refreshReadyPcCounts();
}

void AppViewModel::onTelemetryTick() {
    const auto snap = model_->processor()->drainTelemetry();
    if (snap.events == eventsPerSec_ && snap.sends == sendsPerSec_ &&
        snap.totalSent == totalSent_) {
        return;
    }
    eventsPerSec_ = snap.events;
    sendsPerSec_ = snap.sends;
    totalSent_ = snap.totalSent;
    emit telemetryChanged();
}

// Derived on read so no second cache can drift from discoveredServers().
int AppViewModel::foundCount() const { return static_cast<int>(discoveredServers().size()); }

bool AppViewModel::railCollapsed() const { return uiPrefs_.railCollapsed(); }

void AppViewModel::setRailCollapsed(bool collapsed) {
    if (uiPrefs_.railCollapsed() == collapsed) { return; }
    uiPrefs_.setRailCollapsed(collapsed);
    emit railCollapsedChanged();
}

bool AppViewModel::lightbarFollowGame() const {
    return model_->featureSettings()->lightbarMode() == LightbarMode::FollowGame;
}

void AppViewModel::setLightbarFollowGame(bool followGame) {
    model_->featureSettings()->setLightbarMode(followGame ? LightbarMode::FollowGame
                                                          : LightbarMode::Off);
    emit lightbarChanged();
    emit globalFeaturesChanged();
}

bool AppViewModel::globalMotionEnabled() const {
    return model_->featureSettings()->motionEnabled();
}

void AppViewModel::setGlobalMotionEnabled(bool enabled) {
    model_->featureSettings()->setMotionEnabled(enabled);
}

bool AppViewModel::globalRumbleEnabled() const {
    return model_->featureSettings()->rumbleEnabled();
}

void AppViewModel::setGlobalRumbleEnabled(bool enabled) {
    model_->featureSettings()->setRumbleEnabled(enabled);
}

bool AppViewModel::globalTouchpadEnabled() const {
    return model_->featureSettings()->touchpadEnabled();
}

void AppViewModel::setGlobalTouchpadEnabled(bool enabled) {
    model_->featureSettings()->setTouchpadEnabled(enabled);
}

bool AppViewModel::probeUdevRuleInstalled() const {
    if (!reducer::shouldProbeHostUdevPaths(runningInFlatpak())) { return false; }
    if (udevRuleProbeForTest_) { return udevRuleProbeForTest_(); }
    return QFile::exists(QStringLiteral("/etc/udev/rules.d/70-dish-hidraw.rules")) ||
           QFile::exists(QStringLiteral("/usr/lib/udev/rules.d/70-dish-hidraw.rules")) ||
           QFile::exists(QStringLiteral("/lib/udev/rules.d/70-dish-hidraw.rules"));
}

bool AppViewModel::hasUdevRuleInstalled() const { return udevRuleInstalled_; }

void AppViewModel::refreshUdevRuleState() {
    const bool installed = probeUdevRuleInstalled();
    if (installed == udevRuleInstalled_) { return; }
    udevRuleInstalled_ = installed;
    emit udevRuleInstalledChanged();
}

QString AppViewModel::defaultDeviceName() const {
    const QString host = QHostInfo::localHostName();
    return host.isEmpty() ? QStringLiteral("Linux") : host;
}

QString AppViewModel::deviceName() const {
    const QString saved = uiPrefs_.deviceName();
    return saved.isEmpty() ? defaultDeviceName() : saved;
}

void AppViewModel::setDeviceName(const QString& name) {
    uiPrefs_.setDeviceName(name);
    model_->wifi()->setDeviceName(uiPrefs_.deviceName());
    emit deviceNameChanged();
}

qreal AppViewModel::uiScale() const { return uiPrefs_.uiScale(); }

void AppViewModel::setUiScale(qreal scale) {
    const qreal before = uiPrefs_.uiScale();
    uiPrefs_.setUiScale(scale);
    if (std::abs(uiPrefs_.uiScale() - before) > 1e-4) { emit uiScaleChanged(); }
}

bool AppViewModel::hasRememberedTypeForHost(const QString& connectionId,
                                            const QString& slotId) const {
    return model_->hasRememberedTypeForConnection(connectionId, effectiveSlotId(slotId));
}

void AppViewModel::bindSlot(const QString& slotId, const QString& connectionId) {
    const QString eff = effectiveSlotId(slotId);
    // A slot drives one destination: a satellite bind retires the slot's standing Moonlight
    // binding.
    model_->moonlight()->forgetBinding(eff);
    model_->hub()->bind(eff, connectionId);
}

void AppViewModel::unbindSlot(const QString& slotId) {
    // One verb for both destination kinds: a slot rides a satellite OR a
    // Moonlight host, and every caller means the same thing by Unbind.
    const QString eff = effectiveSlotId(slotId);
    model_->moonlight()->forgetBinding(eff);
    if (!model_->moonlightBoundHostFor(eff).isEmpty()) {
        model_->unbindMoonlightSlot(eff);
        return;
    }
    model_->hub()->unbind(eff);
}

namespace {
// A synthetic slot's id packs its pad's model, so it parses; a receiver slot's
// pick is its model's, shared by the receiver's other slots. An SDL slot's id
// ("sdl:<iid>") does not parse, and falls back to the bridge device list.
// nullopt means neither yields an identity.
std::optional<std::pair<int, int>> resolveSlotVidPid(dish::AppModel* model, const QString& slotId) {
    if (const auto pad = reducer::parseDirectSlotId(slotId.toStdString())) {
        return std::make_pair(pad->vendorId, pad->productId);
    }
    for (const auto& d : model->bridge()->devices()) {
        if (d.id == slotId) {
            if (d.vendorId == 0 || d.productId == 0) { return std::nullopt; }
            return std::make_pair(d.vendorId, d.productId);
        }
    }
    return std::nullopt;
}
} // namespace

void AppViewModel::setSlotPath(const QString& slotId, const QString& choice) {
    auto* usb = model_->usbManager();
    if (usb == nullptr) { return; }
    const auto vidPid = resolveSlotVidPidFor(slotId);
    if (!vidPid.has_value()) { return; }
    const auto [vendorId, productId] = *vidPid;
    // "auto" clears the override and lets the resolution policy decide.
    if (choice == QLatin1String("auto")) {
        usb->clearChoice(vendorId, productId);
    } else if (choice == QLatin1String("direct")) {
        usb->setPathChoice(vendorId, productId, reducer::PathChoice::Direct);
    } else if (choice == QLatin1String("standard")) {
        usb->setPathChoice(vendorId, productId, reducer::PathChoice::Standard);
    }
    // An unrecognised string is ignored. A real pick triggers AppModel's rebuild,
    // which re-emits stateChanged, so the slot roles need no NOTIFY of their own.
}

QVariantList AppViewModel::carriedPads(const QString& connectionId) const {
    QVariantList out;
    for (const auto& pad : reducer::carriedPads(model_->state().slotList, connectionId)) {
        QVariantMap row;
        row[QStringLiteral("slotId")] = pad.slotId;
        row[QStringLiteral("name")] = pad.name;
        row[QStringLiteral("emulateName")] = pad.emulateName;
        out.append(row);
    }
    return out;
}

int AppViewModel::slotOrdinal(const QString& slotId, const QString& connectionId) const {
    return reducer::slotOrdinalOnConnection(model_->state().slotList, slotId, connectionId);
}

QVariantList AppViewModel::availableConnectionsForSlot(const QString& slotId) const {
    const auto& st = model_->state();

    // The holdover the picker keeps even while that connection is offline.
    std::optional<QString> boundConnectionId;
    for (const auto& s : st.slotList) {
        if (s.id == slotId) {
            boundConnectionId = s.boundConnectionId;
            break;
        }
    }

    // Candidates are the connections not bound to ANOTHER slot. This slot's own
    // binding stays in, because the reducer's holdover has to see it.
    QList<models::ConnectionSummary> candidates;
    for (const auto& c : st.connections) {
        const bool boundElsewhere = c.boundSlotId.has_value() && *c.boundSlotId != slotId;
        if (!boundElsewhere) { candidates.append(c); }
    }

    QVariantList out;
    for (const auto& c : reducer::connectionsVisibleInPicker(candidates, boundConnectionId)) {
        QVariantMap m;
        m[QStringLiteral("connectionId")] = c.id;
        m[QStringLiteral("label")] = c.label;
        m[QStringLiteral("dotColor")] = dotColorToken(c.live);
        m[QStringLiteral("glyph")] = glyphToken(c.live);
        out.append(m);
    }
    return out;
}

void AppViewModel::refreshEmulate(const QString& slotId) { model_->refreshCatalogForSlot(slotId); }

bool AppViewModel::emulateLoading() const {
    // Loading means "loading AND nothing to show": once types are cached, a
    // background revalidate shows them stale rather than a blank spinner.
    const auto& s = model_->catalogState();
    return s.isLoading() && !s.hasData();
}

QString AppViewModel::emulateError() const {
    // The core carries a reason code, never a string, so the localization
    // happens here at the UI edge. "" means there is no error to show.
    const auto& s = model_->catalogState();
    if (!s.isError() || !s.error.has_value()) { return {}; }
    switch (*s.error) {
    case source::CatalogError::Unreachable:
        return tr("Couldn’t reach the satellite to load controller types.");
    case source::CatalogError::ServerError:
        return tr("The satellite couldn’t provide controller types right now.");
    case source::CatalogError::Malformed:
        return tr("The satellite sent an unreadable controller-type list.");
    }
    return {};
}

bool AppViewModel::emulateStale() const { return model_->catalogState().stale; }

namespace {
QVariantList typeRows(const QList<composer::PickableType>& types) {
    QVariantList out;
    for (const auto& t : types) {
        QVariantMap m;
        m[QStringLiteral("type")] = t.type;
        m[QStringLiteral("slug")] = t.slug;
        m[QStringLiteral("name")] = t.name;
        m[QStringLiteral("shortName")] = t.shortName;
        m[QStringLiteral("description")] = t.description;
        m[QStringLiteral("known")] = t.known;
        out.append(m);
    }
    return out;
}
} // namespace

QVariantList AppViewModel::emulateTypes(const QString& slotId) const {
    return typeRows(model_->pickableTypesFor(effectiveSlotId(slotId)));
}

int AppViewModel::emulateCurrentType(const QString& slotId) const {
    return model_->currentTypeFor(effectiveSlotId(slotId));
}

void AppViewModel::refreshEmulateForHost(const QString& connectionId, bool force) {
    model_->refreshCatalogForConnection(connectionId, force);
}

QVariantList AppViewModel::emulateTypesForHost(const QString& connectionId) const {
    return typeRows(model_->pickableTypesForConnection(connectionId));
}

int AppViewModel::emulateCurrentTypeForHost(const QString& connectionId,
                                            const QString& slotId) const {
    return model_->currentTypeForConnection(connectionId, effectiveSlotId(slotId));
}

void AppViewModel::setControllerType(const QString& slotId, int type) {
    model_->setSlotControllerType(effectiveSlotId(slotId), type);
}

void AppViewModel::startDiscovery() { model_->wifi()->startDiscovery(); }

bool AppViewModel::isScanning() const { return model_->wifi()->isScanning(); }

bool AppViewModel::discoveryActive() const { return model_->discoveryActive(); }

void AppViewModel::setDiscoverySurfaceActive(bool active) {
    model_->setDiscoverySurfaceActive(active);
}

void AppViewModel::rescanAll() { model_->rescanNow(); }

namespace {

QString moonlightLinkToken(source::moon::MoonlightLinkState link) {
    switch (link) {
    case source::moon::MoonlightLinkState::Linking:
        return QStringLiteral("linking");
    case source::moon::MoonlightLinkState::Live:
        return QStringLiteral("live");
    case source::moon::MoonlightLinkState::Failed:
        return QStringLiteral("failed");
    case source::moon::MoonlightLinkState::Idle:
    default:
        return QStringLiteral("idle");
    }
}

} // namespace

namespace {

reducer::HostProtocol hostProtocolForMoonlightVendor(const QString& vendor) {
    if (vendor == QLatin1String("punktfunk")) { return reducer::HostProtocol::Punktfunk; }
    if (vendor == QLatin1String("apollo")) { return reducer::HostProtocol::Apollo; }
    if (vendor == QLatin1String("vibepollo")) { return reducer::HostProtocol::Vibepollo; }
    if (vendor == QLatin1String("sunshine")) { return reducer::HostProtocol::Sunshine; }
    if (vendor == QLatin1String("wolf")) { return reducer::HostProtocol::Wolf; }
    return reducer::HostProtocol::MoonlightUnknown;
}

} // namespace

QVariantList AppViewModel::moonlightHosts() const {
    // D-98 LAN Host Dedup: merge discovered unpaired Moonlight broadcasts
    // sharing the same LAN IPv4 or MAC with a paired or discovered Satellite
    // PC so dual-protocol PCs render once under their primary protocol.
    std::vector<reducer::HostCandidate> candidates;
    for (const auto& r : model_->connections()->connections().value()) {
        const QString id = QString::fromStdString(r.id);
        reducer::HostCandidate c;
        c.id = r.id;
        c.name = r.label;
        c.ipv4 = r.ip;
        c.protocol = reducer::HostProtocol::Satellite;
        c.paired = model_->wifi()->hasPersistedPairing(id);
        candidates.push_back(std::move(c));
    }
    for (const auto& s : model_->wifi()->discoveredServers()) {
        reducer::HostCandidate c;
        c.id = s.id().toStdString();
        c.name = s.name.toStdString();
        c.ipv4 = s.ip.toStdString();
        c.protocol = reducer::HostProtocol::Satellite;
        c.paired = model_->wifi()->hasPersistedPairing(s.id());
        candidates.push_back(std::move(c));
    }
    const auto moonRows = model_->moonlight()->rows();
    for (const auto& row : moonRows) {
        reducer::HostCandidate c;
        c.id = row.uuid.toStdString();
        c.name = row.name.toStdString();
        c.ipv4 = row.address.toStdString();
        c.mac = row.macAddress.toStdString();
        c.protocol = hostProtocolForMoonlightVendor(row.vendor);
        c.paired = row.paired;
        candidates.push_back(std::move(c));
    }
    const auto deduped = reducer::deduplicateLanHosts(candidates);
    QSet<QString> suppressedMoonlightIds;
    for (const auto& group : deduped) {
        for (const auto& alt : group.alternates) {
            if (alt.protocol != reducer::HostProtocol::Satellite && !alt.paired) {
                suppressedMoonlightIds.insert(QString::fromStdString(alt.id));
            }
        }
    }

    QVariantList out;
    for (const auto& row : moonRows) {
        if (suppressedMoonlightIds.contains(row.uuid)) { continue; }
        QVariantMap m;
        m[QStringLiteral("uuid")] = row.uuid;
        m[QStringLiteral("name")] = row.name;
        m[QStringLiteral("address")] = row.address;
        m[QStringLiteral("paired")] = row.paired;
        m[QStringLiteral("discovered")] = row.discovered;
        m[QStringLiteral("link")] = moonlightLinkToken(row.link);
        m[QStringLiteral("trust")] = QString::fromLatin1(moonlight::hostTrustToken(row.trust));
        m[QStringLiteral("phase")] = QString::fromLatin1(moonlight::hostPhaseToken(row.phase));
        m[QStringLiteral("controllers")] = row.controllers;
        m[QStringLiteral("appId")] = row.lastAppId;
        m[QStringLiteral("appName")] = row.lastAppName;
        m[QStringLiteral("lastAppName")] = row.lastAppName;
        m[QStringLiteral("controllerType")] = row.controllerType;
        m[QStringLiteral("vendor")] = row.vendor;
        m[QStringLiteral("macAddress")] = row.macAddress;
        // The link-tier cue, vended like every other token so the page never
        // decides a Moonlight host's rank on its own.
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Moonlight));
        out.append(m);
    }
    return out;
}

bool AppViewModel::moonlightScanning() const { return model_->moonlight()->isScanning(); }

bool AppViewModel::moonlightPairingActive() const { return model_->moonlight()->pairingActive(); }

QString AppViewModel::moonlightPairingPin() const { return model_->moonlight()->pairingPin(); }

QString AppViewModel::moonlightPairingHost() const {
    return model_->moonlight()->pairingHostUuid();
}

int AppViewModel::moonlightAutoType() const { return repository::kMoonlightControllerTypeAuto; }

void AppViewModel::scanMoonlight() { model_->moonlight()->startDiscovery(); }

void AppViewModel::addMoonlightHost(const QString& address, const QString& name) {
    if (!address.trimmed().isEmpty()) {
        model_->moonlight()->addManualHost(address.trimmed(), name.trimmed());
    }
}

void AppViewModel::pairMoonlight(const QString& uuid) { model_->moonlight()->pair(uuid); }

void AppViewModel::cancelMoonlightPairing() { model_->moonlight()->cancelPairing(); }

void AppViewModel::forgetMoonlight(const QString& uuid) { model_->forgetMoonlightHost(uuid); }

void AppViewModel::probeMoonlightHost(const QString& uuid) { model_->moonlight()->probe(uuid); }

void AppViewModel::refreshMoonlightApps(const QString& uuid) {
    model_->moonlight()->refreshApps(uuid);
}

QVariantList AppViewModel::moonlightApps(const QString& uuid) const {
    QVariantList out;
    for (const auto& app : model_->moonlight()->apps(uuid)) {
        QVariantMap m;
        m[QStringLiteral("id")] = app.id;
        m[QStringLiteral("title")] = app.title;
        out.append(m);
    }
    return out;
}

void AppViewModel::setMoonlightApp(const QString& uuid, const QString& appId,
                                   const QString& appName) {
    model_->moonlight()->setLastApp(uuid, appId, appName);
}

void AppViewModel::quitMoonlightApp(const QString& uuid) { model_->moonlight()->quitHostApp(uuid); }

bool AppViewModel::isMoonlightHost(const QString& hostId) const {
    return model_->moonlight()->knows(hostId);
}

// The host's name and the app the binding would show. The RUNNING app wins over the remembered
// pick: a binding that joins a session must name what is actually up, never what we would have
// started. The refusal rides along because the same session carries it.
void AppViewModel::addMoonlightAppFields(QVariantMap& m, const QString& uuid) const {
    auto* manager = model_->moonlight();
    QString hostName;
    QString appId;
    QString appName;
    if (const auto row = manager->row(uuid)) {
        hostName = row->name;
        appId = row->lastAppId;
        appName = row->lastAppName;
    }
    QString refusal;
    if (const auto* session = manager->session(uuid)) {
        if (!session->appId().isEmpty()) {
            appId = session->appId();
            appName = session->appName();
        }
        refusal = session->refusalMessage();
    }
    m[QStringLiteral("refusal")] = refusal;
    m[QStringLiteral("hostName")] = hostName;
    m[QStringLiteral("appId")] = appId;
    m[QStringLiteral("appName")] = appName;
}

// 1-based, the way the copy counts: "controller 2 of 4". Zero means this binding holds no number
// yet; a binding still to be placed counts after the ones already riding the host.
int AppViewModel::moonlightControllerOrdinal(const QString& slotId, int otherControllers) const {
    if (const auto number = model_->moonlight()->controllerNumber(slotId)) {
        return static_cast<int>(*number) + 1;
    }
    return slotId.isEmpty() ? 0 : otherControllers + 1;
}

QVariantMap AppViewModel::moonlightSession(const QString& uuid, const QString& slotId) const {
    auto* manager = model_->moonlight();
    const auto inputs = manager->uiInputs(uuid, slotId);
    const auto state = moonlight::sessionUiState(inputs);

    QVariantMap m;
    m[QStringLiteral("state")] = QString::fromLatin1(moonlight::sessionUiToken(state));
    m[QStringLiteral("blocksApply")] = moonlight::sessionUiBlocksApply(state);
    m[QStringLiteral("trust")] =
        QString::fromLatin1(moonlight::hostTrustToken(moonlight::hostTrust(inputs)));
    m[QStringLiteral("controllers")] = manager->controllerCount(uuid);
    m[QStringLiteral("maxControllers")] = static_cast<int>(moonlight::kMaxPads);
    // PairingRefused is one state and several reasons, and they want different
    // advice: a rejected PIN is "try again", a host that never answered is
    // "check it is switched on". The token; the copy is QML's.
    m[QStringLiteral("pairingReason")] = manager->pairingRefusedReason(uuid);
    addMoonlightAppFields(m, uuid);
    m[QStringLiteral("controllerNumber")] =
        moonlightControllerOrdinal(slotId, inputs.otherControllers);
    return m;
}

int AppViewModel::moonlightResolvedType(const QString& slotId, int candidateType) const {
    bool hasMotion = false;
    const QString eff = effectiveSlotId(slotId);
    if (const auto* slot = slotById(eff)) { hasMotion = slot->capabilities.hasMotion; }
    return moonlight::resolveControllerType(candidateType, hasMotion);
}

QString AppViewModel::moonlightBoundHost(const QString& slotId) const {
    return model_->moonlightBoundHostFor(effectiveSlotId(slotId));
}

int AppViewModel::moonlightBindingType(const QString& hostId, const QString& slotId) const {
    return model_->moonlightBindingType(hostId, effectiveSlotId(slotId));
}

void AppViewModel::setMoonlightControllerType(const QString& uuid, int type) {
    model_->moonlight()->setControllerType(uuid, type);
}

void AppViewModel::bindMoonlight(const QString& slotId, const QString& uuid) {
    const QString eff = effectiveSlotId(slotId);
    repository::MoonlightBinding standing;
    standing.slotId = eff;
    standing.hostUuid = uuid;
    standing.controllerType = model_->moonlightBindingType(uuid, eff);
    for (const auto& slot : model_->state().slotList) {
        if (slot.id == eff) { standing.padIdentity = slot.padIdentity; }
    }
    model_->moonlight()->rememberBinding(standing);
    model_->bindMoonlightSlot(eff, uuid);
}

void AppViewModel::unbindMoonlight(const QString& slotId) {
    const QString eff = effectiveSlotId(slotId);
    model_->moonlight()->forgetBinding(eff);
    model_->unbindMoonlightSlot(eff);
}

QVariantList AppViewModel::discoveredServers() const {
    // The one-spot rule: a satellite that already has a persisted pairing
    // renders in Paired, so FOUND keeps unpaired servers (including those
    // currently undergoing pairing) until pairing actually succeeds.
    QSet<QString> rowIds;
    for (const auto& row : model_->connections()->connections().value()) {
        const QString id = QString::fromStdString(row.id);
        if (model_->wifi()->hasPersistedPairing(id)) { rowIds.insert(id); }
    }
    QVariantList out;
    for (const auto& s :
         reducer::serversVisibleInFound(model_->wifi()->discoveredServers(), rowIds)) {
        QVariantMap m;
        m[QStringLiteral("name")] = s.name;
        m[QStringLiteral("ip")] = s.ip;
        m[QStringLiteral("udpPort")] = s.udpPort;
        m[QStringLiteral("pairPort")] = s.pairPort;
        m[QStringLiteral("httpPort")] = s.httpPort;
        m[QStringLiteral("machineId")] = s.machineId;
        m[QStringLiteral("source")] = models::discoverySourceLabel(s.source);
        m[QStringLiteral("id")] = s.id();
        m[QStringLiteral("tier")] =
            tokens::tierToken(reducer::linkTierFor(reducer::ConnectionKind::Satellite));
        out.append(m);
    }
    return out;
}

void AppViewModel::connectByServerId(const QString& serverId) {
    for (const auto& s : model_->wifi()->discoveredServers()) {
        if (s.id() == serverId) {
            model_->wifi()->connectTo(s);
            return;
        }
    }
}

void AppViewModel::reconnectConnection(const QString& connectionId) {
    model_->connections()->reconnectConnection(connectionId);
}

void AppViewModel::disconnectConnection(const QString& connectionId) {
    if (model_->moonlight()->knows(connectionId)) {
        model_->moonlight()->disconnectHost(connectionId);
        return;
    }
    model_->connections()->disconnectConnection(connectionId);
}

void AppViewModel::forgetConnection(const QString& connectionId) {
    model_->forgetRememberedTypesForConnection(connectionId);
    model_->connections()->forgetConnection(connectionId);
}

void AppViewModel::addHostByAddress(const QString& rawAddress) {
    addCustomConnection(rawAddress, QStringLiteral("auto"), QString(), 0);
}

QString AppViewModel::moonlightCustomError(const QString& host, int httpPort,
                                           reducer::TransportFailure failure,
                                           int httpStatus) const {
    if (failure == reducer::TransportFailure::Refused) {
        return tr("That machine is reachable, but no Moonlight host is listening on port %1.")
            .arg(httpPort);
    }
    if (failure == reducer::TransportFailure::TimedOut) {
        return tr("%1 did not answer in time on port %2. Check that it is awake and on the same "
                  "network.")
            .arg(host)
            .arg(httpPort);
    }
    if (httpStatus != 0) {
        return tr("The host at %1:%2 did not answer as a Moonlight host.").arg(host).arg(httpPort);
    }
    return tr("Could not reach %1:%2. Check the address and make sure Sunshine, Apollo, or Wolf "
              "is running.")
        .arg(host)
        .arg(httpPort);
}

void AppViewModel::cancelCustomConnection() {
    ++customConnectionGen_;
    model_->wifi()->cancelCustomAddress();
    model_->moonlight()->cancelCustomProbe();
    if (customConnectionBusy_ || !customConnectionError_.isEmpty()) {
        customConnectionBusy_ = false;
        customConnectionError_.clear();
        emit customConnectionStateChanged();
    }
}

void AppViewModel::clearCustomConnectionState() {
    if (!customConnectionBusy_ && !customConnectionError_.isEmpty()) {
        customConnectionError_.clear();
        emit customConnectionStateChanged();
    }
}

bool AppViewModel::addCustomConnection(const QString& rawAddress, const QString& transport,
                                       const QString& name, int udpPort) {
    net::CustomTransport requested = net::CustomTransport::Auto;
    const QString lowerTransport = transport.trimmed().toLower();
    if (lowerTransport == QLatin1String("satellite")) {
        requested = net::CustomTransport::Satellite;
    } else if (lowerTransport == QLatin1String("moonlight")) {
        requested = net::CustomTransport::Moonlight;
    }

    const auto parsed = net::parseCustomConnection(rawAddress.toStdString(), requested);
    if (!parsed.ok) {
        customConnectionBusy_ = false;
        switch (parsed.error) {
        case net::CustomAddressError::Empty:
            customConnectionError_.clear();
            emit customConnectionStateChanged();
            return false;
        case net::CustomAddressError::InvalidScheme:
            customConnectionError_ =
                tr("Enter an address or hostname without http:// or https://.");
            emit customConnectionStateChanged();
            return false;
        case net::CustomAddressError::InvalidAddress:
        case net::CustomAddressError::MalformedBrackets:
            customConnectionError_ =
                tr("Enter an IPv4 address or hostname, optionally with :port.");
            emit customConnectionStateChanged();
            return false;
        case net::CustomAddressError::InvalidPort:
            customConnectionError_ = tr("Port must be between 1 and 65535.");
            emit customConnectionStateChanged();
            return false;
        case net::CustomAddressError::BareIpv6:
            customConnectionError_ = tr("Satellite only accepts IPv4 addresses. Wrap IPv6 hosts in "
                                        "brackets for Moonlight.");
            emit customConnectionStateChanged();
            return false;
        case net::CustomAddressError::SatelliteIpv6:
            customConnectionError_ = tr("Satellite only accepts IPv4 addresses or hostnames.");
            emit customConnectionStateChanged();
            return false;
        case net::CustomAddressError::None:
            customConnectionError_.clear();
            emit customConnectionStateChanged();
            return false;
        }
        return false;
    }

    if (parsed.transport != net::CustomTransport::Moonlight && (udpPort < 0 || udpPort > 65535)) {
        customConnectionBusy_ = false;
        customConnectionError_ = tr("UDP port must be between 1 and 65535.");
        emit customConnectionStateChanged();
        return false;
    }

    const std::uint64_t gen = ++customConnectionGen_;
    customConnectionBusy_ = true;
    customConnectionError_.clear();
    emit customConnectionStateChanged();

    const QString host = QString::fromStdString(parsed.host);
    if (parsed.transport == net::CustomTransport::Moonlight) {
        const int httpPort = (parsed.port > 0 && parsed.port != 47984) ? parsed.port : 47989;
        model_->moonlight()->probeAndAddManualHost(
            host, name.trimmed(), httpPort, 47984,
            [this, gen, host, httpPort](bool ok, reducer::TransportFailure failure,
                                        int httpStatus) {
                if (gen != customConnectionGen_) { return; }
                customConnectionBusy_ = false;
                if (ok) {
                    customConnectionError_.clear();
                    emit customConnectionStateChanged();
                    emit customConnectionSucceeded(QStringLiteral("moonlight"), false);
                } else {
                    customConnectionError_ =
                        moonlightCustomError(host, httpPort, failure, httpStatus);
                    emit customConnectionStateChanged();
                }
            });
        return true;
    }

    const int httpPort = parsed.port > 0 ? parsed.port : models::kDefaultHttpPort;
    const int effectiveUdpPort = udpPort > 0 ? udpPort : models::kDefaultUdpPort;
    model_->wifi()->connectCustomAddress(
        host, httpPort, effectiveUdpPort,
        [this, gen](const net::WifiConnectionManager::CustomConnectResult& res) {
            if (gen != customConnectionGen_) { return; }
            customConnectionBusy_ = false;
            if (res.ok) {
                customConnectionError_.clear();
                emit customConnectionStateChanged();
                emit customConnectionSucceeded(QStringLiteral("satellite"), res.pairingStarted);
            } else {
                customConnectionError_ = res.errorMessage;
                emit customConnectionStateChanged();
            }
        },
        name.trimmed());
    return true;
}

void AppViewModel::cancelEditConnectionAddress() {
    ++editAddressGen_;
    model_->wifi()->cancelUpdateConnectionAddress();
    if (editAddressBusy_ || !editAddressError_.isEmpty()) {
        editAddressBusy_ = false;
        editAddressError_.clear();
        emit editAddressStateChanged();
    }
}

void AppViewModel::clearEditConnectionAddressState() {
    if (!editAddressBusy_ && !editAddressError_.isEmpty()) {
        editAddressError_.clear();
        emit editAddressStateChanged();
    }
}

bool AppViewModel::editConnectionAddress(const QString& connectionId, const QString& rawAddress,
                                         int udpPort, const QString& name) {
    if (connectionId.isEmpty()) { return false; }
    const bool isMoonlight = model_->moonlight()->knows(connectionId);
    const auto parsed = net::parseCustomConnection(rawAddress.toStdString(),
                                                   isMoonlight ? net::CustomTransport::Moonlight
                                                               : net::CustomTransport::Satellite);
    if (!parsed.ok) {
        editAddressBusy_ = false;
        switch (parsed.error) {
        case net::CustomAddressError::Empty:
            editAddressError_ = tr("Enter an address or hostname.");
            break;
        case net::CustomAddressError::InvalidScheme:
            editAddressError_ = tr("Enter an address or hostname without http:// or https://.");
            break;
        case net::CustomAddressError::InvalidAddress:
        case net::CustomAddressError::MalformedBrackets:
            editAddressError_ = tr("Enter an IPv4 address or hostname, optionally with :port.");
            break;
        case net::CustomAddressError::InvalidPort:
            editAddressError_ = tr("Port must be between 1 and 65535.");
            break;
        case net::CustomAddressError::BareIpv6:
            editAddressError_ = tr("Satellite only accepts IPv4 addresses. Wrap IPv6 hosts in "
                                   "brackets for Moonlight.");
            break;
        case net::CustomAddressError::SatelliteIpv6:
            editAddressError_ = tr("Satellite only accepts IPv4 addresses or hostnames.");
            break;
        case net::CustomAddressError::None:
            editAddressError_.clear();
            break;
        }
        emit editAddressStateChanged();
        return false;
    }

    if (!isMoonlight && (udpPort < 0 || udpPort > 65535)) {
        editAddressBusy_ = false;
        editAddressError_ = tr("UDP port must be between 1 and 65535.");
        emit editAddressStateChanged();
        return false;
    }

    const QString host = QString::fromStdString(parsed.host);
    if (isMoonlight) {
        const int httpPort = (parsed.port > 0 && parsed.port != 47984) ? parsed.port : 47989;
        const QString err =
            model_->updateMoonlightHostAddress(connectionId, host, httpPort, name.trimmed());
        editAddressBusy_ = false;
        editAddressError_ = err;
        emit editAddressStateChanged();
        if (err.isEmpty()) {
            emit editAddressSucceeded(connectionId, connectionId);
            return true;
        }
        return false;
    }

    const std::uint64_t gen = ++editAddressGen_;
    editAddressBusy_ = true;
    editAddressError_.clear();
    emit editAddressStateChanged();

    const int httpPort = parsed.port > 0 ? parsed.port : models::kDefaultHttpPort;
    const int effectiveUdpPort = udpPort > 0 ? udpPort : models::kDefaultUdpPort;
    model_->wifi()->updateConnectionAddress(
        connectionId, host, httpPort, effectiveUdpPort, name.trimmed(),
        [this, gen, connectionId](const net::WifiConnectionManager::EditAddressResult& res) {
            if (gen != editAddressGen_) { return; }
            editAddressBusy_ = false;
            if (res.ok) {
                editAddressError_.clear();
                emit editAddressStateChanged();
                emit editAddressSucceeded(connectionId, res.newId);
            } else {
                editAddressError_ = res.errorMessage;
                emit editAddressStateChanged();
            }
        });
    return true;
}

QVariantMap AppViewModel::connectionDetail(const QString& connectionId) const {
    QVariantMap out;
    if (connectionId.isEmpty()) { return out; }

    if (const auto moon = moonlightRowFor(model_, connectionId)) {
        out[QStringLiteral("exists")] = true;
        out[QStringLiteral("connectionId")] = moon->uuid;
        out[QStringLiteral("kind")] = QStringLiteral("moonlight");
        out[QStringLiteral("label")] = moon->name.isEmpty() ? moon->address : moon->name;
        out[QStringLiteral("address")] = moon->address;
        out[QStringLiteral("hostname")] = QString();
        out[QStringLiteral("httpPort")] = moon->httpPort;
        out[QStringLiteral("udpPort")] = 0;
        out[QStringLiteral("canEditAddress")] = model_->moonlight()->isRemembered(connectionId);
        out[QStringLiteral("paired")] = moon->paired;
        out[QStringLiteral("discovered")] = moon->discovered;
        out[QStringLiteral("live")] = moon->link == source::moon::MoonlightLinkState::Live;
        const auto link = moon->link;
        out[QStringLiteral("linkState")] =
            link == source::moon::MoonlightLinkState::Live      ? QStringLiteral("connected")
            : link == source::moon::MoonlightLinkState::Linking ? QStringLiteral("connecting")
            : link == source::moon::MoonlightLinkState::Failed  ? QStringLiteral("stale")
            : moon->paired                                      ? QStringLiteral("ready")
                                                                : QStringLiteral("found");
        out[QStringLiteral("maxControllers")] = kMoonlightSlotCapacity;
        out[QStringLiteral("yourSlots")] = hostBoundSlotCount(connectionId);
        out[QStringLiteral("otherSlots")] = 0;
        out[QStringLiteral("appName")] = moon->lastAppName;
        out[QStringLiteral("appId")] = moon->lastAppId;
        out[QStringLiteral("mouseControlState")] = QStringLiteral("notSupported");
        out[QStringLiteral("pointerRefused")] = false;
        out[QStringLiteral("hapticAudioAvailable")] = false;
        out[QStringLiteral("latencyText")] = QString();
        out[QStringLiteral("settledProtocolVersion")] = 0;
        out[QStringLiteral("serverVersion")] = QString();
        out[QStringLiteral("backendId")] = QStringLiteral("Moonlight");
        out[QStringLiteral("sessionFailure")] = QString();
        out[QStringLiteral("closeReason")] = QString();
        out[QStringLiteral("compat")] = QStringLiteral("unknown");
        out[QStringLiteral("hostSleepAllowed")] = false;
        return out;
    }

    const auto summary = model_->connections()->summary(connectionId.toStdString());
    if (!summary.has_value()) {
        std::optional<models::DiscoveredServer> found =
            model_->wifi()->resolveKnownServer(connectionId);
        if (!found.has_value()) {
            for (const auto& s : model_->wifi()->discoveredServers()) {
                if (s.id() == connectionId) {
                    found = s;
                    break;
                }
            }
        }
        if (!found.has_value()) {
            out[QStringLiteral("exists")] = false;
            return out;
        }
        out[QStringLiteral("exists")] = true;
        out[QStringLiteral("connectionId")] = connectionId;
        out[QStringLiteral("kind")] = QStringLiteral("satellite");
        out[QStringLiteral("label")] = found->name.isEmpty()
                                           ? (found->ip.isEmpty() ? found->hostname : found->ip)
                                           : found->name;
        out[QStringLiteral("address")] = found->ip;
        out[QStringLiteral("hostname")] = found->hostname;
        out[QStringLiteral("httpPort")] = found->httpPort;
        out[QStringLiteral("udpPort")] = found->udpPort;
        out[QStringLiteral("canEditAddress")] = false;
        out[QStringLiteral("paired")] = model_->wifi()->hasPersistedPairing(connectionId);
        out[QStringLiteral("live")] = false;
        out[QStringLiteral("linkState")] = QStringLiteral("found");
        out[QStringLiteral("chip")] = QStringLiteral("found");
        out[QStringLiteral("dotColor")] = QStringLiteral("muted");
        out[QStringLiteral("compat")] = QStringLiteral("unknown");
        out[QStringLiteral("maxControllers")] = 4;
        out[QStringLiteral("yourSlots")] = 0;
        out[QStringLiteral("otherSlots")] = 0;
        out[QStringLiteral("mouseControlState")] = QStringLiteral("notSupported");
        out[QStringLiteral("pointerRefused")] = false;
        out[QStringLiteral("sessionFailure")] = QString();
        out[QStringLiteral("closeReason")] = QString();
        out[QStringLiteral("retryCountdownSec")] = 0;
        out[QStringLiteral("settledProtocolVersion")] = 0;
        out[QStringLiteral("serverVersion")] = QString();
        out[QStringLiteral("backendId")] = QString();
        out[QStringLiteral("hapticAudioAvailable")] = false;
        out[QStringLiteral("hostMicAvailable")] = false;
        out[QStringLiteral("hostSpeakerAvailable")] = false;
        out[QStringLiteral("hostSleepAllowed")] = false;
        out[QStringLiteral("latencyText")] = QString();
        out[QStringLiteral("latencySamples")] = 0;
        return out;
    }
    const auto* conn = model_->wifi()->get(connectionId);
    QString hostname;
    int httpPort = models::kDefaultHttpPort;
    bool rememberedSat = false;
    for (const auto& r : model_->wifi()->remembered()) {
        if (r.id == connectionId) {
            hostname = r.hostname;
            httpPort = r.httpPort;
            rememberedSat = true;
            break;
        }
    }
    if (conn != nullptr) {
        if (hostname.isEmpty()) { hostname = conn->server().hostname; }
        httpPort = conn->server().httpPort;
    }
    const HostSessionFacts facts = conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
    out[QStringLiteral("exists")] = true;
    out[QStringLiteral("connectionId")] = connectionId;
    out[QStringLiteral("kind")] = QStringLiteral("satellite");
    out[QStringLiteral("paired")] = model_->wifi()->hasPersistedPairing(connectionId);
    out[QStringLiteral("label")] = QString::fromStdString(summary->label);
    out[QStringLiteral("address")] = QString::fromStdString(summary->ip);
    out[QStringLiteral("hostname")] = hostname;
    out[QStringLiteral("httpPort")] = httpPort;
    out[QStringLiteral("udpPort")] = summary->udpPort;
    out[QStringLiteral("canEditAddress")] = rememberedSat;
    out[QStringLiteral("live")] = reducer::isLiveLink(summary->live);
    out[QStringLiteral("appliedEpoch")] = facts.appliedEpoch;
    out[QStringLiteral("hostEpoch")] = facts.hostEpoch;
    out[QStringLiteral("missedAcks")] = facts.missedAcks;
    out[QStringLiteral("activeControllers")] = static_cast<int>(facts.activeControllers);
    out[QStringLiteral("backendAvailable")] = reducer::satelliteBackendAvailabilityCode(
        facts.capsBackendAvailable, facts.backendAvailable, facts.activeControllers);
    out[QStringLiteral("hostBackend")] = tokens::hostBackendToken(reducer::hostBackendOf(
        facts.backendAvailable, facts.activeControllers, facts.capsBackendAvailable));
    out[QStringLiteral("latencyOneWayMs")] = summary->latencyOneWayMs;
    out[QStringLiteral("linkState")] = tokens::linkStateToken(summary->live);
    out[QStringLiteral("chip")] = tokens::chipToken(summary->chip);
    out[QStringLiteral("dotColor")] = tokens::dotToken(summary->dotColor);
    out[QStringLiteral("compat")] = tokens::compatToken(summary->compat);
    out[QStringLiteral("maxControllers")] = summary->maxControllers;
    out[QStringLiteral("yourSlots")] = summary->yourSlots;
    out[QStringLiteral("otherSlots")] = summary->otherSlots;
    out[QStringLiteral("mouseControlState")] = QString::fromStdString(summary->mouseControlState);
    out[QStringLiteral("pointerRefused")] = summary->pointerRefused;
    out[QStringLiteral("sessionFailure")] = QString::fromStdString(summary->sessionFailure);
    out[QStringLiteral("closeReason")] = QString::fromStdString(summary->closeReason);
    out[QStringLiteral("retryCountdownSec")] = summary->retryCountdownSec;
    out[QStringLiteral("settledProtocolVersion")] = summary->settledProtocolVersion;
    out[QStringLiteral("serverVersion")] = QString::fromStdString(summary->serverVersion);
    out[QStringLiteral("backendId")] = QString::fromStdString(summary->backendId);
    out[QStringLiteral("hapticAudioAvailable")] = summary->hapticAudioAvailable;
    out[QStringLiteral("hostMicAvailable")] = conn != nullptr && conn->hostMicAvailable();
    out[QStringLiteral("hostSpeakerAvailable")] = conn != nullptr && conn->hostSpeakerAvailable();
    out[QStringLiteral("hostSleepAllowed")] = conn != nullptr &&
                                              conn->lastCapabilities().has_value() &&
                                              conn->lastCapabilities()->hostPowerSleepSupported &&
                                              conn->lastCapabilities()->hostPowerSleepAllowed;
    out[QStringLiteral("latencyText")] =
        summary->latencySamples > 0
            ? QString::fromStdString(reducer::formatLatencyMs(summary->latencyOneWayMs))
            : QString();
    out[QStringLiteral("latencySamples")] = summary->latencySamples;
    return out;
}

QVariantMap AppViewModel::slotDetail(const QString& slotId) const {
    QVariantMap out;
    const QString resolvedId = resolveCurrentSlotId(slotId);
    const auto* slot = resolvedId.isEmpty() ? nullptr : slotById(resolvedId);
    if (slot == nullptr) {
        out[QStringLiteral("exists")] = false;
        return out;
    }
    const auto hw = model_->slotHardware(resolvedId);
    out[QStringLiteral("exists")] = true;
    out[QStringLiteral("slotId")] = slot->id;
    out[QStringLiteral("name")] = slot->name;
    out[QStringLiteral("bound")] = slot->boundConnectionId.has_value();
    out[QStringLiteral("streaming")] = slot->streaming();
    out[QStringLiteral("bindingFailure")] = tokens::bindingFailureToken(slot->bindingResult);
    out[QStringLiteral("boundConnectionId")] = slot->boundConnectionId.value_or(QString());
    out[QStringLiteral("boundLabel")] =
        slot->boundStatus.has_value() ? slot->boundStatus->label : QString();
    out[QStringLiteral("emulateName")] = slot->emulateName;
    out[QStringLiteral("usbDirect")] = slot->usbDirect;
    out[QStringLiteral("bluetooth")] = slot->bluetooth;
    out[QStringLiteral("remappable")] = slot->remappable;
    out[QStringLiteral("bindable")] = slot->bindable;
    out[QStringLiteral("pathSupported")] = slot->pathSupported;
    out[QStringLiteral("desiredPath")] = slot->desiredPath == reducer::PathChoice::Direct
                                             ? QStringLiteral("direct")
                                             : QStringLiteral("standard");
    out[QStringLiteral("directFailure")] = slot->directFailure.has_value()
                                               ? tokens::directFailureToken(*slot->directFailure)
                                               : QString();
    out[QStringLiteral("verifiedModel")] = slot->verifiedModel;
    out[QStringLiteral("hasMotion")] = slot->capabilities.hasMotion;
    out[QStringLiteral("hasRumble")] = slot->capabilities.hasRumble;
    out[QStringLiteral("hasTouchpad")] = slot->capabilities.hasTouchpad;
    out[QStringLiteral("hasLightbar")] = slot->capabilities.hasLightbar;
    out[QStringLiteral("hasTriggerEffects")] = hw.hasTriggerEffects;
    out[QStringLiteral("hasTriggerRumble")] = hw.hasTriggerRumble;
    out[QStringLiteral("hasExtendedButtons")] = hw.hasExtendedButtons;
    out[QStringLiteral("hasMicRoute")] = model_->slotCarriesMicSource(resolvedId);
    out[QStringLiteral("hasSpeakerRoute")] = model_->slotCarriesSpeakerSink(resolvedId);
    out[QStringLiteral("hasHapticRoute")] = model_->slotCarriesHapticSink(resolvedId);
    out[QStringLiteral("micArmed")] = slot->micArmed;
    out[QStringLiteral("micMuted")] = slot->micMuted;
    out[QStringLiteral("batteryLevel")] = static_cast<int>(slot->capabilities.batteryLevel);
    out[QStringLiteral("batteryStatus")] = static_cast<int>(slot->capabilities.batteryStatus);
    out[QStringLiteral("gamepadHz")] = slot->liveRates.gamepadHz;
    out[QStringLiteral("motionHz")] = slot->liveRates.motionHz;
    out[QStringLiteral("pollHz")] = slot->liveRates.directPollHz;
    return out;
}

QVariantMap AppViewModel::directOffer() const {
    QVariantMap out;
    const auto& slotsRef = model_->state().slotList;
    for (const auto& s : slotsRef) {
        if (!s.pathSupported) { continue; }
        if (s.directFailure.has_value()) {
            out[QStringLiteral("slotId")] = s.id;
            out[QStringLiteral("name")] = s.name;
            out[QStringLiteral("failure")] = tokens::directFailureToken(*s.directFailure);
            return out;
        }
    }
    for (const auto& s : slotsRef) {
        if (!s.pathSupported) { continue; }
        if (s.desiredPath != reducer::PathChoice::Direct) {
            out[QStringLiteral("slotId")] = s.id;
            out[QStringLiteral("name")] = s.name;
            out[QStringLiteral("failure")] = QString();
            return out;
        }
    }
    return out;
}

QVariantList AppViewModel::liveSessionEntries() const {
    struct Entry {
        int severity = 0; // higher = worse, sorted worst-first
        QVariantMap map;
    };
    std::vector<Entry> items;
    for (const auto& r : model_->connections()->connections().value()) {
        const bool interrupted = r.live == reducer::UiLinkState::Stale || !r.sessionFailure.empty();
        const bool recovering = r.retryCountdownSec > 0 || (interrupted && !r.boundSlotId.empty());
        const bool show =
            reducer::isLiveLink(r.live) || r.live == reducer::UiLinkState::Connecting || recovering;
        if (!show) { continue; }
        int sev = 0;
        if (r.live == reducer::UiLinkState::Stale || !r.sessionFailure.empty()) {
            sev = 3;
        } else if (r.live == reducer::UiLinkState::Unstable ||
                   r.live == reducer::UiLinkState::Connecting) {
            sev = 2;
        } else if (reducer::isLiveLink(r.live)) {
            sev = 1;
        }
        QVariantMap m;
        m[QStringLiteral("connectionId")] = QString::fromStdString(r.id);
        m[QStringLiteral("kind")] = QStringLiteral("satellite");
        m[QStringLiteral("label")] = QString::fromStdString(r.label);
        m[QStringLiteral("linkState")] = tokens::linkStateToken(r.live);
        m[QStringLiteral("live")] = reducer::isLiveLink(r.live);
        m[QStringLiteral("latencyText")] =
            r.latencySamples > 0
                ? QString::fromStdString(reducer::formatLatencyMs(r.latencyOneWayMs))
                : QString();
        m[QStringLiteral("sessionFailure")] = QString::fromStdString(r.sessionFailure);
        m[QStringLiteral("yourSlots")] = r.yourSlots;
        m[QStringLiteral("maxControllers")] = r.maxControllers;
        items.push_back(Entry{sev, std::move(m)});
    }
    for (const auto& moon : model_->moonlight()->rows()) {
        const bool live = moon.link == source::moon::MoonlightLinkState::Live;
        const bool linking = moon.link == source::moon::MoonlightLinkState::Linking;
        const bool failed = moon.link == source::moon::MoonlightLinkState::Failed;
        if (!live && !linking && !(failed && hostBoundSlotCount(moon.uuid) > 0)) { continue; }
        QVariantMap m;
        m[QStringLiteral("connectionId")] = moon.uuid;
        m[QStringLiteral("kind")] = QStringLiteral("moonlight");
        m[QStringLiteral("label")] = moon.name.isEmpty() ? moon.address : moon.name;
        m[QStringLiteral("linkState")] =
            live ? QStringLiteral("connected")
                 : (linking ? QStringLiteral("connecting") : QStringLiteral("stale"));
        m[QStringLiteral("live")] = live;
        m[QStringLiteral("latencyText")] = QString();
        m[QStringLiteral("sessionFailure")] = failed ? QStringLiteral("unreachable") : QString();
        m[QStringLiteral("yourSlots")] = hostBoundSlotCount(moon.uuid);
        m[QStringLiteral("maxControllers")] = kMoonlightSlotCapacity;
        items.push_back(Entry{failed ? 3 : (linking ? 2 : 1), std::move(m)});
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const Entry& a, const Entry& b) { return a.severity > b.severity; });
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (auto& item : items) { out.append(std::move(item.map)); }
    return out;
}

void AppViewModel::reconnectAllDisconnected() {
    for (const auto& r : model_->connections()->connections().value()) {
        if (!reducer::isLiveLink(r.live) && r.live != reducer::UiLinkState::Connecting &&
            r.live != reducer::UiLinkState::Found) {
            reconnectConnection(QString::fromStdString(r.id));
        }
    }
}

namespace {

std::optional<models::DiscoveredServer> resolveSatelliteServer(dish::AppModel* model,
                                                               const QString& serverId) {
    return model->wifi()->resolveKnownServer(serverId);
}

} // namespace

void AppViewModel::pairByServerId(const QString& serverId, const QString& pin) {
    if (const auto s = resolveSatelliteServer(model_, serverId)) {
        model_->wifi()->pairWithPin(*s, pin);
    }
}

bool AppViewModel::isPairingInFlight(const QString& serverId) const {
    return model_->wifi()->isPairingInFlight(serverId);
}

void AppViewModel::clearPairingTarget() { model_->clearPairingTarget(); }

// ── Reverse (host-initiated) pairing ─────────────────────────────────────────

QString AppViewModel::reversePairingPhase() const {
    return reversePairingPhaseToken(model_->wifi()->reversePairingPhase());
}

QString AppViewModel::reversePairingPin() const { return model_->wifi()->reversePairingPin(); }

QString AppViewModel::reversePairingServerName() const {
    return model_->wifi()->reversePairingServerName();
}

QString AppViewModel::reversePairingServerId() const {
    return model_->wifi()->reversePairingServerId();
}

int AppViewModel::reversePairingRemainingSec() const {
    return model_->wifi()->reversePairingRemainingSec();
}

int AppViewModel::reversePairingRetryAfterSec() const {
    return model_->wifi()->reversePairingRetryAfterSec();
}

void AppViewModel::requestReversePairing(const QString& serverId) {
    if (const auto s = resolveSatelliteServer(model_, serverId)) {
        model_->wifi()->requestReversePairing(*s);
    }
}

void AppViewModel::cancelReversePairing() { model_->wifi()->cancelReversePairing(); }

void AppViewModel::abandonPairing(const QString& serverId) {
    model_->wifi()->abandonPairing(serverId);
}

// ── Settings: appearance + diagnostics ──────────────────────────────────────

int AppViewModel::themeMode() const { return themeModeToInt(model_->themeStore()->mode()); }

void AppViewModel::setThemeMode(int mode) {
    const source::ThemeMode next = themeModeFromInt(mode);
    // The ThemeController subscribes to this store and swaps the active palette,
    // so the palette is already current by the time the sink below runs. setMode
    // is distinct-until-changed and themeSub_ re-emits, so no emit here.
    model_->themeStore()->setMode(next);
    if (themeAppliedSink_) { themeAppliedSink_(ui::activeAppearance() == ui::Appearance::Dark); }
}

bool AppViewModel::crashReportingEnabled() const { return model_->crashStore()->enabled(); }

bool AppViewModel::hasCrashReport() const { return crash::hasCrashLog(); }

bool AppViewModel::runningInFlatpak() const { return util::runningInFlatpak(); }

QString AppViewModel::crashReportText() const {
    return crash::buildReport(crash::readCrashLog(), QString::fromLocal8Bit(qgetenv("HOME")));
}

void AppViewModel::copyCrashReport() const {
    if (auto* clipboard = QGuiApplication::clipboard()) { clipboard->setText(crashReportText()); }
}

void AppViewModel::openCrashIssue() const {
    // openUrl, not a network call: Dish never speaks to GitHub on this path, and
    // the user submits the issue themselves from a page they can still edit.
    QDesktopServices::openUrl(crash::issueUrl(crashReportText()));
}

void AppViewModel::discardCrashReport() {
    if (crash::discardCrashLog()) { emit crashReportChanged(); }
}

void AppViewModel::setCrashReportingEnabled(bool enabled) {
    model_->crashStore()->setEnabled(enabled);
}

bool AppViewModel::runInBackground() const { return model_->backgroundStore()->runInBackground(); }

void AppViewModel::setRunInBackground(bool enabled) {
    model_->backgroundStore()->setRunInBackground(enabled);
}

int AppViewModel::keepAwakeMode() const {
    return keepAwakeModeToInt(model_->keepAwakeStore()->mode());
}

void AppViewModel::setKeepAwakeMode(int mode) {
    model_->keepAwakeStore()->setMode(keepAwakeModeFromInt(mode));
}

int AppViewModel::keepAwakeTimeoutMinutes() const {
    return model_->keepAwakeStore()->idleTimeoutMinutes();
}

void AppViewModel::setKeepAwakeTimeoutMinutes(int minutes) {
    model_->keepAwakeStore()->setIdleTimeoutMinutes(minutes);
}

bool AppViewModel::keepDisplayAwake() const { return model_->keepAwakeStore()->keepDisplayAwake(); }

void AppViewModel::setKeepDisplayAwake(bool enabled) {
    model_->keepAwakeStore()->setKeepDisplayAwake(enabled);
}

void AppViewModel::onWakeState(const composer::WakeState& wake) {
    const QString token = keepAwakeReachToken(wake.reach);
    const bool reachMoved = token != keepAwakeReach_;
    const bool lidMoved = wake.lid != keepAwakeLid_;
    if (!reachMoved && !lidMoved) { return; }
    keepAwakeReach_ = token;
    keepAwakeLid_ = wake.lid;
    refreshReadyPcCounts();
    emit stateChanged();
}

bool AppViewModel::keepAwakeWithLidClosed() const {
    return model_->keepAwakeStore()->keepAwakeWithLidClosed();
}

void AppViewModel::setKeepAwakeWithLidClosed(bool enabled) {
    model_->keepAwakeStore()->setKeepAwakeWithLidClosed(enabled);
}

bool AppViewModel::trayAvailable() const { return model_->background()->trayAvailable(); }

bool AppViewModel::trayWatcherPresent() const { return model_->background()->trayWatcherPresent(); }

bool AppViewModel::startAtLogin() const { return model_->background()->startAtLogin(); }

void AppViewModel::setStartAtLogin(bool enabled) { model_->background()->setStartAtLogin(enabled); }

void AppViewModel::saveWindowGeometry(int width, int height, bool maximized) {
    uiPrefs_.setWindowGeometry(width, height, maximized);
}

void AppViewModel::activateWindow(QObject* windowObj, const QString& activationToken) {
    dish::source::activateWindow(qobject_cast<QWindow*>(windowObj), activationToken);
}

void AppViewModel::setActivePlayWindow(QObject* windowObj) {
    auto* window = qobject_cast<QWindow*>(windowObj);
    if (window == nullptr || model_->multiStream() == nullptr) { return; }
    model_->multiStream()->settings().setActivePlayScreen(window->screen());
    if (trackedPlayWindow_.data() == window && playWindowScreenConn_) { return; }
    if (playWindowScreenConn_) {
        QObject::disconnect(playWindowScreenConn_);
        playWindowScreenConn_ = {};
    }
    trackedPlayWindow_ = window;
    playWindowScreenConn_ =
        QObject::connect(window, &QWindow::screenChanged, this, [this](QScreen* newScreen) {
            if (model_->multiStream() != nullptr) {
                model_->multiStream()->settings().setActivePlayScreen(newScreen);
            }
        });
}

void AppViewModel::preparePlayWindowFormat(QObject* windowObj, bool hdrRequested) {
    auto* window = qobject_cast<QWindow*>(windowObj);
    if (window == nullptr) { return; }
    setActivePlayWindow(window);
    const QScreen* screen =
        window->screen() != nullptr ? window->screen() : QGuiApplication::primaryScreen();
    const auto displayColor = source::screen::probeDisplayColorForScreen(screen);

    dish::screen::StreamQuickSettings effective{};
    source::screen::Hdr10MasteringMeta meta{};
    bool playOpen = false;
    if (model_->multiStream() != nullptr) {
        playOpen = model_->multiStream()->playSurfaceOpen();
        const auto ws = playUiController_.playWindowState();
        const QString pcId = ws.value(QStringLiteral("pcId")).toString();
        const QString appId = ws.value(QStringLiteral("appId")).toString();
        effective = model_->multiStream()
                        ->settings()
                        .resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/true)
                        .effective;
        const int maxLum = ws.value(QStringLiteral("hdrMaxLuminanceNits")).toInt(0);
        if (maxLum > 0) {
            meta.maxLuminanceNits = static_cast<std::uint16_t>(std::clamp(maxLum, 100, 10000));
        } else if (displayColor.maxLuminanceNits > 0) {
            meta.maxLuminanceNits =
                static_cast<std::uint16_t>(std::clamp(displayColor.maxLuminanceNits, 100, 10000));
        }
        const int minLum = ws.value(QStringLiteral("hdrMinLuminanceTenThousandths")).toInt(0);
        if (minLum > 0) {
            meta.minLuminanceTenThousandths =
                static_cast<std::uint16_t>(std::clamp(minLum, 1, 65535));
        }
        const int maxCll = ws.value(QStringLiteral("hdrMaxCll")).toInt(0);
        if (maxCll > 0) { meta.maxCll = static_cast<std::uint16_t>(std::clamp(maxCll, 1, 10000)); }
        const int maxFall = ws.value(QStringLiteral("hdrMaxFall")).toInt(0);
        if (maxFall > 0) {
            meta.maxFall = static_cast<std::uint16_t>(std::clamp(maxFall, 1, 10000));
        }
    }
    const bool allowTearing =
        playOpen && effective.pacing == dish::screen::FramePacingMode::LowestLatency;
    const bool wantHdr = hdrRequested && effective.hdr != dish::screen::HdrPreference::Off &&
                         (displayColor.hdr10 || effective.hdr == dish::screen::HdrPreference::On);
    source::screen::applyPlayWindowHints(window, wantHdr, allowTearing, meta);
}

void AppViewModel::setInitialDeepLink(const reducer::DeepLink& link) { initialDeepLink_ = link; }

QVariantMap AppViewModel::takeInitialDeepLink() {
    if (!initialDeepLink_.has_value()) { return {}; }
    const QVariantMap route = deepLinkToVariantMap(*initialDeepLink_);
    initialDeepLink_.reset();
    return route;
}

void AppViewModel::dispatchActivate(const QString& activationToken) {
    emit showWindowRequested(activationToken);
}

void AppViewModel::dispatchDeepLinkUri(const QString& uri, const QString& activationToken) {
    const auto parsed = reducer::parseDeepLink(uri.toStdString());
    if (!parsed.has_value()) {
        emit showWindowRequested(activationToken);
        return;
    }
    emit deepLinkRequested(deepLinkToVariantMap(*parsed), activationToken);
}

void AppViewModel::dispatchDesktopAction(const QString& actionName,
                                         const QString& activationToken) {
    const auto parsed = reducer::parseDesktopAction(actionName.toStdString());
    if (!parsed.has_value()) {
        emit showWindowRequested(activationToken);
        return;
    }
    emit deepLinkRequested(deepLinkToVariantMap(*parsed), activationToken);
}

bool AppViewModel::requestWindowClose() {
    // Gamescope / SteamOS Gaming Mode has no system tray: closing quits cleanly.
    if (insideGamescope() || handheldMode()) { return false; }
    return model_->background()->closeRequested() == reducer::WindowCloseAction::HideToBackground;
}

void AppViewModel::setWindowVisible(bool visible) {
    model_->background()->setWindowVisible(visible);
    if (windowVisible_ == visible) { return; }
    windowVisible_ = visible;
    updateTelemetryTimer();
}

void AppViewModel::setTelemetryActive(bool active) {
    if (telemetryActive_ == active) { return; }
    telemetryActive_ = active;
    emit telemetryActiveChanged();
    updateTelemetryTimer();
}

void AppViewModel::updateTelemetryTimer() {
    if (telemetryTimer_ == nullptr) { return; }
    const bool shouldRun =
        (windowVisible_ || playSurfaceVisible_) && (telemetryActive_ || streamingSlotCount_ > 0);
    if (shouldRun) {
        if (!telemetryTimer_->isActive()) {
            onTelemetryTick();
            telemetryTimer_->start();
        }
    } else if (telemetryTimer_->isActive()) {
        telemetryTimer_->stop();
    }
}

QString AppViewModel::appVersion() const { return QStringLiteral(DISH_VERSION); }

bool AppViewModel::onboardingNeeded() const {
    return !model_->onboardingStore()->welcomeCompleted();
}

QString AppViewModel::donateSponsorsUrl() const {
    return tr("https://github.com/sponsors/TinkerNorth");
}
QString AppViewModel::donateKofiUrl() const { return tr("https://ko-fi.com/tinkernorth"); }
QString AppViewModel::donateBmacUrl() const { return tr("https://buymeacoffee.com/tinkernorth"); }

// ── Deadzone settings ───────────────────────────────────────────────────────

QVariantList AppViewModel::deadzoneDevices() const {
    return deadzoneDeviceRows(model_->bridge(), model_->deadzoneRepository(),
                              model_->motionEnabledStore());
}

void AppViewModel::setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat) {
    const input::deadzone::Deadzones dz{static_cast<std::int16_t>(stickFlat),
                                        static_cast<std::uint8_t>(triggerFlat)};
    // Persisting AND pushing into the live processor is what lets a slider move
    // re-tune the hot path without a re-attach.
    model_->deadzoneRepository()->setDeadzones(deviceId, dz);
    model_->applyDeadzones(deviceId, dz);
    emitDeadzonesIfChanged();
}

void AppViewModel::setMotionEnabled(const QString& deviceId, bool enabled) {
    model_->motionEnabledStore()->setEnabled(effectiveSlotId(deviceId).toStdString(), enabled);
    emitDeadzonesIfChanged();
}

// ── Configure-controls (raw-joystick remap) ──────────────────────────────────

QVariantMap AppViewModel::slotRemap(const QString& slotId) const {
    QVariantMap out;
    const auto vidPid = resolveSlotVidPidFor(slotId);
    if (!vidPid.has_value()) { return out; }
    const auto [vendorId, productId] = *vidPid;
    const input::JoystickRemap r = model_->remapFor(vendorId, productId);

    // Button values are raw source-button indices, -1 meaning unassigned.
    using Btn = input::RemapButton;
    const auto btn = [&](Btn b) { return r.buttons[static_cast<std::size_t>(b)]; };
    out[QStringLiteral("a")] = btn(Btn::A);
    out[QStringLiteral("b")] = btn(Btn::B);
    out[QStringLiteral("x")] = btn(Btn::X);
    out[QStringLiteral("y")] = btn(Btn::Y);
    out[QStringLiteral("dpadUp")] = btn(Btn::DpadUp);
    out[QStringLiteral("dpadDown")] = btn(Btn::DpadDown);
    out[QStringLiteral("dpadLeft")] = btn(Btn::DpadLeft);
    out[QStringLiteral("dpadRight")] = btn(Btn::DpadRight);
    out[QStringLiteral("leftShoulder")] = btn(Btn::LeftShoulder);
    out[QStringLiteral("rightShoulder")] = btn(Btn::RightShoulder);
    out[QStringLiteral("back")] = btn(Btn::Back);
    out[QStringLiteral("start")] = btn(Btn::Start);
    out[QStringLiteral("leftThumb")] = btn(Btn::LeftThumb);
    out[QStringLiteral("rightThumb")] = btn(Btn::RightThumb);
    out[QStringLiteral("leftStickX")] = r.leftStickX;
    out[QStringLiteral("leftStickY")] = r.leftStickY;
    out[QStringLiteral("rightStickX")] = r.rightStickX;
    out[QStringLiteral("rightStickY")] = r.rightStickY;
    out[QStringLiteral("leftTrigger")] = triggerSourceToMap(r.leftTrigger);
    out[QStringLiteral("rightTrigger")] = triggerSourceToMap(r.rightTrigger);
    out[QStringLiteral("hatIndex")] = r.hatIndex;
    out[QStringLiteral("invertLeftY")] = r.invertLeftY;
    out[QStringLiteral("invertRightY")] = r.invertRightY;
    return out;
}

void AppViewModel::assignSlotInput(const QString& slotId, const QString& target, int kind,
                                   int index) {
    const auto vidPid = resolveSlotVidPidFor(slotId);
    if (!vidPid.has_value()) { return; }
    const auto tgt = remapTargetFromString(target);
    if (!tgt.has_value()) { return; } // unknown target, forward-compat no-op
    const auto [vendorId, productId] = *vidPid;
    // Persisting pushes into the bridge, so it takes effect on the next report.
    const input::JoystickRemap next =
        input::withAssignment(model_->remapFor(vendorId, productId), *tgt, kind, index);
    model_->setJoystickRemap(vendorId, productId, next);
}

void AppViewModel::setSlotInvert(const QString& slotId, const QString& which, bool on) {
    const auto vidPid = resolveSlotVidPidFor(slotId);
    if (!vidPid.has_value()) { return; }
    std::optional<input::InvertTarget> inv;
    if (which == QLatin1String("leftY")) {
        inv = input::InvertTarget::LeftY;
    } else if (which == QLatin1String("rightY")) {
        inv = input::InvertTarget::RightY;
    }
    if (!inv.has_value()) { return; } // unknown flag, no-op
    const auto [vendorId, productId] = *vidPid;
    const input::JoystickRemap next =
        input::withInvert(model_->remapFor(vendorId, productId), *inv, on);
    model_->setJoystickRemap(vendorId, productId, next);
}

void AppViewModel::resetSlotRemap(const QString& slotId) {
    const auto vidPid = resolveSlotVidPidFor(slotId);
    if (!vidPid.has_value()) { return; }
    const auto [vendorId, productId] = *vidPid;
    model_->clearJoystickRemap(vendorId, productId);
}

void AppViewModel::startInputCapture(const QString& slotId) {
    // Capture is global in the bridge; the per-slot filter lives here, so a
    // second start for another slot just re-points it.
    capturingSlotId_ = slotId;
    model_->setInputCaptureEnabled(true);
    syncGamepadOwnership();
}

void AppViewModel::stopInputCapture() {
    capturingSlotId_.clear();
    model_->setInputCaptureEnabled(false);
    syncGamepadOwnership();
}

void AppViewModel::onRawJoystickInput(const QString& deviceId, int kind, int index, int value) {
    // An SDL slot's id IS the device id, and a synthetic USB-direct slot is never
    // a raw joystick, so matching the deviceId is the whole mapping.
    if (capturingSlotId_.isEmpty() || deviceId != capturingSlotId_) { return; }
    emit rawInputCaptured(capturingSlotId_, kind, index, value);
}

// ── Bluetooth radio ─────────────────────────────────────────────────────────

void AppViewModel::onBluezRadioEvent() { refreshBluetoothState(); }

void AppViewModel::refreshBluetoothState() {
    if (bluetoothProbeInFlight_) {
        bluetoothProbePending_ = true;
        return;
    }
    bluetoothProbeInFlight_ = true;
    const QPointer<AppViewModel> self(this);
    source::probeBluetoothRadioAsync(this, [self](const source::BluetoothRadioState radio) {
        AppViewModel* const vm = self.data();
        if (vm == nullptr) { return; }
        vm->bluetoothProbeInFlight_ = false;
        if (radio.present != vm->bluetoothPresent_ || radio.enabled != vm->bluetoothEnabled_) {
            vm->bluetoothPresent_ = radio.present;
            vm->bluetoothEnabled_ = radio.enabled;
            emit vm->bluetoothChanged();
        }
        AppViewModel* const current = self.data();
        if (current != nullptr && current->bluetoothProbePending_) {
            current->bluetoothProbePending_ = false;
            current->refreshBluetoothState();
        }
    });
}

void AppViewModel::openBluetoothSettings() {
    if (reducer::resolveBluetoothSettingsRoute(runningInFlatpak()) ==
        reducer::BluetoothSettingsRoute::FlatpakManualGuidance) {
        emit errorMessage(tr("Flatpak apps cannot open system Bluetooth settings directly. "
                             "Open your desktop Bluetooth settings to turn Bluetooth on."));
        return;
    }
    // Try desktop-appropriate Bluetooth control panels first rather than a
    // Windows settings URI; fall back to an inline instruction toast when none is
    // installed (or blocked inside a strict sandbox).
    struct Candidate {
        const char* program;
        const char* arg;
    };
    const bool isKde =
        qEnvironmentVariable("XDG_CURRENT_DESKTOP").toLower().contains(QLatin1String("kde"));
    const std::array<Candidate, 6> kdeOrder{{
        {"kcmshell6", "kcm_bluetooth"},
        {"kcmshell5", "kcm_bluetooth"},
        {"systemsettings", "kcm_bluetooth"},
        {"gnome-control-center", "bluetooth"},
        {"blueman-manager", nullptr},
        {"blueberry", nullptr},
    }};
    const std::array<Candidate, 6> defaultOrder{{
        {"gnome-control-center", "bluetooth"},
        {"kcmshell6", "kcm_bluetooth"},
        {"kcmshell5", "kcm_bluetooth"},
        {"systemsettings", "kcm_bluetooth"},
        {"blueman-manager", nullptr},
        {"blueberry", nullptr},
    }};
    const auto& candidates = isKde ? kdeOrder : defaultOrder;
    for (const Candidate& c : candidates) {
        const QString exe = QStandardPaths::findExecutable(QLatin1String(c.program));
        if (exe.isEmpty()) { continue; }
        const QStringList args =
            c.arg != nullptr ? QStringList{QLatin1String(c.arg)} : QStringList{};
        if (QProcess::startDetached(exe, args)) { return; }
    }
    emit errorMessage(tr("Open your desktop Bluetooth settings to turn Bluetooth on."));
}

// ── Capabilities ────────────────────────────────────────────────────────────

const models::ControllerSlot* AppViewModel::slotById(const QString& slotId) const {
    for (const auto& s : model_->state().slotList) {
        if (s.id == slotId) { return &s; }
    }
    return nullptr;
}

bool AppViewModel::catalogResolvedFor(const QString& hostId) const {
    return model_->hasCatalogFor(hostId);
}

QVariantList AppViewModel::capabilityForCandidate(const QString& slotId, int type,
                                                  const QString& hostKind, const QString& hostId,
                                                  const QString& desiredPath, bool motionOn,
                                                  bool rumbleOn, int touchpadMode, bool micOn,
                                                  bool speakerOn) const {
    reducer::CapabilityInputs in;
    in.linkRoutesMouse = reducer::kClientRoutesTouchpadAsMouse;

    const QString eff = effectiveSlotId(slotId);
    if (const auto* slot = slotById(eff)) {
        in.padMotion = slot->capabilities.hasMotion;
        in.padTouchpad = slot->capabilities.hasTouchpad;
        in.padLightbar = slot->capabilities.hasLightbar;
        in.padRumble = slot->capabilities.hasRumble;
        const auto hw = model_->slotHardware(eff);
        in.padTriggerRumble = hw.hasTriggerRumble;
        in.padTriggerEffects = hw.hasTriggerEffects;
        in.padPlayerLeds = hw.hasPlayerLeds;
        in.padExtendedButtons = hw.hasExtendedButtons;
        in.padMicLed = hw.hasMicLed;
        in.linkStandardEffects = hw.sdlEffects;
        in.padMic = model_->slotCarriesMicSource(eff);
        in.padSpeaker = model_->slotCarriesSpeakerSink(eff);
        in.padHapticAudio = model_->slotCarriesHapticSink(eff);
        in.linkUsb = !slot->bluetooth;
        in.padClaimable = slot->pathSupported;
        in.linkDirect = in.linkUsb && slot->pathSupported && desiredPath == QLatin1String("direct");
    }
    in.globalMotionOn = model_->featureSettings()->motionEnabled();
    in.globalRumbleOn = model_->featureSettings()->rumbleEnabled();
    in.globalTouchpadOn = model_->featureSettings()->touchpadEnabled();
    in.globalLightbarOn = model_->featureSettings()->lightbarFollowGame();
    in.userLightbarOn = lightbarEnabledFor(eff);

    const bool hostIsBluetooth = hostKind == QLatin1String("bluetooth");
    const bool hostIsMoonlight = hostKind == QLatin1String("moonlight");
    in.hostIsBluetooth = hostIsBluetooth;

    if (hostIsMoonlight) {
        // No Moonlight host reports what its emulated devices carry, so there
        // is nothing to wait on and nothing to read: the type layer is the
        // hard-coded table, and the host layer always carries. Crossing out a
        // row we cannot verify would mark every Moonlight binding degraded.
        in.hostResolved = !hostId.isEmpty();
        in.hostMouseControl = true;
        in.hostRumble = true;
        const std::uint8_t resolved = moonlight::resolveControllerType(type, in.padMotion);
        const std::uint8_t ceiling = moonlight::typeCapabilityCeiling(resolved);
        in.typeResolved = true;
        in.typeMotion = (ceiling & moonproto::kCapGyro) != 0;
        in.typeTouchpad = (ceiling & moonproto::kCapTouchpad) != 0;
        in.typeRumble = (ceiling & moonproto::kCapRumble) != 0;
        in.typeLightbar = (ceiling & moonproto::kCapRgbLed) != 0;
        // typeMic/typeSpeaker stay false: GameStream has no controller-audio
        // channel, so the type layer is the honest refusal for a Moonlight host.
        in.userMotionOn = motionOn;
        in.userRumbleOn = rumbleOn;
        in.userMicOn = micOn;
        in.userSpeakerOn = speakerOn;
        in.userTouchpadMode = touchpadMode;

        QVariantList moonRows;
        for (const auto& row : reducer::solveCapabilities(in)) {
            QVariantMap m;
            m[QStringLiteral("feature")] = capFeatureToken(row.feature);
            m[QStringLiteral("inOk")] = row.inOk;
            m[QStringLiteral("linkOk")] = row.linkOk;
            m[QStringLiteral("typeOk")] = row.typeOk;
            m[QStringLiteral("hostOk")] = row.hostOk;
            m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
            m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
            m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
            moonRows.append(m);
        }
        return moonRows;
    }

    // A Bluetooth destination is the system gamepad layer, with no catalog to
    // wait on. A satellite is resolved once its catalog lands.
    in.hostResolved = hostIsBluetooth ? !hostId.isEmpty() : model_->hasCatalogFor(hostId);

    if (!hostIsBluetooth && in.hostResolved) {
        const auto hostFeatures = model_->catalogHostFeatures(hostId);
        in.hostMouseControl = reducer::hostAdvertisesMouseControl(hostFeatures);
        const auto rumble = hostFeatures.constFind(catalog::kFeatureRumble);
        // The rumble return path predates the host block, so a satellite that
        // advertises no block at all still carries it.
        in.hostRumble = rumble == hostFeatures.constEnd() ? true : rumble->supported;
    }
    if (!hostIsBluetooth) {
        // The mic/speaker host layer alone reads the live probe rather than the
        // catalog: only /api/server/capabilities carries the host's audio
        // switches, and they can flip between sessions. Deliberately outside
        // the hostResolved gate above — the verdict is conservative false with
        // no Pending state, so an unprobed host refuses rather than waits.
        const auto audio = model_->hostControllerAudioFor(hostId);
        in.hostMic = audio.mic;
        in.hostSpeaker = audio.speaker;
        in.hostHapticAudio = audio.hapticAudio;
    }

    // Unresolved leaves typeResolved false, which refuses nothing.
    if (const auto typeDto = model_->catalogTypeFor(hostId, type)) {
        const auto known = catalog::knownFeatureSlugs();
        in.typeResolved = true;
        in.typeMotion = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMotion, known);
        in.typeTouchpad = reducer::typeOffersTouchpadDs4(*typeDto);
        in.typeRumble = reducer::isFeatureOffered(*typeDto, catalog::kFeatureRumble, known);
        in.typeTriggerRumble = type == proto::kControllerTypeXbox;
        in.typeLightbar = reducer::isFeatureOffered(*typeDto, catalog::kFeatureLightbar, known);
        const auto audioSlugs = catalog::audioFeatureSlugs();
        in.typeMic = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMic, audioSlugs);
        in.typeSpeaker = reducer::isFeatureOffered(*typeDto, catalog::kFeatureSpeaker, audioSlugs);
        in.typeMicLed =
            type == proto::kControllerTypeDualSense || type == proto::kControllerTypeDualSenseEdge;
        in.typeHapticAudio =
            type == proto::kControllerTypeDualSense || type == proto::kControllerTypeDualSenseEdge;
        in.typeExtendedButtons = type == proto::kControllerTypeDualSenseEdge;
        const auto feedbackSlugs = catalog::feedbackFeatureSlugs();
        in.typeTriggerEffects =
            reducer::isFeatureOffered(*typeDto, catalog::kFeatureTriggerEffects, feedbackSlugs);
        in.typePlayerLeds =
            reducer::isFeatureOffered(*typeDto, catalog::kFeaturePlayerLeds, feedbackSlugs);
    }

    in.userMotionOn = motionOn;
    in.userRumbleOn = rumbleOn;
    in.userMicOn = micOn;
    in.userSpeakerOn = speakerOn;
    in.userTouchpadMode = touchpadMode;

    QVariantList out;
    for (const auto& row : reducer::solveCapabilities(in)) {
        QVariantMap m;
        m[QStringLiteral("feature")] = capFeatureToken(row.feature);
        m[QStringLiteral("inOk")] = row.inOk;
        m[QStringLiteral("linkOk")] = row.linkOk;
        m[QStringLiteral("typeOk")] = row.typeOk;
        m[QStringLiteral("hostOk")] = row.hostOk;
        m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
        m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
        m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
        out.append(m);
    }
    return out;
}

QVariantList AppViewModel::canonicalCapabilitiesForCandidate(
    const QString& slotId, int type, const QString& hostKind, const QString& hostId,
    const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
    bool speakerOn) const {
    reducer::CapabilityInputs in;
    in.linkRoutesMouse = reducer::kClientRoutesTouchpadAsMouse;
    const QString eff = effectiveSlotId(slotId);
    if (const auto* slot = slotById(eff)) {
        in.padMotion = slot->capabilities.hasMotion;
        in.padTouchpad = slot->capabilities.hasTouchpad;
        in.padLightbar = slot->capabilities.hasLightbar;
        in.padRumble = slot->capabilities.hasRumble;
        const auto hw = model_->slotHardware(eff);
        in.padTriggerRumble = hw.hasTriggerRumble;
        in.padTriggerEffects = hw.hasTriggerEffects;
        in.padPlayerLeds = hw.hasPlayerLeds;
        in.padExtendedButtons = hw.hasExtendedButtons;
        in.padMicLed = hw.hasMicLed;
        in.linkStandardEffects = hw.sdlEffects;
        in.padMic = model_->slotCarriesMicSource(eff);
        in.padSpeaker = model_->slotCarriesSpeakerSink(eff);
        in.padHapticAudio = model_->slotCarriesHapticSink(eff);
        in.linkUsb = !slot->bluetooth;
        in.padClaimable = slot->pathSupported;
        in.linkDirect = in.linkUsb && slot->pathSupported && desiredPath == QLatin1String("direct");
    }
    in.globalMotionOn = model_->featureSettings()->motionEnabled();
    in.globalRumbleOn = model_->featureSettings()->rumbleEnabled();
    in.globalTouchpadOn = model_->featureSettings()->touchpadEnabled();
    in.globalLightbarOn = model_->featureSettings()->lightbarFollowGame();
    in.userLightbarOn = lightbarEnabledFor(eff);

    const bool hostIsBluetooth = hostKind == QLatin1String("bluetooth");
    const bool hostIsMoonlight = hostKind == QLatin1String("moonlight");
    in.hostIsBluetooth = hostIsBluetooth;
    if (hostIsMoonlight) {
        in.hostResolved = !hostId.isEmpty();
        in.hostMouseControl = true;
        in.hostRumble = true;
        in.hostExtendedButtons = false;
        const std::uint8_t resolved = moonlight::resolveControllerType(type, in.padMotion);
        const std::uint8_t ceiling = moonlight::typeCapabilityCeiling(resolved);
        in.typeResolved = true;
        in.typeMotion = (ceiling & moonproto::kCapGyro) != 0;
        in.typeTouchpad = (ceiling & moonproto::kCapTouchpad) != 0;
        in.typeRumble = (ceiling & moonproto::kCapRumble) != 0;
        in.typeTriggerRumble = (ceiling & moonproto::kCapTriggerRumble) != 0;
        in.typeLightbar = (ceiling & moonproto::kCapRgbLed) != 0;
    } else {
        in.hostResolved = hostIsBluetooth ? !hostId.isEmpty() : model_->hasCatalogFor(hostId);
        if (!hostIsBluetooth && in.hostResolved) {
            const auto hostFeatures = model_->catalogHostFeatures(hostId);
            in.hostMouseControl = reducer::hostAdvertisesMouseControl(hostFeatures);
            const auto rumble = hostFeatures.constFind(catalog::toQString(catalog::kFeatureRumble));
            in.hostRumble = rumble == hostFeatures.constEnd() ? true : rumble->supported;
        }
        if (!hostIsBluetooth) {
            const auto audio = model_->hostControllerAudioFor(hostId);
            in.hostMic = audio.mic;
            in.hostSpeaker = audio.speaker;
            in.hostHapticAudio = audio.hapticAudio;
        }
        if (const auto typeDto = model_->catalogTypeFor(hostId, type)) {
            const auto known = catalog::knownFeatureSlugs();
            in.typeResolved = true;
            in.typeMotion = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMotion, known);
            in.typeTouchpad = reducer::typeOffersTouchpadDs4(*typeDto);
            in.typeRumble = reducer::isFeatureOffered(*typeDto, catalog::kFeatureRumble, known);
            in.typeTriggerRumble = type == proto::kControllerTypeXbox;
            in.typeLightbar = reducer::isFeatureOffered(*typeDto, catalog::kFeatureLightbar, known);
            const auto audioSlugs = catalog::audioFeatureSlugs();
            in.typeMic = reducer::isFeatureOffered(*typeDto, catalog::kFeatureMic, audioSlugs);
            in.typeSpeaker =
                reducer::isFeatureOffered(*typeDto, catalog::kFeatureSpeaker, audioSlugs);
            in.typeMicLed = type == proto::kControllerTypeDualSense ||
                            type == proto::kControllerTypeDualSenseEdge;
            in.typeHapticAudio = type == proto::kControllerTypeDualSense ||
                                 type == proto::kControllerTypeDualSenseEdge;
            in.typeExtendedButtons = type == proto::kControllerTypeDualSenseEdge;
            const auto feedbackSlugs = catalog::feedbackFeatureSlugs();
            in.typeTriggerEffects =
                reducer::isFeatureOffered(*typeDto, catalog::kFeatureTriggerEffects, feedbackSlugs);
            in.typePlayerLeds =
                reducer::isFeatureOffered(*typeDto, catalog::kFeaturePlayerLeds, feedbackSlugs);
        }
    }
    in.userMotionOn = motionOn;
    in.userRumbleOn = rumbleOn;
    in.userMicOn = micOn;
    in.userSpeakerOn = speakerOn;
    in.userTouchpadMode = touchpadMode;

    QVariantList out;
    for (const auto& row : reducer::solveCanonicalCapabilities(in)) {
        QVariantMap m;
        m[QStringLiteral("feature")] = capFeatureToken(row.feature);
        m[QStringLiteral("inOk")] = row.inOk;
        m[QStringLiteral("linkOk")] = row.linkOk;
        m[QStringLiteral("typeOk")] = row.typeOk;
        m[QStringLiteral("hostOk")] = row.hostOk;
        m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
        m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
        m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
        out.append(m);
    }
    return out;
}

QVariantList AppViewModel::typeFeatureSummary(const QString& hostId, int type) const {
    const auto typeDto = model_->catalogTypeFor(hostId, type);
    // No catalog, no pills: a guessed "supported" is worse than saying nothing.
    if (!typeDto.has_value()) { return {}; }

    const auto known = catalog::knownFeatureSlugs();
    // The solver's fixed render order, so the preview pills and the full table
    // cannot end up using two vocabularies.
    const std::pair<const char*, bool> rows[] = {
        {"gamepad", true},
        {"triggers", true},
        {"motion", reducer::isFeatureOffered(*typeDto, catalog::kFeatureMotion, known)},
        {"touchpad", reducer::typeOffersTouchpadDs4(*typeDto)},
        {"mouse", true},
        {"rumble", reducer::isFeatureOffered(*typeDto, catalog::kFeatureRumble, known)},
        {"lightbar", reducer::isFeatureOffered(*typeDto, catalog::kFeatureLightbar, known)},
    };
    QVariantList out;
    for (const auto& [feature, supported] : rows) {
        QVariantMap m;
        m[QStringLiteral("feature")] = QString::fromLatin1(feature);
        m[QStringLiteral("supported")] = supported;
        out.append(m);
    }
    return out;
}

// ── Host slot accounting ────────────────────────────────────────────────────

int AppViewModel::hostBoundSlotCount(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return 0; }
    int count = 0;
    for (const auto& s : model_->state().slotList) {
        if (s.boundConnectionId.has_value() && *s.boundConnectionId == connectionId) { ++count; }
    }
    return count;
}

int AppViewModel::hostSlotCapacity() const { return kDefaultSatelliteSlotCapacity; }

int AppViewModel::hostSlotCapacityFor(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return kDefaultSatelliteSlotCapacity; }
    if (model_->moonlight()->knows(connectionId)) { return kMoonlightSlotCapacity; }
    if (const auto* conn = model_->wifi()->get(connectionId)) {
        return std::clamp(conn->maxControllers(), 1, kDefaultSatelliteSlotCapacity);
    }
    return kDefaultSatelliteSlotCapacity;
}

QString AppViewModel::displacedSlotName(const QString& connectionId) const {
    const int capacity = hostSlotCapacityFor(connectionId);
    if (hostBoundSlotCount(connectionId) < capacity) { return {}; }
    for (const auto& s : model_->state().slotList) {
        if (s.boundConnectionId.has_value() && *s.boundConnectionId == connectionId) {
            return s.name;
        }
    }
    return {};
}

// ── Binding-draft helpers ───────────────────────────────────────────────────

std::vector<reducer::SlotIdentityInfo> AppViewModel::currentSlotIdentities() const {
    std::vector<reducer::SlotIdentityInput> raw;
    const auto& slotsRef = model_->state().slotList;
    raw.reserve(static_cast<std::size_t>(slotsRef.size()));
    for (const auto& s : slotsRef) {
        raw.push_back(reducer::SlotIdentityInput{
            s.id.toStdString(),
            s.vendorId,
            s.productId,
            s.usbDirect,
            s.bluetooth,
            s.bindable,
            s.padIdentity.toStdString(),
        });
    }
    return reducer::buildSlotIdentities(raw, knownSlotIdentities_);
}

QString AppViewModel::effectiveSlotId(const QString& slotId) const {
    const QString resolved = resolveCurrentSlotId(slotId);
    return resolved.isEmpty() ? slotId : resolved;
}

std::optional<std::pair<int, int>> AppViewModel::resolveSlotVidPidFor(const QString& slotId) const {
    const QString eff = effectiveSlotId(slotId);
    if (const auto vidPid = resolveSlotVidPid(model_, eff)) { return vidPid; }
    if (const auto it = knownSlotIdentities_.find(slotId.toStdString());
        it != knownSlotIdentities_.end() && it->second.hasUsbIdentity()) {
        return std::make_pair(it->second.vendorId, it->second.productId);
    }
    return std::nullopt;
}

QString AppViewModel::resolveCurrentSlotId(const QString& slotId) const {
    return QString::fromStdString(reducer::resolveSlotIdentity(
        slotId.toStdString(), knownSlotIdentities_, currentSlotIdentities(), false, false));
}

QString AppViewModel::resolveSlotIdForBind(const QString& slotId) const {
    return QString::fromStdString(reducer::resolveSlotIdentity(
        slotId.toStdString(), knownSlotIdentities_, currentSlotIdentities(), true, true));
}

QVariantMap AppViewModel::smartBindingDefault(const QString& slotId) const {
    QVariantMap out;
    out[QStringLiteral("hasSelection")] = false;
    const QString eff = resolveCurrentSlotId(slotId);
    if (eff.isEmpty()) { return out; }

    std::vector<reducer::DestinationCandidate> candidates;
    for (const auto& link : model_->connections()->connections().value()) {
        const bool online = reducer::isLiveLink(link.live);
        const int openSlots = std::max(0, link.maxControllers - link.yourSlots - link.otherSlots);
        candidates.push_back(reducer::DestinationCandidate{
            link.id,
            false,
            true,
            online,
            openSlots,
        });
    }
    for (const auto& row : model_->moonlight()->rows()) {
        const int openSlots = std::max(0, kMoonlightSlotCapacity - hostBoundSlotCount(row.uuid));
        const bool online =
            row.paired && row.discovered && row.phase != moonlight::HostPhase::Failed;
        candidates.push_back(reducer::DestinationCandidate{
            row.uuid.toStdString(),
            true,
            row.paired,
            online,
            openSlots,
        });
    }

    const auto picked = reducer::pickSmartPreselectedDestination(candidates);
    if (!picked.has_value()) { return out; }

    const QString hostId = QString::fromStdString(picked->id);
    const QString hostKind =
        picked->isMoonlight ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    int pickedType = -1;
    if (picked->isMoonlight) {
        pickedType = model_->moonlightBindingType(hostId, eff);
    } else {
        pickedType = model_->currentTypeForConnection(hostId, eff);
        if (pickedType < 0) {
            const QVariantList types = emulateTypesForHost(hostId);
            if (!types.isEmpty()) {
                pickedType = types.first().toMap().value(QStringLiteral("type"), -1).toInt();
            }
        }
    }

    out[QStringLiteral("hasSelection")] = true;
    out[QStringLiteral("hostId")] = hostId;
    out[QStringLiteral("hostKind")] = hostKind;
    out[QStringLiteral("type")] = pickedType;
    return out;
}

bool AppViewModel::isVerifiedModel(const QString& slotId) const {
    const auto* slot = slotById(effectiveSlotId(slotId));
    return slot != nullptr && slot->verifiedModel;
}

QString AppViewModel::touchpadModeFor(const QString& connectionId) const {
    const auto pick = model_->touchpadModeStore()->modeFor(connectionId.toStdString());
    const bool hostAdvertisesMouse =
        reducer::hostAdvertisesMouseControl(model_->catalogHostFeatures(connectionId));
    return touchpadChoiceForPick(pick, reducer::mouseModeAvailable(hostAdvertisesMouse));
}

void AppViewModel::setTouchpadMode(const QString& connectionId, const QString& mode) {
    if (connectionId.isEmpty()) { return; }
    const auto pick = touchpadPickForChoice(mode);
    if (!pick.has_value()) { return; } // unrecognised mode, forward-compat no-op
    model_->touchpadModeStore()->setMode(connectionId.toStdString(), *pick);
}

QVariantMap AppViewModel::bindingFeatures(const QString& slotId) const {
    const auto* slot = slotById(slotId);
    if (slot == nullptr) { return {}; }
    const QString moon = model_->moonlightBoundHostFor(slotId);
    const bool isMoon = !moon.isEmpty();
    const QString hostId = isMoon ? moon : slot->boundConnectionId.value_or(QString());
    if (hostId.isEmpty()) { return {}; }
    const QString kind = isMoon ? QStringLiteral("moonlight") : QStringLiteral("satellite");
    const int type = isMoon ? model_->moonlightBindingType(hostId, slotId)
                            : model_->currentTypeForConnection(hostId, slotId);
    const QString path = slot->usbDirect ? QStringLiteral("direct") : QStringLiteral("standard");
    const int touchpad = touchpadRoutingFor(slotId) == QLatin1String("pad") ? 1 : 0;
    const bool micLive = slot->micArmed && !slot->micMuted;
    const auto rows = canonicalCapabilitiesForCandidate(
        slotId, type, kind, hostId, path, motionEnabledFor(slotId), rumbleEnabledFor(slotId),
        touchpad, micEnabledFor(slotId), speakerEnabledFor(slotId));
    return activeDirections(rows, micLive);
}

QVariantList AppViewModel::savedConnectionCards(const bool availableOnly) const {
    QList<ConnectionCard> cards;
    const auto names = connectionModel_.roleNames();
    for (int i = 0; i < connectionModel_.count(); ++i) {
        const auto index = connectionModel_.index(i);
        QVariantMap row;
        for (auto role = names.cbegin(); role != names.cend(); ++role) {
            row.insert(QString::fromLatin1(role.value()), connectionModel_.data(index, role.key()));
        }
        const auto link = row.value(QStringLiteral("linkState")).toString();
        if (link == QLatin1String("found")) { continue; }
        const auto id = row.value(QStringLiteral("connectionId")).toString();
        if (!model_->wifi()->hasPersistedPairing(id)) { continue; }
        row[QStringLiteral("pcKey")] = QStringLiteral("satellite:") + id;
        row[QStringLiteral("kind")] = QStringLiteral("satellite");
        const bool live = row.value(QStringLiteral("liveLink")).toBool();
        const bool ready = link == QLatin1String("ready");
        const int active = row.value(QStringLiteral("yourSlots")).toInt();
        const int other = row.value(QStringLiteral("otherSlots")).toInt();
        const int capacity = row.value(QStringLiteral("maxControllers")).toInt();
        const bool busy = row.value(QStringLiteral("sessionFailure")) == QStringLiteral("busy");
        cards.append({row, live, ready, active, other, capacity, busy});
    }
    for (const auto& host : model_->moonlight()->rows()) {
        if (!host.paired) { continue; }
        const bool live = host.link == source::moon::MoonlightLinkState::Live;
        const bool ready = host.discovered && host.phase != moonlight::HostPhase::Failed;
        QVariantMap row;
        row[QStringLiteral("connectionId")] = host.uuid;
        row[QStringLiteral("pcKey")] = QStringLiteral("moonlight:") + host.uuid;
        row[QStringLiteral("kind")] = QStringLiteral("moonlight");
        row[QStringLiteral("label")] = host.name.isEmpty() ? host.address : host.name;
        row[QStringLiteral("ip")] = host.address;
        row[QStringLiteral("liveLink")] = live;
        row[QStringLiteral("linkState")] = moonlightLinkToken(host.link);
        row[QStringLiteral("appName")] = host.lastAppName;
        const int bound = hostBoundSlotCount(host.uuid);
        row[QStringLiteral("yourSlots")] = bound;
        row[QStringLiteral("otherSlots")] = 0;
        row[QStringLiteral("maxControllers")] = kMoonlightSlotCapacity;
        cards.append({row, live, ready, host.controllers, 0, kMoonlightSlotCapacity, false});
    }
    return connectionCards(std::move(cards), availableOnly);
}

QString AppViewModel::touchpadRoutingFor(const QString& slotId) const {
    const auto touchReachesHost = model_->moonlightTouchReachesHost(slotId);
    return touchReachesHost.has_value()
               ? touchpadChoiceForMoonlight(*touchReachesHost)
               : touchpadChoiceForMode(model_->declaredTouchpadMode(slotId));
}

bool AppViewModel::motionEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::MotionEnabledStore::kDefaultEnabled; }
    return model_->motionEnabledStore()->isEnabled(effectiveSlotId(slotId).toStdString());
}

QString AppViewModel::steamTrackpadsFor(const QString& slotId) const {
    return steamTrackpadsToken(model_->steamTrackpadsFor(effectiveSlotId(slotId)));
}

QString AppViewModel::trackpadPickFor(const QString& slotId) const {
    return trackpadPickToken(model_->trackpadPickFor(effectiveSlotId(slotId)));
}

QStringList AppViewModel::trackpadPickChoicesFor(const QString& slotId) const {
    const QString eff = effectiveSlotId(slotId);
    const QString connectionId = model_->hub()->bindings().value(eff);
    const bool hostAdvertisesMouse =
        reducer::hostAdvertisesMouseControl(model_->catalogHostFeatures(connectionId));
    return trackpadPickTokens(reducer::offeredTrackpadPicks(
        model_->steamTrackpadsFor(eff), reducer::mouseModeAvailable(hostAdvertisesMouse)));
}

int AppViewModel::trackpadPickDraftModeFor(const QString& slotId) const {
    return trackpadPickDraftMode(model_->trackpadPickFor(effectiveSlotId(slotId)));
}

void AppViewModel::setTrackpadPick(const QString& slotId, const QString& pick) {
    if (slotId.isEmpty()) { return; }
    model_->setSlotTrackpadPick(effectiveSlotId(slotId), pick.toStdString());
}

bool AppViewModel::rumbleEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::RumbleEnabledStore::kDefaultEnabled; }
    return model_->rumbleEnabledStore()->isEnabled(effectiveSlotId(slotId));
}

void AppViewModel::setRumbleEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    model_->rumbleEnabledStore()->setEnabled(effectiveSlotId(slotId), on);
}

bool AppViewModel::lightbarEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return true; }
    return model_->featureSettings()->slotLightbarFollowGame(effectiveSlotId(slotId));
}

void AppViewModel::setLightbarEnabled(const QString& slotId, bool followGame) {
    if (slotId.isEmpty()) { return; }
    model_->featureSettings()->setSlotLightbarFollowGame(effectiveSlotId(slotId), followGame);
}

bool AppViewModel::micEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::MicEnabledStore::kDefaultEnabled; }
    return model_->micEnabledStore()->isEnabled(effectiveSlotId(slotId).toStdString());
}

void AppViewModel::setMicEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    model_->micEnabledStore()->setEnabled(effectiveSlotId(slotId).toStdString(), on);
}

bool AppViewModel::speakerEnabledFor(const QString& slotId) const {
    if (slotId.isEmpty()) { return source::SpeakerEnabledStore::kDefaultEnabled; }
    return model_->speakerEnabledStore()->isEnabled(effectiveSlotId(slotId).toStdString());
}

void AppViewModel::setSpeakerEnabled(const QString& slotId, bool on) {
    if (slotId.isEmpty()) { return; }
    model_->speakerEnabledStore()->setEnabled(effectiveSlotId(slotId).toStdString(), on);
}

void AppViewModel::toggleSlotMicMute(const QString& slotId) {
    if (slotId.isEmpty()) { return; }
    model_->toggleSlotMicMute(effectiveSlotId(slotId));
}

void AppViewModel::toggleAllMics() { model_->toggleAllMics(); }

QString AppViewModel::micIndicator() const {
    return tokens::micIndicatorToken(model_->micIndicator());
}

QString AppViewModel::discoverySourceFor(const QString& serverId) const {
    for (const auto& s : model_->wifi()->discoveredServers()) {
        if (s.id() == serverId) { return models::discoverySourceLabel(s.source); }
    }
    return {};
}

// ── Apply ───────────────────────────────────────────────────────────────────

bool AppViewModel::applyInFlight() const { return reducer::applyInFlight(apply_); }
bool AppViewModel::applyCancellable() const { return reducer::applyCancellable(apply_); }
QString AppViewModel::applyConnectionState() const { return applyStepToken(apply_.connection); }
QString AppViewModel::applyDestinationState() const { return applyStepToken(apply_.destination); }

void AppViewModel::applyBinding(const QString& slotId, const QString& connectionId, int type,
                                const QString& desiredPath, bool motionOn, bool rumbleOn,
                                int touchpadMode, bool micOn, bool speakerOn) {
    if (applyInFlight()) { return; } // one run at a time; the overlay is modal

    // Re-resolve before anything is written: an earlier path switch can have
    // retired the id the page opened with, and binding a dead id silently does
    // nothing.
    const QString resolved = resolveSlotIdForBind(slotId);
    if (resolved.isEmpty()) {
        apply_ = reducer::ApplyState{};
        emit applyChanged();
        emit applyFinished(false, QStringLiteral("slotGone"), false);
        return;
    }

    applySlotId_ = resolved;
    applyConnectionId_ = connectionId;
    applyType_ = type;
    applyIsMoonlight_ = model_->moonlight()->knows(connectionId);
    applyMotionOn_ = motionOn;
    applyRumbleOn_ = rumbleOn;
    applyTouchpadMode_ = touchpadMode;
    applyMicOn_ = micOn;
    applySpeakerOn_ = speakerOn;
    applyBindSnapshot_ = ApplyBindSnapshot{};

    // Only a claimable wired pad has a path at all, and only a genuine change is
    // worth a 20 s budget.
    const auto* slot = slotById(resolved);
    const bool wantsDirect = desiredPath == QLatin1String("direct");
    bool needsPathSwitch = false;
    if (slot != nullptr && slot->pathSupported && !slot->bluetooth &&
        (desiredPath == QLatin1String("direct") || desiredPath == QLatin1String("standard"))) {
        const bool currentlyDirect = slot->desiredPath == reducer::PathChoice::Direct;
        needsPathSwitch = currentlyDirect != wantsDirect;
    }

    dispatchApply(reducer::apply_event::Start{needsPathSwitch, wantsDirect});
    applyTickTimer_->start();
    if (needsPathSwitch) {
        applyPathTimer_->start();
        setSlotPath(resolved, desiredPath);
        return; // the tick sees the FSM settle and hands off to the bind
    }
    beginApplyBind();
}

void AppViewModel::beginApplyBind() {
    if (!applyIsMoonlight_) {
        applyBindSnapshot_ = ApplyBindSnapshot{};
        const QString eff = effectiveSlotId(applySlotId_);
        applyBindSnapshot_.active = true;
        applyBindSnapshot_.slotId = applySlotId_;
        applyBindSnapshot_.effSlotId = eff;
        applyBindSnapshot_.targetConnectionId = applyConnectionId_;
        if (const auto priorType =
                model_->rememberedTypeForConnection(applyConnectionId_, applySlotId_)) {
            applyBindSnapshot_.hadPriorRememberedType = true;
            applyBindSnapshot_.priorRememberedType = *priorType;
        }
        applyBindSnapshot_.priorTouchpadMode =
            model_->touchpadModeStore()->modeFor(applyConnectionId_.toStdString());
        applyBindSnapshot_.priorMotionOn = motionEnabledFor(applySlotId_);
        applyBindSnapshot_.priorRumbleOn = rumbleEnabledFor(applySlotId_);
        applyBindSnapshot_.priorMicOn = micEnabledFor(applySlotId_);
        applyBindSnapshot_.priorSpeakerOn = speakerEnabledFor(applySlotId_);
        const auto currentBindings = model_->hub()->bindings();
        applyBindSnapshot_.priorHubHostId = currentBindings.value(eff);
        for (auto it = currentBindings.begin(); it != currentBindings.end(); ++it) {
            if (it.value() == applyConnectionId_ && it.key() != eff) {
                applyBindSnapshot_.priorDisplacedSlotId = it.key();
                break;
            }
        }
        applyBindSnapshot_.priorMoonlightBinding = model_->moonlight()->standingBinding(eff);
    }

    // Every setting is written BEFORE the binding, because ConnectionHub::bind
    // resolves the type, the motion grant and the touchpad mode while it builds
    // the descriptor. One PUT then carries the whole draft; writing them after
    // would re-attach the slot once per setting. The type goes straight into the
    // store because AppModel::setSlotControllerType needs an existing binding
    // and would bind a second time.
    if (const auto selected = reducer::selectedBindingType(applyType_)) {
        model_->rememberControllerType(applyConnectionId_, applySlotId_, *selected);
    }
    setMotionEnabled(applySlotId_, applyMotionOn_);
    if (const auto choice = touchpadChoiceForDraftMode(applyTouchpadMode_)) {
        setTouchpadMode(applyConnectionId_, *choice);
    }
    setRumbleEnabled(applySlotId_, applyRumbleOn_);
    setMicEnabled(applySlotId_, applyMicOn_);
    setSpeakerEnabled(applySlotId_, applySpeakerOn_);
    if (applyIsMoonlight_) {
        // The host remembers the last pick so the NEXT binding on it starts
        // where this one did. The binding still owns the type it sends; this is
        // a seed, not the authority.
        setMoonlightControllerType(applyConnectionId_, applyType_);
        // A binding to a Moonlight host is a durable INTENT, not a handshake:
        // there is no descriptor to PUT and nothing to be refused by. The
        // session is started or joined here if the host is already trusted and
        // reachable, and its state is reported by the session section rather
        // than by failing the apply. Nothing about the host may block saving
        // what the user asked for.
        bindMoonlight(applySlotId_, applyConnectionId_);
        dispatchApply(reducer::apply_event::BindAccepted{});
        return;
    }
    bindSlot(applySlotId_, applyConnectionId_);
    applyBindTimer_->start();
}

void AppViewModel::restoreApplyBindSnapshot() {
    if (!applyBindSnapshot_.active) { return; }
    const ApplyBindSnapshot snap = std::move(applyBindSnapshot_);
    applyBindSnapshot_ = ApplyBindSnapshot{};

    const QString resolvedEff = effectiveSlotId(snap.slotId);
    const auto bindings = model_->hub()->bindings();
    if (bindings.value(resolvedEff) == snap.targetConnectionId) {
        model_->hub()->unbind(resolvedEff);
    } else if (!snap.effSlotId.isEmpty() &&
               bindings.value(snap.effSlotId) == snap.targetConnectionId) {
        model_->hub()->unbind(snap.effSlotId);
    }

    if (snap.hadPriorRememberedType) {
        model_->rememberControllerType(snap.targetConnectionId, snap.slotId,
                                       snap.priorRememberedType);
    } else {
        model_->forgetRememberedTypeForConnection(snap.targetConnectionId, snap.slotId);
    }
    setMotionEnabled(snap.slotId, snap.priorMotionOn);
    if (snap.priorTouchpadMode.has_value()) {
        model_->touchpadModeStore()->setMode(snap.targetConnectionId.toStdString(),
                                             *snap.priorTouchpadMode);
    } else {
        model_->touchpadModeStore()->clearMode(snap.targetConnectionId.toStdString());
    }
    setRumbleEnabled(snap.slotId, snap.priorRumbleOn);
    setMicEnabled(snap.slotId, snap.priorMicOn);
    setSpeakerEnabled(snap.slotId, snap.priorSpeakerOn);

    if (snap.priorMoonlightBinding.has_value()) {
        repository::MoonlightBinding restored = *snap.priorMoonlightBinding;
        restored.slotId = resolvedEff;
        model_->moonlight()->rememberBinding(restored);
        model_->bindMoonlightSlot(resolvedEff, restored.hostUuid);
    } else if (!snap.priorHubHostId.isEmpty()) {
        model_->hub()->bind(resolvedEff, snap.priorHubHostId);
    }

    if (!snap.priorDisplacedSlotId.isEmpty()) {
        const QString displacedEff = effectiveSlotId(snap.priorDisplacedSlotId);
        if (!displacedEff.isEmpty() && slotById(displacedEff) != nullptr &&
            model_->hub()->bindings().value(displacedEff).isEmpty()) {
            model_->hub()->bind(displacedEff, snap.targetConnectionId);
        }
    }
}

void AppViewModel::cancelApply() {
    const reducer::ApplyState before = apply_;
    const auto plan = reducer::planApplyCancel(before, applyBindSnapshot_.active);
    if (!plan.acceptCancel) { return; }

    const QString slotId = applySlotId_;
    apply_ = reducer::reduceApply(before, reducer::apply_event::Cancel{});
    applyPathTimer_->stop();
    applyBindTimer_->stop();
    applyTickTimer_->stop();

    if (plan.undoBinding) { restoreApplyBindSnapshot(); }
    if (plan.revertDirectToStandard && !slotId.isEmpty()) {
        const QString resolvedId = resolveSlotIdForBind(slotId);
        setSlotPath(resolvedId.isEmpty() ? slotId : resolvedId, QStringLiteral("standard"));
    }

    emit applyChanged();
    emit applyFinished(false,
                       apply_.failure.has_value() ? tokens::applyFailureToken(*apply_.failure)
                                                  : QStringLiteral("cancelled"),
                       apply_.directFellBack);
}

void AppViewModel::dispatchApply(const reducer::ApplyEvent& event) {
    const reducer::ApplyState before = apply_;
    apply_ = reducer::reduceApply(before, event);
    if (apply_.phase == before.phase && apply_.connection == before.connection &&
        apply_.destination == before.destination &&
        apply_.elapsedMsOnStep == before.elapsedMsOnStep &&
        apply_.directFellBack == before.directFellBack) {
        return; // the machine refused the event, so nothing moved
    }

    const bool enteredBinding = before.phase == reducer::ApplyPhase::SwitchingPath &&
                                apply_.phase == reducer::ApplyPhase::Binding;
    if (before.phase == reducer::ApplyPhase::SwitchingPath &&
        apply_.phase != reducer::ApplyPhase::SwitchingPath) {
        applyPathTimer_->stop();
    }
    if (!reducer::applyInFlight(apply_)) {
        applyPathTimer_->stop();
        applyBindTimer_->stop();
        applyTickTimer_->stop();
        applyBindSnapshot_ = ApplyBindSnapshot{};
    }

    emit applyChanged();
    if (enteredBinding) { beginApplyBind(); }

    switch (apply_.phase) {
    case reducer::ApplyPhase::Succeeded:
        emit applyFinished(true, QString(), apply_.directFellBack);
        break;
    case reducer::ApplyPhase::Failed:
    case reducer::ApplyPhase::Cancelled:
        emit applyFinished(false,
                           apply_.failure.has_value() ? tokens::applyFailureToken(*apply_.failure)
                                                      : QStringLiteral("bindRejected"),
                           apply_.directFellBack);
        break;
    default:
        break;
    }
}

// The same derived predicate the slot card's spinner reads, so the overlay and the card cannot
// disagree about when a claim has settled. The slot id is re-resolved first, because a claim can
// replace the SDL slot with the Direct one mid-switch.
void AppViewModel::checkPathSettled() {
    const QString liveId = resolveSlotIdForBind(applySlotId_);
    if (liveId != applySlotId_ && !liveId.isEmpty()) { applySlotId_ = liveId; }
    const auto* live = slotById(applySlotId_);
    if (live == nullptr) { return; }
    const bool switching = reducer::slotPathSwitching(
        live->pathPhase, live->desiredPath, live->usbDirect, live->liveRates.directPollHz,
        live->directFailure.has_value(), live->waitingForController);
    if (switching) { return; }
    dispatchApply(reducer::apply_event::PathSettled{live->pathPhase == reducer::UsbPhase::Direct});
}

// The hub binds locally and the satellite answers asynchronously, so the outcome must never be read
// on the tick that ENTERED this step: the local bind is synchronous and a same-tick read reports
// success before the satellite has had a chance to refuse.
void AppViewModel::checkBindReadback(const models::ControllerSlot& slot) {
    if (apply_.elapsedMsOnStep <= 0) { return; }
    const bool stillBound =
        slot.boundConnectionId.has_value() && *slot.boundConnectionId == applyConnectionId_;
    if (!stillBound) {
        dispatchApply(reducer::apply_event::BindRejected{/*unreachable=*/false});
        return;
    }
    if (slot.connected()) { dispatchApply(reducer::apply_event::BindReadback{slot.bindingResult}); }
}

void AppViewModel::onApplyTick() {
    dispatchApply(reducer::apply_event::Tick{kApplyTickMs});
    if (!applyInFlight()) { return; }

    // The pad going away mid-apply is terminal from either step.
    const auto* slot = slotById(applySlotId_);
    if (slot == nullptr && resolveSlotIdForBind(applySlotId_).isEmpty()) {
        dispatchApply(reducer::apply_event::SlotVanished{});
        return;
    }
    if (apply_.phase == reducer::ApplyPhase::SwitchingPath) {
        checkPathSettled();
        return;
    }
    // A Moonlight bind settles the instant it is written, so there is no readback to wait on and
    // no host state that could turn it into a failure. The host remembers the last pick so the NEXT
    // binding on it starts where this one did; the binding still owns the type it sends, and this
    // is a seed, not the authority.
    if (applyIsMoonlight_) {
        setMoonlightControllerType(applyConnectionId_, applyType_);
        return;
    }
    if (slot != nullptr) { checkBindReadback(*slot); }
}

// ── Licenses ────────────────────────────────────────────────────────────────

QVariantList AppViewModel::licenses() const {
    return licenseRows(ui::loadBundledLicenseManifest());
}

// ── Onboarding + external links ─────────────────────────────────────────────

void AppViewModel::markOnboardingComplete() {
    // onboardingSub_ emits onboardingNeededChanged on the store republish.
    model_->onboardingStore()->markWelcomeCompleted();
}

void AppViewModel::openExternalUrl(const QString& url) {
    if (url.isEmpty()) { return; }
    // The sink returns false when it could not hand the URL off, and errorMessage
    // is the QML toast channel. Without a sink, tests take the same path.
    const bool ok =
        externalOpenSink_ ? externalOpenSink_(url) : QDesktopServices::openUrl(QUrl(url));
    if (!ok) { emit errorMessage(tr("Couldn’t open browser")); }
}

// ── Auto-updater ────────────────────────────────────────────────────────────

QString AppViewModel::updatePhase() const {
    if (runningInFlatpak()) { return QStringLiteral("disabled"); }
    return updatePhaseToken(update_.phase);
}

bool AppViewModel::updateChecksEnabled() const {
    if (runningInFlatpak()) { return false; }
    return update_.checksEnabled;
}

QString AppViewModel::updateVersion() const {
    return QString::fromStdString(update_.availableVersion);
}

QString AppViewModel::updateErrorToken() const {
    if (update_.phase != reducer::UpdatePhase::Failed) { return {}; }
    return updateErrorTokenFor(update_.error);
}

QString AppViewModel::updateNotesUrl() const { return QString::fromStdString(update_.notesUrl); }

QDateTime AppViewModel::updateLastCheck() const { return model_->updates()->lastCheck(); }

void AppViewModel::setUpdateChecksEnabled(bool enabled) {
    if (runningInFlatpak()) { return; }
    model_->updatePreferenceStore()->setChecksEnabled(enabled);
}

void AppViewModel::checkForUpdatesNow() {
    if (runningInFlatpak()) { return; }
    model_->updates()->checkNow();
}

void AppViewModel::skipUpdate() { model_->updates()->skipAvailableVersion(); }

void AppViewModel::openReleaseNotes() {
    const QString url = update_.notesUrl.empty() ? QString::fromLatin1(kReleasesPageUrl)
                                                 : QString::fromStdString(update_.notesUrl);
    openExternalUrl(url);
}

// ── Diagnostics ─────────────────────────────────────────────────────────────

void AppViewModel::triggerToastAction(const QString& actionToken) {
    model_->notifications()->invokeAction(actionToken);
}

QVariantList AppViewModel::diagnosticsHosts() const {
    QVariantList out;
    for (const auto& link : model_->connections()->connections().value()) {
        const auto* conn = model_->wifi()->get(QString::fromStdString(link.id));
        const HostSessionFacts facts =
            conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
        out.append(hostCardRow(link, facts));
    }
    return out;
}

QVariantMap AppViewModel::diagnosticsHost(const QString& connectionId) const {
    const std::string targetId = connectionId.toStdString();
    for (const auto& link : model_->connections()->connections().value()) {
        if (link.id != targetId) { continue; }
        const auto* conn = model_->wifi()->get(connectionId);
        const HostSessionFacts facts =
            conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
        return hostCardRow(link, facts);
    }
    return {};
}

// A slot drives one destination at a time, and the two host kinds keep separate
// tables, so the Moonlight side is asked first and the satellite side after.
QVariantMap AppViewModel::bindingDiagnostics(const QString& slotId) const {
    const QString eff = resolveCurrentSlotId(slotId);
    const auto* slot = eff.isEmpty() ? nullptr : slotById(eff);
    if (slot == nullptr) { return {}; }
    const QString moonlightHost = model_->moonlightBoundHostFor(eff);
    if (!moonlightHost.isEmpty()) { return moonlightBindingDiagnostics(*slot, moonlightHost); }
    if (slot->boundConnectionId.has_value()) {
        return satelliteBindingDiagnostics(*slot, *slot->boundConnectionId);
    }
    return {{QStringLiteral("bound"), false}};
}

QVariantMap AppViewModel::satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                                      const QString& hostId) const {
    const auto* conn = model_->wifi()->get(hostId);
    const BindingWireFacts wire =
        conn != nullptr ? bindingWireFactsOf(*conn, slot.id) : BindingWireFacts{};
    const int type = bindingTypeOf(wire, model_->currentTypeForConnection(hostId, slot.id));
    const int touchpadPick = touchpadPickIndex(touchpadModeFor(hostId));
    QVariantMap row = bindingWireRow(wire);
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("satellite");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = composer::boundHostLabelOf(slot);
    row[QStringLiteral("touchpadPick")] = touchpadPick;
    row[QStringLiteral("solvedType")] = type;
    row[QStringLiteral("typeName")] =
        catalogTypeName(model_->pickableTypesForConnection(hostId), type);
    row[QStringLiteral("capabilities")] =
        capabilityForCandidate(slot.id, type, QStringLiteral("satellite"), hostId,
                               tokens::desiredPathToken(slot.desiredPath),
                               motionEnabledFor(slot.id), rumbleEnabledFor(slot.id), touchpadPick,
                               micEnabledFor(slot.id), speakerEnabledFor(slot.id));
    return row;
}

// No descriptor and no ack on this path: GameStream declares a pad on arrival
// and reports nothing back, so the wire side stays undeclared. The type is the
// binding's own, the one bindMoonlightSlot sends, never the host's last pick; the
// touchpad pick is the host's, as the binding editor seeds it, and the host is
// named as its row names it.
QVariantMap AppViewModel::moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                                      const QString& hostId) const {
    const auto host = moonlightRowFor(model_, hostId);
    const int type = model_->moonlightBindingType(hostId, slot.id);
    QString label = hostId;
    if (host) { label = !host->name.isEmpty() ? host->name : host->address; }
    const int touchpadPick = touchpadPickIndex(touchpadModeFor(hostId));
    QVariantMap row = bindingWireRow(BindingWireFacts{});
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("moonlight");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = label;
    row[QStringLiteral("touchpadPick")] = touchpadPick;
    row[QStringLiteral("solvedType")] = type;
    row[QStringLiteral("capabilities")] =
        capabilityForCandidate(slot.id, type, QStringLiteral("moonlight"), hostId,
                               tokens::desiredPathToken(slot.desiredPath),
                               motionEnabledFor(slot.id), rumbleEnabledFor(slot.id), touchpadPick,
                               micEnabledFor(slot.id), speakerEnabledFor(slot.id));
    return row;
}

QVariantList AppViewModel::diagnosticsLog() const {
    return diagnosticsLogRows(model_->diagnosticsLog().value());
}

void AppViewModel::copyToClipboard(const QString& text) const {
    if (auto* clipboard = QGuiApplication::clipboard()) { clipboard->setText(text); }
}

void AppViewModel::startInputInspection(const QString& slotId) {
    if (slotId != inspectedSlotId_) { dropStickTest(); }
    inspectedSlotId_ = slotId;
    model_->setInspectionActive(true);
    syncGamepadOwnership();
    inspectionTimer_->start();
    onInspectionTick();
}

// A stick test the inspector stops measuring has no result to ask about.
void AppViewModel::dropStickTest() {
    const bool measuring = stickBench_.phase() == input::StickTestPhase::Running;
    if (measuring && !inspectedSlotId_.isEmpty()) {
        model_->bench()->cancel(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    stickBench_.clear();
}

void AppViewModel::stopInputInspection() {
    inspectionTimer_->stop();
    dropStickTest();
    inspectedSlotId_.clear();
    model_->setInspectionActive(false);
    syncGamepadOwnership();
    publishInputSnapshot({});
    publishStickTest(steadyNowMs());
}

void AppViewModel::startStickTest(const QString& kind) {
    const auto parsed = stickTestKindFrom(kind);
    if (inspectedSlotId_.isEmpty() || !parsed.has_value()) { return; }
    const std::int64_t now = steadyNowMs();
    stickBench_.start(*parsed, now);
    model_->bench()->start(inspectedSlotId_, benchTestOfStickKind(*parsed));
    publishStickTest(now);
}

QStringList AppViewModel::benchItems(const QString& slotId) const {
    return benchItemsRow(model_->router()->feedbackInputs(slotId));
}

void AppViewModel::startBenchTest(const QString& slotId, const QString& test) {
    const auto parsed = benchTestFrom(test);
    if (slotId.isEmpty() || !parsed.has_value()) { return; }
    const bool offered = model_->benchOffers(slotId, reducer::benchItemOf(*parsed));
    if (!offered) { return; }
    model_->bench()->start(slotId, *parsed);
}

void AppViewModel::stopBenchTest(const QString& slotId) { model_->bench()->endNow(slotId); }

void AppViewModel::answerBenchTest(const QString& slotId, bool worked) {
    model_->bench()->answer(slotId, worked);
}

QVariantMap AppViewModel::benchState(const QString& slotId) const {
    const composer::FeedbackBenchCoordinator* bench = model_->bench();
    return benchStateRow(BenchStateInputs{bench->runFor(slotId), bench->micMeterFor(slotId),
                                          bench->unavailableFor(slotId)});
}

// The stick tests read the report as the pad sent it: a drift the dead zone
// hides is still the drift they have to measure.
void AppViewModel::onInspectionTick() {
    const auto seen = model_->processor()->inspect(inspectedSlotId_.toStdString());
    publishInputSnapshot(inputSnapshotRow(seen));
    if (seen.raw.has_value()) {
        stickBench_.sample(input::stickSampleOf(seen.raw->lx, seen.raw->ly),
                           input::stickSampleOf(seen.raw->rx, seen.raw->ry));
    }
    const std::int64_t now = steadyNowMs();
    const bool wasRunning = stickBench_.phase() == input::StickTestPhase::Running;
    stickBench_.advance(now);
    const bool justEnded = wasRunning && stickBench_.phase() != input::StickTestPhase::Running;
    if (justEnded) {
        model_->bench()->endTest(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    publishStickTest(now);
}

void AppViewModel::publishInputSnapshot(const QVariantMap& snapshot) {
    if (snapshot == inputSnapshot_) { return; }
    inputSnapshot_ = snapshot;
    emit inputSnapshotChanged();
}

void AppViewModel::publishStickTest(std::int64_t nowMs) {
    const QVariantMap next = stickTestRow(stickBench_, nowMs);
    if (next == stickTest_) { return; }
    stickTest_ = next;
    emit stickTestChanged();
}

// ── The controller database and the levels of Diagnostics ──────────────────

namespace {

// The database's strings in the language the app's translator was chosen for, else English.
std::string stringsLocale() {
    std::vector<std::string> languages;
    for (const QString& language : QLocale().uiLanguages()) {
        languages.push_back(language.toStdString());
    }
    return controllerdb::stringsLocaleFor(languages);
}

controllerdb::HostFacts hostFactsOf(const source::MachineIdentity& machine) {
    return controllerdb::HostFacts{machine.model.toStdString(), machine.kernelMajor};
}

// How this copy was installed, as the bundle's `app.flavor` names it.
std::string installFlavor() {
    if (util::runningInFlatpak()) { return "flatpak"; }
    if (qEnvironmentVariableIsSet("APPIMAGE")) { return "appimage"; }
    return "github";
}

// A sysfs endpoint address, or none where the interface has no such endpoint.
std::optional<std::uint8_t> endpointAddressOf(int address) {
    constexpr int kNoEndpoint = -1;
    if (address == kNoEndpoint) { return std::nullopt; }
    return static_cast<std::uint8_t>(address);
}

composer::BundleControllerDb bundleDbOf(const source::controllerdb::ControllerDbStatus& status) {
    composer::BundleControllerDb db;
    db.bundledVersion = status.bundledVersion;
    db.activeVersion = status.activeVersion;
    db.source = status.source == controllerdb::DbSource::Cache ? "cache" : "bundled";
    db.lastCheckAtMs = status.lastCheckAtMs;
    if (status.lastCheckResult.has_value()) {
        db.lastCheckResult = std::string(controllerdb::checkResultToken(*status.lastCheckResult));
    }
    return db;
}

} // namespace

bool AppViewModel::controllerDbChecksEnabled() const {
    return model_->controllerDbPrefs()->checksEnabled();
}

void AppViewModel::setControllerDbChecksEnabled(bool enabled) {
    model_->controllerDbPrefs()->setChecksEnabled(enabled);
}

QVariantMap AppViewModel::controllerDb() const {
    return controllerDbRow(model_->controllerDbStatus().value());
}

void AppViewModel::checkControllerDbNow() { model_->checkControllerDbNow(); }

QString AppViewModel::machineModel() const { return model_->machine().model; }

QString AppViewModel::osVersion() const { return model_->machine().os; }

QVariantMap AppViewModel::controllerRecordFacts(const QString& slotId) const {
    const QString eff = effectiveSlotId(slotId);
    const models::ControllerSlot* slot = slotById(eff);
    RecordCardInputs inputs;
    inputs.identity = model_->attachedIdentity(eff);
    inputs.catalog = model_->controllerCatalog();
    inputs.locale = stringsLocale();
    const bool overBluetooth = slot != nullptr && slot->bluetooth;
    inputs.transport =
        overBluetooth ? controllerdb::Transport::Bluetooth : controllerdb::Transport::Usb;
    inputs.host = hostFactsOf(model_->machine());
    QVariantMap row = controllerRecordRow(inputs);
    row[QStringLiteral("lastWrite")] = writeVerdictRow(model_->lastDirectWrite(eff));
    row[QStringLiteral("lastTest")] =
        testOutcomeRow(model_->padOutcomes()->lastFor(eff.toStdString()));
    return row;
}

QVariantMap AppViewModel::lastTestOutcome(const QString& slotId) const {
    return testOutcomeRow(model_->padOutcomes()->lastFor(effectiveSlotId(slotId).toStdString()));
}

QVariantList AppViewModel::diagnosticsControllers() const {
    QVariantList out;
    for (const models::ControllerSlot& slot : model_->state().slotList) {
        QVariantMap row;
        row[QStringLiteral("slotId")] = slot.id;
        row[QStringLiteral("name")] = slot.name;
        row[QStringLiteral("recordId")] = QString();
        row[QStringLiteral("chip")] = QString();
        const auto identity = model_->attachedIdentity(slot.id);
        if (identity.has_value() && identity->record.has_value()) {
            const controllerdb::ControllerRecord& record = *identity->record;
            const std::string_view chip = controllerdb::verificationChipToken(record.verification);
            row[QStringLiteral("recordId")] = QString::fromStdString(record.id);
            row[QStringLiteral("chip")] =
                QString::fromLatin1(chip.data(), static_cast<qsizetype>(chip.size()));
        }
        row[QStringLiteral("usbDirect")] = slot.usbDirect;
        row[QStringLiteral("bluetooth")] = slot.bluetooth;
        out.append(row);
    }
    return out;
}

namespace {

// The wire's controller type as the satellite's own catalog names it ("dualsense"), or its number
// while no catalog is cached for the host.
std::string controllerTypeName(const std::optional<models::CatalogDto>& catalog, int type) {
    if (catalog.has_value()) {
        for (const auto& known : catalog->controllerTypes) {
            if (known.id == type && !known.slug.isEmpty()) { return known.slug.toStdString(); }
        }
    }
    return std::to_string(type);
}

std::optional<std::string> nonEmpty(const QString& text) {
    if (text.isEmpty()) { return std::nullopt; }
    return text.toStdString();
}

composer::BundleCapabilities
bundleCapabilitiesOf(const models::CapabilitiesDto& caps,
                     const std::optional<models::CatalogDto>& catalog) {
    composer::BundleCapabilities out;
    out.serverVersion = caps.serverVersion.toStdString();
    out.protocol = caps.protocolVersion;
    for (const auto& backend : caps.backends) {
        out.backends.push_back(composer::BundleCapabilitiesBackend{
            backend.id.toStdString(), backend.supported, backend.available, backend.audio});
    }
    if (caps.hasControllerAudioBlock) {
        out.controllerAudio = composer::BundleControllerAudio{
            caps.controllerAudioEnabled, caps.controllerAudioMic, caps.controllerAudioSpeaker,
            caps.controllerAudioHapticAudio};
    }
    if (catalog.has_value()) { out.catalogVersion = catalog->catalogVersion; }
    return out;
}

std::optional<composer::BundleAck> bundleAckOf(const net::SatelliteClient& client) {
    const auto ack = client.latestHeartbeatAck();
    if (!ack.has_value()) { return std::nullopt; }
    return composer::BundleAck{ack->backendAvailable, static_cast<int>(ack->totalActiveControllers),
                               static_cast<int>(ack->epoch), ack->activeBitmap};
}

std::optional<composer::BundleRtt> bundleRttOf(const net::SatelliteClient& client) {
    const reducer::LatencySummary latency = client.latencySummary();
    if (latency.samples <= 0) { return std::nullopt; }
    return composer::BundleRtt{latency.rttP50Ms, latency.rttP99Ms, latency.samples};
}

composer::BundleInputState
bundleInputStateOf(const input::GamepadInputProcessor::DeviceState& state) {
    return composer::BundleInputState{state.wButtons, state.lx, state.ly, state.rx,
                                      state.ry,       state.lt, state.rt, state.extButtons};
}

// The OS's own Bluetooth HID reads every Bluetooth pad here, so the profile is always `hid`; the
// link is sysfs's for a HIDP pad and BlueZ's for one that uhid made, null where neither says.
composer::BundleBluetooth bundleBluetoothOf(const input::SDLGamepadBridge::Device& pad) {
    const input::TransportLayer layer =
        source::readTransportLayer(pad.bluetoothOrigin, pad.hidNode);
    return composer::BundleBluetooth{"hid", std::string(input::transportLayerToken(layer))};
}

// The Direct path's view of the pad's own descriptors, read when the gateway first saw it.
void addDescriptorFacts(composer::BundleHardware& hw, const diagnostics::UsbHardwareFacts& facts) {
    hw.bcdDevice = facts.bcdDevice;
    if (!facts.raw.configuration.empty()) { hw.interfaces = facts.interfaces; }
    hw.descriptorSha256 = diagnostics::rawDescriptorsSha256(facts);
}

// Below 2.3.0 by the version its capabilities reported: it has no diagnostics route, and a 404
// from it would say nothing a 404 from 2.3.0 does not.
bool satelliteIsOlder(const net::WifiConnection& conn) {
    const auto& caps = conn.lastCapabilities();
    return caps.has_value() && diagnostics::isOlderSatellite(caps->serverVersion.toStdString());
}

// A Moonlight binding's emulated-device pick, in the words its picker stores.
std::string moonlightDeviceName(int deviceType) {
    switch (deviceType) {
    case moonproto::kControllerTypeXbox:
        return "xbox";
    case moonproto::kControllerTypePs:
        return "playStation";
    case moonproto::kControllerTypeNintendo:
        return "nintendo";
    default:
        return "auto";
    }
}

struct LaneRow {
    diagnostics::OutputLane lane;
    reducer::FeedbackKind kind;
    composer::BundleLane composer::BundleOutput::* field;
};

constexpr std::array<LaneRow, 5> kLaneRows{{
    {diagnostics::OutputLane::Rumble, reducer::FeedbackKind::Rumble,
     &composer::BundleOutput::rumble},
    {diagnostics::OutputLane::Lightbar, reducer::FeedbackKind::Lightbar,
     &composer::BundleOutput::lightbar},
    {diagnostics::OutputLane::PlayerLeds, reducer::FeedbackKind::PlayerLeds,
     &composer::BundleOutput::playerLeds},
    {diagnostics::OutputLane::TriggerEffects, reducer::FeedbackKind::TriggerEffects,
     &composer::BundleOutput::triggerEffects},
    {diagnostics::OutputLane::MicLed, reducer::FeedbackKind::MicLed,
     &composer::BundleOutput::micLed},
}};

} // namespace

std::optional<composer::BundleOutput>
AppViewModel::bundleOutputOf(const models::ControllerSlot& slot) const {
    const SlotRouter* router = model_->router();
    if (router == nullptr) { return std::nullopt; }
    const reducer::SlotFeedbackInputs feedback = router->feedbackInputs(slot.id);
    composer::BundleOutput output;
    for (const LaneRow& row : kLaneRows) {
        const reducer::FeedbackTarget target = reducer::resolveFeedbackTarget(feedback, row.kind);
        const diagnostics::LaneSample sample = router->laneSample(slot.id, row.lane);
        output.*row.field =
            composer::BundleLane{std::string(diagnostics::feedbackTargetToken(target)), sample};
    }
    const audio::PadAudioRoute route = router->audioRouteForSlot(slot.id);
    const std::string slotId = slot.id.toStdString();
    const auto& engine = model_->speakerEngine();
    if (route.speaker) {
        const bool playing = engine.playingFor(slotId, source::audio::PlayoutLane::Speaker);
        const bool refused =
            engine.playbackRefused(slotId, source::audio::PlayoutLane::Speaker,
                                   route.playbackDeviceName, route.playbackChannels);
        output.speaker = composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
    }
    if (route.haptics) {
        const bool playing = engine.playingFor(slotId, source::audio::PlayoutLane::Haptic);
        const bool refused =
            engine.playbackRefused(slotId, source::audio::PlayoutLane::Haptic,
                                   route.playbackDeviceName, route.playbackChannels);
        output.haptics = composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
    }
    return output;
}

// Every fact here is one the page already shows, or a count the app keeps for it. A pad's device
// path is read only for the Bluetooth link it names.
composer::BundleController
AppViewModel::bundleControllerOf(const models::ControllerSlot& slot) const {
    composer::BundleController c;
    const auto identity = model_->attachedIdentity(slot.id);
    if (identity.has_value() && identity->record.has_value()) {
        c.record = identity->record->id;
        c.verification =
            std::string(controllerdb::verificationToken(identity->record->verification));
        c.expectMismatch = identity->mismatches;
    }
    c.transport = slot.bluetooth ? "bluetooth" : "usb";
    c.path = slot.usbDirect ? "direct" : "sdl";
    c.hardware.vendorId = static_cast<std::uint16_t>(slot.vendorId);
    c.hardware.productId = static_cast<std::uint16_t>(slot.productId);
    const std::optional<source::usb::UsbDeviceInfo> device =
        slot.usbDirect ? model_->directDeviceFor(slot.id) : std::nullopt;
    if (device.has_value()) {
        c.hardware.product = device->product;
        c.hardware.manufacturer = device->manufacturer;
        c.hardware.endpointsRead = device->endpointsRead;
        c.hardware.endpointIn = endpointAddressOf(device->endpointInAddress);
        c.hardware.endpointOut = endpointAddressOf(device->endpointOutAddress);
        addDescriptorFacts(c.hardware, device->hardware);
        c.lastWrite = model_->lastDirectWrite(slot.id);
    } else {
        c.hardware.product = slot.name.toStdString();
    }
    c.outcomes = model_->padOutcomes()->outcomesFor(slot.id.toStdString());

    const std::string deviceId = slot.id.toStdString();
    composer::BundleInput padInput;
    padInput.frames = model_->processor()->inputCounters(deviceId).gamepadEvents;
    padInput.rateHz = slot.liveRates.gamepadHz;
    const auto seen = model_->processor()->inspect(deviceId);
    if (seen.wire.has_value()) { padInput.last = bundleInputStateOf(*seen.wire); }
    c.input = padInput;
    c.output = bundleOutputOf(slot);

    const input::SDLGamepadBridge* bridge = model_->bridge();
    if (slot.bluetooth && bridge != nullptr) {
        for (const auto& pad : bridge->devices()) {
            if (pad.id == slot.id) { c.bluetooth = bundleBluetoothOf(pad); }
        }
    }
    return c;
}

composer::BundleSession AppViewModel::bundleSessionOf(const net::WifiConnection& conn) const {
    const std::optional<models::CatalogDto> catalog = model_->cachedCatalog(conn.id());
    const auto& caps = conn.lastCapabilities();
    composer::BundleSession session;
    for (const auto& report : conn.slotReports()) {
        composer::BundleSessionSlot slot;
        slot.index = report.controllerIndex;
        const auto identity = model_->attachedIdentity(report.slotId);
        if (identity.has_value() && identity->record.has_value()) {
            slot.record = identity->record->id;
        }
        slot.requestedType = controllerTypeName(catalog, report.requestedType);
        if (report.appliedType.has_value()) {
            slot.appliedType = controllerTypeName(catalog, *report.appliedType);
        }
        if (caps.has_value()) { slot.backend = nonEmpty(caps->backendId); }
        slot.result = nonEmpty(report.applyResult);
        slot.touchpadMode = std::string(proto::touchpadModeName(report.touchpadMode));
        session.controllerSlots.push_back(std::move(slot));
    }
    const auto client = conn.client();
    if (client) {
        session.ack = bundleAckOf(*client);
        session.rtt = bundleRttOf(*client);
        session.wire = client->wireCounts();
    }
    return session;
}

composer::BundleHost AppViewModel::bundleSatelliteOf(const composer::ConnectionRow& link) const {
    const QString id = QString::fromStdString(link.id);
    const auto* conn = model_->wifi()->get(id);
    const HostSessionFacts session =
        conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
    composer::BundleHost host;
    host.kind = "satellite";
    host.protocol = session.live ? session.settledProtocol : 0;
    host.link = hostCardRow(link, session).value(QStringLiteral("chip")).toString().toStdString();
    host.mic = session.audio.mic;
    host.speaker = session.audio.speaker;
    host.hapticAudio = session.audio.hapticAudio;
    if (conn != nullptr) {
        host.session = bundleSessionOf(*conn);
        const auto& caps = conn->lastCapabilities();
        if (caps.has_value()) {
            host.capabilities = bundleCapabilitiesOf(*caps, model_->cachedCatalog(id));
        }
    }
    // An older Satellite is never asked; a link not asked otherwise (not live, or no report
    // prepared) has nothing from the host itself.
    if (conn != nullptr && satelliteIsOlder(*conn)) {
        host.snapshotError = diagnostics::SnapshotError::OlderSatellite;
        return host;
    }
    host.snapshotError = diagnostics::SnapshotError::Offline;
    const auto answered = hostSnapshots_.find(link.id);
    if (answered != hostSnapshots_.end()) {
        host.snapshotError = answered->second.error;
        host.hostSnapshot = answered->second.snapshot;
    }
    return host;
}

composer::BundleHost AppViewModel::bundleMoonlightOf(const source::moon::MoonlightRow& row) const {
    composer::BundleHost host;
    host.kind = "moonlight";
    host.link = std::string(moonlight::hostPhaseToken(row.phase));
    host.grantsKnown = false;
    composer::BundleMoonlightInfo info;
    info.appVersion = nonEmpty(model_->moonlight()->serverAppVersion(row.uuid));
    host.version = info.appVersion;
    host.moonlight = info;
    composer::BundleSession session;
    for (const QString& slotId : model_->moonlight()->boundSlots(row.uuid)) {
        composer::BundleSessionSlot slot;
        const auto identity = model_->attachedIdentity(slotId);
        if (identity.has_value() && identity->record.has_value()) {
            slot.record = identity->record->id;
        }
        const auto standing = model_->moonlight()->standingBinding(slotId);
        const int deviceType = standing.has_value() ? standing->controllerType : row.controllerType;
        slot.requestedType = moonlightDeviceName(deviceType);
        session.controllerSlots.push_back(std::move(slot));
    }
    host.session = std::move(session);
    return host;
}

// Nothing that identifies a host (its name, its address, its keys) is written: the labels and
// addresses go in only to be aliased in the log and scrubbed from a host's own snapshot.
// Only the capture of the controller the report names enters the file.
std::optional<diagnostics::Json> AppViewModel::captureFor(const QString& slotId,
                                                          const QString& reportSlotId) const {
    if (reportSlotId.isEmpty() || slotId != reportSlotId) { return std::nullopt; }
    const auto kept = captures_.find(slotId);
    if (kept == captures_.end()) { return std::nullopt; }
    return diagnostics::captureJson(kept->second.hardware, kept->second.reports);
}

composer::BundleFacts
AppViewModel::diagnosticsBundleFacts(std::optional<composer::BundleReport> report,
                                     const QString& reportSlotId) const {
    composer::BundleFacts facts;
    facts.createdAtMs = QDateTime::currentMSecsSinceEpoch();
    facts.report = std::move(report);
    facts.appVersion = DISH_VERSION;
    facts.flavor = installFlavor();
    const source::MachineIdentity& machine = model_->machine();
    facts.model = machine.model.toStdString();
    facts.os = machine.os.toStdString();
    facts.arch = machine.arch.toStdString();
    facts.power = power_;
    facts.thermal = thermal_;
    facts.usbHost = diagnostics::usbHostOf(source::usb::countRootHubs());
    facts.controllerDb = bundleDbOf(model_->controllerDbStatus().value());

    for (const models::ControllerSlot& slot : model_->state().slotList) {
        composer::BundleController c = bundleControllerOf(slot);
        c.capture = captureFor(slot.id, reportSlotId);
        facts.controllers.push_back(std::move(c));
    }
    for (const auto& link : model_->connections()->connections().value()) {
        facts.hosts.push_back(bundleSatelliteOf(link));
        facts.hostLabels.push_back(link.label);
        facts.hostAddresses.push_back(link.ip);
    }
    for (const auto& row : model_->moonlight()->rows()) {
        if (!row.paired) { continue; }
        facts.hosts.push_back(bundleMoonlightOf(row));
        facts.hostLabels.push_back(row.name.toStdString());
        facts.hostAddresses.push_back(row.address.toStdString());
    }
    for (const QVariant& row : diagnosticsLogRows(model_->diagnosticsLog().value())) {
        facts.log.push_back(bundleLogEventOf(row.toMap()));
    }
    return facts;
}

// Named for the person's local time, the way they will look for it in the folder.
QString AppViewModel::writeDiagnosticsBundle(const composer::BundleFacts& facts) {
    const std::string bundle = composer::buildDiagnosticsBundle(facts);
    const QDateTime now = QDateTime::currentDateTime();
    const diagnostics::CivilTime local{now.date().year(), now.date().month(),  now.date().day(),
                                       now.time().hour(), now.time().minute(), now.time().second()};
    const QString name = QString::fromStdString(diagnostics::bundleFileName(local));
    return source::saveDiagnosticsFile(source::diagnosticsFolder(), name,
                                       QByteArray::fromStdString(bundle));
}

QString AppViewModel::saveDiagnostics() {
    const QString path = writeDiagnosticsBundle(diagnosticsBundleFacts(std::nullopt));
    if (!path.isEmpty()) { model_->diagnosticsHandoff()->reveal(path); }
    return path;
}

// ── Capture this controller ─────────────────────────────────────────────────

namespace {

std::string_view captureStateToken(const std::optional<diagnostics::CaptureProgress>& progress) {
    if (!progress.has_value()) { return "idle"; }
    switch (*progress) {
    case diagnostics::CaptureProgress::Capturing:
        return "capturing";
    case diagnostics::CaptureProgress::Captured:
        return "captured";
    case diagnostics::CaptureProgress::Failed:
        return "failed";
    }
    return "idle";
}

} // namespace

bool AppViewModel::captureController(const QString& slotId) {
    const bool running = captureProgress_ == diagnostics::CaptureProgress::Capturing;
    if (running || !model_->armDirectCapture(slotId)) { return false; }
    captureSlotId_ = slotId;
    capturePolls_ = 0;
    captureProgress_ = diagnostics::CaptureProgress::Capturing;
    captureTimer_->start();
    emit controllerCaptureChanged();
    return true;
}

QVariantMap AppViewModel::controllerCapture() const {
    const std::string_view state = captureStateToken(captureProgress_);
    QVariantMap row;
    row[QStringLiteral("slotId")] = captureSlotId_;
    row[QStringLiteral("state")] =
        QString::fromLatin1(state.data(), static_cast<qsizetype>(state.size()));
    return row;
}

// Twenty polls a tenth of a second apart, as dish-android's capturer waits: a pad that streams
// fills its twenty slots well inside that, and one that reports only on change has sent what it
// will at rest.
void AppViewModel::onCaptureTick() {
    ++capturePolls_;
    const std::size_t kept = model_->directCapturedReports(captureSlotId_).size();
    const bool live = model_->directDeviceFor(captureSlotId_).has_value();
    const diagnostics::CaptureProgress progress =
        diagnostics::captureProgress(kept, capturePolls_, kCapturePolls, live);
    if (progress == diagnostics::CaptureProgress::Capturing) { return; }
    finishCapture(progress);
}

void AppViewModel::finishCapture(diagnostics::CaptureProgress progress) {
    captureTimer_->stop();
    captureProgress_ = progress;
    const std::optional<source::usb::UsbDeviceInfo> device =
        model_->directDeviceFor(captureSlotId_);
    if (progress == diagnostics::CaptureProgress::Captured && device.has_value()) {
        captures_[captureSlotId_] =
            StoredCapture{device->hardware,
                          diagnostics::restReportsOf(model_->directCapturedReports(captureSlotId_),
                                                     diagnostics::captureClockMs(),
                                                     QDateTime::currentMSecsSinceEpoch())};
    } else {
        captures_.erase(captureSlotId_);
        captureProgress_ = diagnostics::CaptureProgress::Failed;
    }
    emit controllerCaptureChanged();
}

// ── Report a problem ────────────────────────────────────────────────────────

void AppViewModel::prepareReport() {
    const int generation = ++reportGeneration_;
    power_ = source::readPowerFacts();
    thermal_ = source::readThermalState();
    if (reportReady_) {
        reportReady_ = false;
        emit reportReadyChanged();
    }
    std::vector<std::string> live;
    for (const auto& link : model_->connections()->connections().value()) {
        const auto* conn = model_->wifi()->get(QString::fromStdString(link.id));
        const bool askable = conn != nullptr && conn->client() && !satelliteIsOlder(*conn);
        if (askable) { live.push_back(link.id); }
    }
    snapshotCollector_->collect(live, [this, generation](composer::HostSnapshots snapshots) {
        onHostSnapshots(generation, std::move(snapshots));
    });
}

void AppViewModel::onHostSnapshots(int generation, composer::HostSnapshots snapshots) {
    if (generation != reportGeneration_) { return; }
    hostSnapshots_ = std::move(snapshots);
    reportReady_ = true;
    emit reportReadyChanged();
}

std::optional<composer::BundleReport>
AppViewModel::reportOf(const QString& category, const QString& text, const QString& slotId) const {
    const auto known = diagnostics::reportCategoryFromToken(category.toStdString());
    const diagnostics::ReportCategory picked = known.value_or(diagnostics::ReportCategory::Other);
    composer::BundleReport report;
    report.category = std::string(diagnostics::reportCategoryToken(picked));
    report.text = text.trimmed().toStdString();
    const QString eff = slotId.isEmpty() ? QString() : effectiveSlotId(slotId);
    const models::ControllerSlot* slot = eff.isEmpty() ? nullptr : slotById(eff);
    if (slot != nullptr) {
        const auto identity = model_->attachedIdentity(slot->id);
        const std::optional<std::string> record =
            identity.has_value() && identity->record.has_value()
                ? std::optional<std::string>(identity->record->id)
                : std::nullopt;
        report.controller = diagnostics::reportControllerOf(record, slot->name.toStdString());
    }
    return report;
}

QString AppViewModel::reportPreview(const QString& category, const QString& text,
                                    const QString& slotId) const {
    const std::string bundle = composer::buildDiagnosticsBundle(
        diagnosticsBundleFacts(reportOf(category, text, slotId), slotId));
    return QString::fromStdString(bundle);
}

bool AppViewModel::sendReport(const QString& category, const QString& categoryWords,
                              const QString& text, const QString& slotId, const QString& summary) {
    const QString path =
        writeDiagnosticsBundle(diagnosticsBundleFacts(reportOf(category, text, slotId), slotId));
    if (path.isEmpty()) { return false; }
    source::DiagnosticsMail mail;
    mail.to = QString::fromLatin1(diagnostics::kSupportAddress.data(),
                                  static_cast<qsizetype>(diagnostics::kSupportAddress.size()));
    mail.subject = QString::fromStdString(diagnostics::reportSubject(
        categoryWords.toStdString(), DISH_VERSION, model_->machine().model.toStdString()));
    mail.body = QString::fromStdString(
        diagnostics::reportMailBody(text.toStdString(), summary.toStdString()));
    mail.attachmentPath = path;
    return model_->diagnosticsHandoff()->send(mail);
}

QVariantList AppViewModel::playCards() const { return playUiController_.playCards(); }

QVariantList AppViewModel::activeCastSessions() const {
    return playUiController_.activeCastSessions();
}

bool AppViewModel::playSurfaceOpen() const {
    return model_->multiStream() != nullptr && model_->multiStream()->playSurfaceOpen();
}

bool AppViewModel::hasActiveScreenOrSound() const {
    return model_->multiStream() != nullptr && model_->multiStream()->hasActiveScreenOrSound();
}

bool AppViewModel::togglePlayPointerLock(QObject* windowObj) {
    if (pointerLock_.isLocked()) {
        pointerLock_.release();
        return false;
    }
    auto* window = qobject_cast<QWindow*>(windowObj);
    if (window == nullptr) { return false; }
    return pointerLock_.acquire(window);
}

void AppViewModel::releasePlayPointerLock() { pointerLock_.release(); }

void AppViewModel::setPlayWindowIdleInhibit(QObject* windowObj, bool inhibit) {
    source::screen::setPlaySurfaceIdleInhibit(qobject_cast<QWindow*>(windowObj), inhibit);
}

bool AppViewModel::supportsMultiStream(const QString& connectionId) const {
    return model_->multiStream() != nullptr &&
           model_->multiStream()->supportsMultiStream(connectionId);
}

void AppViewModel::refreshMultiStreamState(const QString& connectionId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->refreshMultiStreamState(connectionId);
    }
}

QVariantMap AppViewModel::multiStreamStateFor(const QString& connectionId) const {
    return playUiController_.multiStreamStateFor(connectionId);
}

void AppViewModel::joinExistingStream(const QString& connectionId, const QString& streamId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->joinExistingStream(connectionId, streamId);
    }
}

void AppViewModel::createVirtualStream(const QString& connectionId, const QString& appId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->createVirtualStream(connectionId, appId);
    }
}

void AppViewModel::createStreamOnPhysicalDisplay(const QString& connectionId,
                                                 const QString& displayId, const QString& appId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->createStreamOnPhysicalDisplay(connectionId, displayId, appId);
    }
}

void AppViewModel::takeOverStream(const QString& connectionId, const QString& streamId,
                                  const QString& appId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->takeOverStream(connectionId, streamId, appId);
    }
}

void AppViewModel::leaveMultiStream(const QString& connectionId, bool stopApp) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->leaveMultiStream(connectionId, stopApp);
    }
}

void AppViewModel::setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                                        const QString& targetDeviceId, const QString& policy) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->setStreamInputPolicy(connectionId, streamId, targetDeviceId, policy);
    }
}

void AppViewModel::setRosterPanicMute(const QString& connectionId, bool muted) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->setRosterPanicMute(connectionId, muted);
    }
}

void AppViewModel::setCastOverlay(const QString& connectionId, const QString& mode) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->setCastOverlay(connectionId, mode);
    }
}

QString AppViewModel::castOverlayModeFor(const QString& connectionId) const {
    return model_->multiStream() != nullptr
               ? model_->multiStream()->castOverlayModeFor(connectionId)
               : QStringLiteral("intro");
}

QString AppViewModel::playSurfaceConnectionId() const {
    return model_->multiStream() != nullptr ? model_->multiStream()->playSurfaceConnectionId()
                                            : QString();
}

QString AppViewModel::playSurfaceTitle() const { return playUiController_.playSurfaceTitle(); }

QString AppViewModel::playSurfaceStatus() const { return playUiController_.playSurfaceStatus(); }

QString AppViewModel::playSurfaceStats() const { return playUiController_.playSurfaceStats(); }

QVariantMap AppViewModel::playWindowState() const { return playUiController_.playWindowState(); }

QVariantMap AppViewModel::playTelemetryState() const {
    return playUiController_.playTelemetryState();
}

bool AppViewModel::playTelemetryHudEnabled() const { return uiPrefs_.playTelemetryHudEnabled(); }

void AppViewModel::setPlayTelemetryHudEnabled(bool enabled) {
    setPlayTelemetryHudMode(enabled ? QStringLiteral("full") : QStringLiteral("off"));
}

void AppViewModel::setPlayTelemetryHudMode(const QString& mode) {
    const QString prevMode = uiPrefs_.playTelemetryHudMode();
    const bool prevEnabled = uiPrefs_.playTelemetryHudEnabled();
    uiPrefs_.setPlayTelemetryHudMode(mode);
    if (uiPrefs_.playTelemetryHudMode() != prevMode) { emit playTelemetryHudModeChanged(); }
    if (uiPrefs_.playTelemetryHudEnabled() != prevEnabled) {
        emit playTelemetryHudEnabledChanged();
    }
}

namespace {

reducer::HandheldVerdict evaluateHandheldForModel(const dish::AppModel* model, bool cliHandheld,
                                                  const QString& layoutPrefToken) {
    bool hasBuiltIn = false;
    if (model != nullptr) {
        for (const auto& s : model->state().slotList) {
            if (s.hostBuiltIn) {
                hasBuiltIn = true;
                break;
            }
        }
    }
    int primaryHeight = 0;
    if (const QScreen* scr = QGuiApplication::primaryScreen(); scr != nullptr) {
        primaryHeight = scr->size().height();
    }
    const auto envSignals =
        reducer::probeProcessHandheldSignals(cliHandheld, hasBuiltIn, primaryHeight);
    return reducer::evaluateHandheldMode(
        reducer::parseUiLayoutPreference(layoutPrefToken.toStdString()), envSignals);
}

} // namespace

bool AppViewModel::handheldMode() const {
    return evaluateHandheldForModel(model_, cliHandheldMode_, uiPrefs_.layoutMode()).handheldMode;
}

bool AppViewModel::insideGamescope() const {
    return evaluateHandheldForModel(model_, cliHandheldMode_, uiPrefs_.layoutMode())
        .insideGamescope;
}

bool AppViewModel::singleWindowPlay() const {
    return evaluateHandheldForModel(model_, cliHandheldMode_, uiPrefs_.layoutMode())
        .singleWindowPlay;
}

void AppViewModel::setLayoutMode(const QString& mode) {
    if (uiPrefs_.layoutMode() == mode) { return; }
    uiPrefs_.setLayoutMode(mode);
    model_->wifi()->setHandheldFormFactor(handheldMode());
    syncGamepadOwnership();
    emit handheldModeChanged();
}

void AppViewModel::setCliHandheldMode(bool cliHandheld) {
    if (cliHandheldMode_ == cliHandheld) { return; }
    cliHandheldMode_ = cliHandheld;
    model_->wifi()->setHandheldFormFactor(handheldMode());
    syncGamepadOwnership();
    emit handheldModeChanged();
}

QString AppViewModel::activeGamepadFamily() const {
    if (const auto* nav = model_->gamepadNav(); nav != nullptr) { return nav->activeFamilyToken(); }
    return QStringLiteral("xbox");
}

bool AppViewModel::steamInstalledLocally() const {
    return source::system::isSteamInstalledLocally();
}

QVariantMap AppViewModel::installSteamShortcut() {
    const auto res = source::system::installDishSteamShortcut();
    QVariantMap out;
    out.insert(QStringLiteral("ok"), res.ok);
    out.insert(QStringLiteral("alreadyPresent"), res.alreadyPresent);
    out.insert(QStringLiteral("profilesUpdated"), res.profilesUpdated);
    out.insert(QStringLiteral("detail"), res.detail);
    out.insert(QStringLiteral("sandboxRequired"),
               res.error == source::system::SteamShortcutError::SandboxPermissionRequired);
    return out;
}

void AppViewModel::setPlayOverlayOpen(bool open) {
    if (open) {
        playUiController_.summonOverlay();
    } else if (playUiController_.chromeInteractive()) {
        playUiController_.dismissAll(/*focusVideo=*/false);
    }
    syncGamepadOwnership();
}

void AppViewModel::setPlayChromeInteractive(bool interactive) {
    if (auto* nav = model_->gamepadNav()) { nav->setPlayChromeInteractive(interactive); }
    syncGamepadOwnership();
}

void AppViewModel::setMainWindowFocused(bool focused) {
    if (mainWindowFocused_ == focused) { return; }
    mainWindowFocused_ = focused;
    syncGamepadOwnership();
}

void AppViewModel::syncGamepadOwnership() {
    if (model_ == nullptr || model_->multiStream() == nullptr) { return; }
    reducer::GamepadOwnershipInputs in;
    in.handheldMode = handheldMode();
    in.mainWindowFocused = mainWindowFocused_;
    in.playSurfaceOpen = model_->multiStream()->playSurfaceOpen();
    in.playChromeInteractive = playUiController_.chromeInteractive();
    in.playDesktopInputMode =
        model_->multiStream()->input().playInputMode() == QLatin1String("desktop");
    in.hasLiveSatelliteBinding = streamingSlotCount_ > 0;
    in.onInputDiagnosticsOrRemap = !inspectedSlotId_.isEmpty() || !capturingSlotId_.isEmpty();
    model_->multiStream()->input().applyOwnership(in);
}

namespace {

QVariantMap streamSettingsToVariantMap(const dish::screen::StreamQuickSettings& s) {
    QVariantMap m;
    m.insert(QStringLiteral("resolution"),
             QString::fromLatin1(dish::screen::resolutionPresetWireToken(s.resolution).data()));
    m.insert(QStringLiteral("maxWidth"), s.maxWidth);
    m.insert(QStringLiteral("maxHeight"), s.maxHeight);
    m.insert(QStringLiteral("maxFps"), s.maxFps);
    m.insert(QStringLiteral("maxBitrateKbps"), s.maxBitrateKbps);
    m.insert(QStringLiteral("hdr"),
             QString::fromLatin1(dish::screen::hdrPreferenceWireToken(s.hdr).data()));
    m.insert(QStringLiteral("pacing"),
             QString::fromLatin1(dish::screen::pacingModeWireToken(s.pacing).data()));
    m.insert(QStringLiteral("codec"),
             QString::fromLatin1(dish::screen::codecPreferenceWireToken(s.codec).data()));
    m.insert(QStringLiteral("chroma"),
             QString::fromLatin1(dish::screen::chromaWireToken(s.chroma).data()));
    m.insert(QStringLiteral("audioChannels"), s.audioChannels);
    m.insert(QStringLiteral("soundStrategy"),
             QString::fromLatin1(dish::screen::soundStrategyWireToken(s.soundStrategy).data()));
    m.insert(QStringLiteral("displayStrategy"),
             QString::fromLatin1(dish::screen::displayStrategyWireToken(s.displayStrategy).data()));
    m.insert(QStringLiteral("sessionMode"),
             QString::fromLatin1(dish::screen::sessionModeWireToken(s.sessionMode).data()));
    m.insert(QStringLiteral("isAuto"), s.isDefaultAuto());
    return m;
}

QVariantMap provenanceToVariantMap(const dish::screen::StreamFieldProvenance& p) {
    QVariantMap m;
    m.insert(QStringLiteral("resolution"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.resolution).data()));
    m.insert(QStringLiteral("maxFps"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.maxFps).data()));
    m.insert(QStringLiteral("hdr"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.hdr).data()));
    m.insert(QStringLiteral("maxBitrateKbps"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.maxBitrateKbps).data()));
    m.insert(QStringLiteral("pacing"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.pacing).data()));
    m.insert(QStringLiteral("codec"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.codec).data()));
    m.insert(QStringLiteral("chroma"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.chroma).data()));
    m.insert(QStringLiteral("audioChannels"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.audioChannels).data()));
    m.insert(QStringLiteral("soundStrategy"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.soundStrategy).data()));
    m.insert(QStringLiteral("displayStrategy"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.displayStrategy).data()));
    m.insert(QStringLiteral("sessionMode"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.sessionMode).data()));
    return m;
}

QVariantMap overrideCustomFieldsMap(const std::optional<dish::screen::StreamSettingsOverride>& ov) {
    QVariantMap m;
    const bool has = ov.has_value();
    m.insert(QStringLiteral("resolution"), has && ov->hasResolutionOverride());
    m.insert(QStringLiteral("maxFps"), has && ov->maxFps.has_value());
    m.insert(QStringLiteral("hdr"), has && ov->hdr.has_value());
    m.insert(QStringLiteral("maxBitrateKbps"), has && ov->maxBitrateKbps.has_value());
    m.insert(QStringLiteral("pacing"), has && ov->pacing.has_value());
    m.insert(QStringLiteral("codec"), has && ov->codec.has_value());
    m.insert(QStringLiteral("chroma"), has && ov->chroma.has_value());
    m.insert(QStringLiteral("audioChannels"), has && ov->audioChannels.has_value());
    m.insert(QStringLiteral("soundStrategy"), has && ov->soundStrategy.has_value());
    m.insert(QStringLiteral("displayStrategy"), has && ov->displayStrategy.has_value());
    m.insert(QStringLiteral("sessionMode"), has && ov->sessionMode.has_value());
    return m;
}

bool isInheritSentinel(const QVariant& val) {
    return !val.isValid() || val.isNull() ||
           (val.typeId() == QMetaType::QString && val.toString() == QLatin1String("__inherit__"));
}

void applyMapToGlobalSettings(dish::screen::StreamQuickSettings& s, const QVariantMap& map) {
    if (map.contains(QStringLiteral("resolution"))) {
        s.resolution = dish::screen::parseResolutionPreset(
            map.value(QStringLiteral("resolution")).toString().toStdString());
        s.syncDimensionsFromPreset();
    }
    if (map.contains(QStringLiteral("maxWidth")) || map.contains(QStringLiteral("maxHeight"))) {
        if (map.contains(QStringLiteral("maxWidth"))) {
            s.maxWidth = map.value(QStringLiteral("maxWidth")).toInt();
        }
        if (map.contains(QStringLiteral("maxHeight"))) {
            s.maxHeight = map.value(QStringLiteral("maxHeight")).toInt();
        }
        if (!map.contains(QStringLiteral("resolution"))) {
            s.resolution = dish::screen::resolutionPresetFromDimensions(s.maxWidth, s.maxHeight);
        }
    }
    if (map.contains(QStringLiteral("maxFps"))) {
        s.maxFps = map.value(QStringLiteral("maxFps")).toInt();
    }
    if (map.contains(QStringLiteral("maxBitrateKbps"))) {
        s.maxBitrateKbps = map.value(QStringLiteral("maxBitrateKbps")).toInt();
    }
    if (map.contains(QStringLiteral("hdr"))) {
        s.hdr = dish::screen::parseHdrPreference(
            map.value(QStringLiteral("hdr")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("pacing"))) {
        s.pacing = dish::screen::parsePacingMode(
            map.value(QStringLiteral("pacing")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("codec"))) {
        s.codec = dish::screen::parseCodecPreference(
            map.value(QStringLiteral("codec")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("chroma"))) {
        s.chroma = dish::screen::parseChromaSubsampling(
            map.value(QStringLiteral("chroma")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("audioChannels"))) {
        s.audioChannels = map.value(QStringLiteral("audioChannels")).toInt();
    }
    if (map.contains(QStringLiteral("soundStrategy"))) {
        s.soundStrategy = dish::screen::parseSoundStrategy(
            map.value(QStringLiteral("soundStrategy")).toString().toStdString());
    }
    // Host virtual/physical display strategy and game/desktop input mode.
    if (map.contains(QStringLiteral("displayStrategy"))) {
        s.displayStrategy = dish::screen::parseDisplayStrategy(
            map.value(QStringLiteral("displayStrategy")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("sessionMode"))) {
        s.sessionMode = dish::screen::parseSessionModePreference(
            map.value(QStringLiteral("sessionMode")).toString().toStdString());
    }
    s.clamp();
}

// Applies a partial QML patch map onto a sparse StreamSettingsOverride.
// Keys carrying the inherit sentinel clear the override so the field falls back
// to its parent tier; present concrete values parse and clamp into the override.
dish::screen::StreamSettingsOverride applyPatchToOverride(dish::screen::StreamSettingsOverride ov,
                                                          const QVariantMap& map) {
    // Video geometry knobs: resolution preset and explicit maxWidth/maxHeight.
    if (map.contains(QStringLiteral("resolution"))) {
        const QVariant v = map.value(QStringLiteral("resolution"));
        if (isInheritSentinel(v)) {
            ov.resolution.reset();
            ov.maxWidth.reset();
            ov.maxHeight.reset();
        } else {
            ov.resolution = dish::screen::parseResolutionPreset(v.toString().toStdString());
            if (*ov.resolution == dish::screen::ResolutionPreset::Auto ||
                *ov.resolution == dish::screen::ResolutionPreset::Native) {
                ov.maxWidth = 0;
                ov.maxHeight = 0;
            }
        }
    }
    if (map.contains(QStringLiteral("maxWidth")) || map.contains(QStringLiteral("maxHeight"))) {
        const QVariant vw = map.value(QStringLiteral("maxWidth"));
        const QVariant vh = map.value(QStringLiteral("maxHeight"));
        if (isInheritSentinel(vw) && isInheritSentinel(vh)) {
            ov.resolution.reset();
            ov.maxWidth.reset();
            ov.maxHeight.reset();
        } else {
            const int w = vw.toInt();
            const int h = vh.toInt();
            ov.maxWidth = w;
            ov.maxHeight = h;
            if (!map.contains(QStringLiteral("resolution"))) {
                ov.resolution = dish::screen::resolutionPresetFromDimensions(w, h);
            }
        }
    }
    // Timing, dynamic range, and transport bitrate/pacing knobs.
    if (map.contains(QStringLiteral("maxFps"))) {
        const QVariant v = map.value(QStringLiteral("maxFps"));
        if (isInheritSentinel(v)) {
            ov.maxFps.reset();
        } else {
            ov.maxFps = v.toInt();
        }
    }
    if (map.contains(QStringLiteral("hdr"))) {
        const QVariant v = map.value(QStringLiteral("hdr"));
        if (isInheritSentinel(v)) {
            ov.hdr.reset();
        } else {
            ov.hdr = dish::screen::parseHdrPreference(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("maxBitrateKbps"))) {
        const QVariant v = map.value(QStringLiteral("maxBitrateKbps"));
        if (isInheritSentinel(v)) {
            ov.maxBitrateKbps.reset();
        } else {
            ov.maxBitrateKbps = v.toInt();
        }
    }
    if (map.contains(QStringLiteral("pacing"))) {
        const QVariant v = map.value(QStringLiteral("pacing"));
        if (isInheritSentinel(v)) {
            ov.pacing.reset();
        } else {
            ov.pacing = dish::screen::parsePacingMode(v.toString().toStdString());
        }
    }
    // Codec, chroma subsampling, audio channels, and host session knobs.
    if (map.contains(QStringLiteral("codec"))) {
        const QVariant v = map.value(QStringLiteral("codec"));
        if (isInheritSentinel(v)) {
            ov.codec.reset();
        } else {
            ov.codec = dish::screen::parseCodecPreference(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("chroma"))) {
        const QVariant v = map.value(QStringLiteral("chroma"));
        if (isInheritSentinel(v)) {
            ov.chroma.reset();
        } else {
            ov.chroma = dish::screen::parseChromaSubsampling(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("audioChannels"))) {
        const QVariant v = map.value(QStringLiteral("audioChannels"));
        if (isInheritSentinel(v)) {
            ov.audioChannels.reset();
        } else {
            ov.audioChannels = v.toInt();
        }
    }
    if (map.contains(QStringLiteral("soundStrategy"))) {
        const QVariant v = map.value(QStringLiteral("soundStrategy"));
        if (isInheritSentinel(v)) {
            ov.soundStrategy.reset();
        } else {
            ov.soundStrategy = dish::screen::parseSoundStrategy(v.toString().toStdString());
        }
    }
    // Host virtual/physical display strategy and game/desktop input mode.
    if (map.contains(QStringLiteral("displayStrategy"))) {
        const QVariant v = map.value(QStringLiteral("displayStrategy"));
        if (isInheritSentinel(v)) {
            ov.displayStrategy.reset();
        } else {
            ov.displayStrategy = dish::screen::parseDisplayStrategy(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("sessionMode"))) {
        const QVariant v = map.value(QStringLiteral("sessionMode"));
        if (isInheritSentinel(v)) {
            ov.sessionMode.reset();
        } else {
            ov.sessionMode = dish::screen::parseSessionModePreference(v.toString().toStdString());
        }
    }
    ov.clamp();
    return ov;
}

QVariantMap allowedStreamOptionsMap(const dish::screen::DisplayProbeSnapshot& display,
                                    const QVariantMap& hostCaps,
                                    dish::screen::DisplayStrategyPreference strategy) {
    dish::screen::HostStreamCapabilitySummary host{};
    host.known = hostCaps.value(QStringLiteral("known"), false).toBool();
    if (host.known) {
        host.hdr10Supported = hostCaps.value(QStringLiteral("hdr10Supported"), true).toBool();
        host.chroma444 = hostCaps.value(QStringLiteral("chroma444"), false).toBool();
        host.pyrowave = hostCaps.value(QStringLiteral("pyrowave"), false).toBool();
        host.virtualDisplayMaxWidth =
            hostCaps.value(QStringLiteral("virtualDisplayMaxWidth"), 0).toInt();
        host.virtualDisplayMaxHeight =
            hostCaps.value(QStringLiteral("virtualDisplayMaxHeight"), 0).toInt();
        host.virtualDisplayMaxRefreshHz =
            hostCaps.value(QStringLiteral("virtualDisplayMaxRefreshHz"), 0).toInt();
        host.physicalMaxRefreshHz =
            hostCaps.value(QStringLiteral("physicalMaxRefreshHz"), 0).toInt();
        host.maxEncoderWidth = hostCaps.value(QStringLiteral("maxEncoderWidth"), 0).toInt();
        host.maxEncoderHeight = hostCaps.value(QStringLiteral("maxEncoderHeight"), 0).toInt();
        const QStringList codecs = hostCaps.value(QStringLiteral("codecs")).toStringList();
        if (!codecs.isEmpty()) {
            host.hasCodecList = true;
            host.codecAv1 = codecs.contains(QStringLiteral("av1"));
            host.codecHevc = codecs.contains(QStringLiteral("hevc"));
            host.codecH264 = codecs.contains(QStringLiteral("h264"));
        }
        const QStringList pacingModes =
            hostCaps.value(QStringLiteral("pacingModes")).toStringList();
        if (!pacingModes.isEmpty()) {
            host.hasPacingList = true;
            host.pacingLowestLatency = pacingModes.contains(QStringLiteral("lowest_latency"));
            host.pacingBalanced = pacingModes.contains(QStringLiteral("balanced"));
            host.pacingSmooth = pacingModes.contains(QStringLiteral("smooth"));
        }
    }

    const auto support =
        dish::screen::computeStreamOptionSupport(display, host, strategy, /*clientPyrowave=*/false);

    QVariantMap resolution;
    resolution.insert(QStringLiteral("auto"), true);
    resolution.insert(QStringLiteral("720p"), support.resolution720p);
    resolution.insert(QStringLiteral("1080p"), support.resolution1080p);
    resolution.insert(QStringLiteral("1440p"), support.resolution1440p);
    resolution.insert(QStringLiteral("4k"), support.resolution4k);
    resolution.insert(QStringLiteral("native"), true);

    QVariantMap refresh;
    for (const int fps : dish::screen::kRefreshRateChoicesHz) {
        refresh.insert(QString::number(fps), support.refreshAllowed(fps));
    }

    QVariantMap hdr;
    hdr.insert(QStringLiteral("auto"), true);
    hdr.insert(QStringLiteral("hdr10"), support.hdrOn);
    hdr.insert(QStringLiteral("sdr"), true);
    hdr.insert(QStringLiteral("on"), support.hdrOn);
    hdr.insert(QStringLiteral("off"), true);

    QVariantMap pacing;
    pacing.insert(QStringLiteral("lowest_latency"), support.pacingLowestLatency);
    pacing.insert(QStringLiteral("balanced"), support.pacingBalanced);
    pacing.insert(QStringLiteral("smooth"), support.pacingSmooth);

    QVariantMap codec;
    codec.insert(QStringLiteral("auto"), true);
    codec.insert(QStringLiteral("av1"), support.codecAv1);
    codec.insert(QStringLiteral("hevc"), support.codecHevc);
    codec.insert(QStringLiteral("h264"), support.codecH264);
    codec.insert(QStringLiteral("pyrowave"), support.codecPyrowave);

    QVariantMap chroma;
    chroma.insert(QStringLiteral("420"), true);
    chroma.insert(QStringLiteral("444"), support.chroma444);

    QVariantMap out;
    out.insert(QStringLiteral("resolution"), resolution);
    out.insert(QStringLiteral("refresh"), refresh);
    out.insert(QStringLiteral("hdr"), hdr);
    out.insert(QStringLiteral("pacing"), pacing);
    out.insert(QStringLiteral("codec"), codec);
    out.insert(QStringLiteral("chroma"), chroma);
    return out;
}

void attachResolvedBitrateMeta(QVariantMap& m, const dish::screen::ResolvedStreamSettings& r) {
    m.insert(QStringLiteral("resolvedWidth"), r.resolvedWidth);
    m.insert(QStringLiteral("resolvedHeight"), r.resolvedHeight);
    m.insert(QStringLiteral("resolvedFps"), r.resolvedFps);
    m.insert(QStringLiteral("autoBitrateStartMbps"), r.resolvedSatelliteAutoBitrate.startMbps);
    m.insert(QStringLiteral("autoBitrateCeilingMbps"), r.resolvedSatelliteAutoBitrate.ceilingMbps);
}

} // namespace

QString AppViewModel::resolvedAutoDisplaySummary() const {
    return playUiController_.resolvedAutoDisplaySummary();
}

QVariantMap AppViewModel::displayCapabilities() const {
    const dish::screen::DisplayProbeSnapshot d =
        model_->multiStream() != nullptr ? model_->multiStream()->settings().currentDisplayProbe()
                                         : dish::screen::DisplayProbeSnapshot{};
    QVariantMap m;
    m.insert(QStringLiteral("width"), d.width);
    m.insert(QStringLiteral("height"), d.height);
    m.insert(QStringLiteral("refreshHz"), d.refreshHz);
    m.insert(QStringLiteral("hdr10"), d.hdr10);
    m.insert(QStringLiteral("maxLuminanceNits"), d.maxLuminanceNits);
    m.insert(QStringLiteral("chroma444Supported"), d.chroma444Supported);
    m.insert(QStringLiteral("av1Supported"), d.av1Supported);
    m.insert(QStringLiteral("hevcSupported"), d.hevcSupported);
    m.insert(QStringLiteral("pyrowaveSupported"), false);
    m.insert(QStringLiteral("hdr10DecodeSupported"), d.hdr10DecodeSupported);
    m.insert(QStringLiteral("maxAudioChannels"), d.maxAudioChannels);
    m.insert(QStringLiteral("summary"), resolvedAutoDisplaySummary());
    return m;
}

QVariantMap AppViewModel::globalStreamSettings() const {
    const auto display = model_->multiStream() != nullptr
                             ? model_->multiStream()->settings().currentDisplayProbe()
                             : dish::screen::DisplayProbeSnapshot{};
    const auto resolved =
        dish::screen::resolveStreamSettings(display, model_->quickSettingsStore()->global());
    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"), false);
    return m;
}

QVariantMap AppViewModel::liveStreamSettings() const {
    if (model_->multiStream() == nullptr) { return globalStreamSettings(); }
    const QVariantMap ws = playUiController_.playWindowState();
    const QString pcId = ws.value(QStringLiteral("pcId")).toString();
    const QString appId = ws.value(QStringLiteral("appId")).toString();
    auto& settings = model_->multiStream()->settings();
    const auto resolved = settings.resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/true);
    const auto inherited = settings.resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/false);
    const auto liveOv = settings.liveSessionOverride();

    const bool hasLiveVideoOv =
        liveOv.has_value() &&
        (liveOv->hasResolutionOverride() || liveOv->maxFps.has_value() || liveOv->hdr.has_value() ||
         liveOv->maxBitrateKbps.has_value() || liveOv->pacing.has_value() ||
         liveOv->codec.has_value() || liveOv->chroma.has_value() ||
         liveOv->displayStrategy.has_value() || liveOv->sessionMode.has_value());
    const bool hasLiveAudioOv = liveOv.has_value() && (liveOv->audioChannels.has_value() ||
                                                       liveOv->soundStrategy.has_value());

    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"), ws.value(QStringLiteral("isMoonlight")).toBool());
    m.insert(QStringLiteral("sources"), provenanceToVariantMap(resolved.source));
    m.insert(QStringLiteral("inherited"), streamSettingsToVariantMap(inherited.effective));
    m.insert(QStringLiteral("customFields"), overrideCustomFieldsMap(liveOv));
    m.insert(QStringLiteral("hasLiveOverrides"), liveOv.has_value() && !liveOv->isEmpty());
    m.insert(QStringLiteral("hasLiveVideoOverrides"), hasLiveVideoOv);
    m.insert(QStringLiteral("hasLiveAudioOverrides"), hasLiveAudioOv);
    m.insert(QStringLiteral("overrideCount"), liveOv.has_value() ? liveOv->overrideCount() : 0);
    m.insert(QStringLiteral("pcId"), pcId);
    m.insert(QStringLiteral("appId"), appId);
    m.insert(QStringLiteral("canSaveForGame"), !pcId.isEmpty() && !appId.isEmpty());
    m.insert(QStringLiteral("canSaveForPc"), !pcId.isEmpty());
    m.insert(QStringLiteral("autoSummary"), resolvedAutoDisplaySummary());
    const QVariantMap hostCaps = playUiController_.hostStreamCapabilitiesFor(pcId);
    m.insert(QStringLiteral("hostCapabilities"), hostCaps);
    m.insert(
        QStringLiteral("allowedOptions"),
        allowedStreamOptionsMap(resolved.display, hostCaps, resolved.effective.displayStrategy));
    return m;
}

QVariantMap AppViewModel::streamQuickSettings() const {
    if (model_->multiStream() != nullptr && model_->multiStream()->playSurfaceOpen()) {
        return liveStreamSettings();
    }
    return globalStreamSettings();
}

void AppViewModel::setStreamQuickSettings(const QVariantMap& map) {
    if (model_->multiStream() != nullptr && model_->multiStream()->playSurfaceOpen()) {
        setLiveStreamSettings(map);
        return;
    }
    setGlobalStreamSettings(map);
}

void AppViewModel::resetStreamQuickSettings() {
    if (model_->multiStream() != nullptr && model_->multiStream()->playSurfaceOpen()) {
        resetLiveStreamSettings();
        return;
    }
    resetGlobalStreamSettings();
}

void AppViewModel::setGlobalStreamSettings(const QVariantMap& map) {
    dish::screen::StreamQuickSettings s = model_->quickSettingsStore()->global();
    applyMapToGlobalSettings(s, map);
    if (auto* ms = model_->multiStream()) {
        ms->settings().setQuickSettings(s, ms->playSurfaceConnectionId(), ms->currentPlayAppId());
    } else {
        model_->quickSettingsStore()->update(s);
    }
    emit streamQuickSettingsChanged();
}

void AppViewModel::resetGlobalStreamSettings() {
    if (auto* ms = model_->multiStream()) {
        ms->settings().setQuickSettings(dish::screen::StreamQuickSettings{},
                                        ms->playSurfaceConnectionId(), ms->currentPlayAppId());
    } else {
        model_->quickSettingsStore()->resetToAuto();
    }
    emit streamQuickSettingsChanged();
}

QVariantMap AppViewModel::pcStreamSettings(const QString& pcId) const {
    const auto display = model_->multiStream() != nullptr
                             ? model_->multiStream()->settings().currentDisplayProbe()
                             : dish::screen::DisplayProbeSnapshot{};
    const auto global = model_->quickSettingsStore()->global();
    const auto pcOv = model_->quickSettingsStore()->pcOverride(pcId);
    const auto inherited = dish::screen::resolveStreamSettings(display, global);
    const auto resolved = dish::screen::resolveStreamSettings(display, global, pcOv);

    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"), isMoonlightHost(pcId));
    m.insert(QStringLiteral("sources"), provenanceToVariantMap(resolved.source));
    m.insert(QStringLiteral("inherited"), streamSettingsToVariantMap(inherited.effective));
    m.insert(QStringLiteral("customFields"), overrideCustomFieldsMap(pcOv));
    m.insert(QStringLiteral("hasOverrides"), pcOv.has_value() && !pcOv->isEmpty());
    m.insert(QStringLiteral("overrideCount"), pcOv.has_value() ? pcOv->overrideCount() : 0);
    m.insert(QStringLiteral("autoSummary"), resolvedAutoDisplaySummary());
    QVariantMap hostCaps;
    if (model_->multiStream() != nullptr) {
        hostCaps = playUiController_.hostStreamCapabilitiesFor(pcId);
        m.insert(QStringLiteral("hostCapabilities"), hostCaps);
    }
    m.insert(QStringLiteral("allowedOptions"),
             allowedStreamOptionsMap(display, hostCaps, resolved.effective.displayStrategy));
    return m;
}

void AppViewModel::setPcStreamSettings(const QString& pcId, const QVariantMap& patch) {
    if (pcId.isEmpty()) { return; }
    const auto existing = model_->quickSettingsStore()->pcOverride(pcId).value_or(
        dish::screen::StreamSettingsOverride{});
    const auto updated = applyPatchToOverride(existing, patch);
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->settings().setPcStreamOverride(pcId, updated);
    } else {
        model_->quickSettingsStore()->setPcOverride(pcId, updated);
    }
    emit streamQuickSettingsChanged();
}

void AppViewModel::resetPcStreamSettings(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->settings().resetPcStreamOverride(pcId);
    } else {
        model_->quickSettingsStore()->resetPcOverride(pcId);
    }
    emit streamQuickSettingsChanged();
}

bool AppViewModel::hasPcStreamOverrides(const QString& pcId) const {
    return model_->quickSettingsStore()->hasPcOverride(pcId);
}

QVariantMap AppViewModel::gameStreamSettings(const QString& pcId, const QString& appId) const {
    const auto display = model_->multiStream() != nullptr
                             ? model_->multiStream()->settings().currentDisplayProbe()
                             : dish::screen::DisplayProbeSnapshot{};
    const auto global = model_->quickSettingsStore()->global();
    const auto pcOv = model_->quickSettingsStore()->pcOverride(pcId);
    const auto gameOv = model_->quickSettingsStore()->gameOverride(pcId, appId);
    const auto inherited = dish::screen::resolveStreamSettings(display, global, pcOv);
    const auto resolved = dish::screen::resolveStreamSettings(display, global, pcOv, gameOv);

    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"), isMoonlightHost(pcId));
    m.insert(QStringLiteral("sources"), provenanceToVariantMap(resolved.source));
    m.insert(QStringLiteral("inherited"), streamSettingsToVariantMap(inherited.effective));
    m.insert(QStringLiteral("customFields"), overrideCustomFieldsMap(gameOv));
    m.insert(QStringLiteral("hasOverrides"), gameOv.has_value() && !gameOv->isEmpty());
    m.insert(QStringLiteral("overrideCount"), gameOv.has_value() ? gameOv->overrideCount() : 0);
    m.insert(QStringLiteral("autoSummary"), resolvedAutoDisplaySummary());
    QVariantMap hostCaps;
    if (model_->multiStream() != nullptr) {
        hostCaps = playUiController_.hostStreamCapabilitiesFor(pcId);
        m.insert(QStringLiteral("hostCapabilities"), hostCaps);
    }
    m.insert(QStringLiteral("allowedOptions"),
             allowedStreamOptionsMap(display, hostCaps, resolved.effective.displayStrategy));
    return m;
}

void AppViewModel::setGameStreamSettings(const QString& pcId, const QString& appId,
                                         const QVariantMap& patch) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    const auto existing = model_->quickSettingsStore()
                              ->gameOverride(pcId, appId)
                              .value_or(dish::screen::StreamSettingsOverride{});
    const auto updated = applyPatchToOverride(existing, patch);
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->settings().setGameStreamOverride(pcId, appId, updated);
    } else {
        model_->quickSettingsStore()->setGameOverride(pcId, appId, updated);
    }
    emit streamQuickSettingsChanged();
}

void AppViewModel::resetGameStreamSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty()) { return; }
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->settings().resetGameStreamOverride(pcId, appId);
    } else {
        model_->quickSettingsStore()->resetGameOverride(pcId, appId);
    }
    emit streamQuickSettingsChanged();
}

bool AppViewModel::hasGameStreamOverrides(const QString& pcId, const QString& appId) const {
    return model_->quickSettingsStore()->hasGameOverride(pcId, appId);
}

void AppViewModel::setLiveStreamSettings(const QVariantMap& patch) {
    auto* ms = model_->multiStream();
    if (ms == nullptr) {
        setGlobalStreamSettings(patch);
        return;
    }
    const auto patchOv = applyPatchToOverride(dish::screen::StreamSettingsOverride{}, patch);
    ms->settings().applyLiveStreamSettings(patchOv, ms->playSurfaceConnectionId(),
                                           ms->currentPlayAppId());
    emit streamQuickSettingsChanged();
}

void AppViewModel::setLiveVideoSettings(const QVariantMap& patch) {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return; }
    const auto patchOv = applyPatchToOverride(dish::screen::StreamSettingsOverride{}, patch);
    ms->settings().applyLiveVideoSettings(patchOv, ms->playSurfaceConnectionId(),
                                          ms->currentPlayAppId());
    emit streamQuickSettingsChanged();
}

void AppViewModel::setLiveAudioSettings(const QVariantMap& patch) {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return; }
    const auto patchOv = applyPatchToOverride(dish::screen::StreamSettingsOverride{}, patch);
    ms->settings().applyLiveAudioSettings(patchOv, ms->playSurfaceConnectionId(),
                                          ms->currentPlayAppId());
    emit streamQuickSettingsChanged();
}

void AppViewModel::resetLiveStreamSettings() {
    if (auto* ms = model_->multiStream()) {
        ms->settings().resetLiveStreamSettings(ms->playSurfaceConnectionId(),
                                               ms->currentPlayAppId());
        emit streamQuickSettingsChanged();
    }
}

void AppViewModel::resetLiveVideoSettings() {
    if (auto* ms = model_->multiStream()) {
        ms->settings().resetLiveVideoSettings(ms->playSurfaceConnectionId(),
                                              ms->currentPlayAppId());
        emit streamQuickSettingsChanged();
    }
}

void AppViewModel::resetLiveAudioSettings() {
    if (auto* ms = model_->multiStream()) {
        ms->settings().resetLiveAudioSettings(ms->playSurfaceConnectionId(),
                                              ms->currentPlayAppId());
        emit streamQuickSettingsChanged();
    }
}

bool AppViewModel::saveLiveSettingsForGame() {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return false; }
    const bool ok = ms->settings().saveLiveSettingsForGame(ms->playSurfaceConnectionId(),
                                                           ms->currentPlayAppId());
    if (ok) { emit streamQuickSettingsChanged(); }
    return ok;
}

bool AppViewModel::saveLiveSettingsForPc() {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return false; }
    const bool ok = ms->settings().saveLiveSettingsForPc(ms->playSurfaceConnectionId());
    if (ok) { emit streamQuickSettingsChanged(); }
    return ok;
}

bool AppViewModel::saveLiveVideoForGame() {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return false; }
    const bool ok =
        ms->settings().saveLiveVideoForGame(ms->playSurfaceConnectionId(), ms->currentPlayAppId());
    if (ok) { emit streamQuickSettingsChanged(); }
    return ok;
}

bool AppViewModel::saveLiveVideoForPc() {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return false; }
    const bool ok = ms->settings().saveLiveVideoForPc(ms->playSurfaceConnectionId());
    if (ok) { emit streamQuickSettingsChanged(); }
    return ok;
}

bool AppViewModel::saveLiveAudioForGame() {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return false; }
    const bool ok =
        ms->settings().saveLiveAudioForGame(ms->playSurfaceConnectionId(), ms->currentPlayAppId());
    if (ok) { emit streamQuickSettingsChanged(); }
    return ok;
}

bool AppViewModel::saveLiveAudioForPc() {
    auto* ms = model_->multiStream();
    if (ms == nullptr) { return false; }
    const bool ok = ms->settings().saveLiveAudioForPc(ms->playSurfaceConnectionId());
    if (ok) { emit streamQuickSettingsChanged(); }
    return ok;
}

void AppViewModel::lowerBitrateForCongestion() {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->lowerBitrateForCongestion();
        emit streamQuickSettingsChanged();
    }
}

void AppViewModel::switchCodecToH264() {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->switchCodecToH264();
        emit streamQuickSettingsChanged();
    }
}

bool AppViewModel::wakePc(const QString& connectionId, const QString& andPlayAppId) {
    return model_->multiStream() != nullptr &&
           model_->multiStream()->power().wakePc(connectionId, andPlayAppId);
}

bool AppViewModel::putPcToSleep(const QString& connectionId) {
    return model_->multiStream() != nullptr &&
           model_->multiStream()->power().putPcToSleep(connectionId);
}

bool AppViewModel::canWakePc(const QString& connectionId) const {
    return model_->multiStream() != nullptr &&
           model_->multiStream()->power().canWakePc(connectionId);
}

bool AppViewModel::isWakingPc(const QString& connectionId) const {
    return model_->multiStream() != nullptr &&
           model_->multiStream()->power().isWakingPc(connectionId);
}

QString AppViewModel::playInputMode() const {
    return model_->multiStream() != nullptr ? model_->multiStream()->input().playInputMode()
                                            : QStringLiteral("game");
}

void AppViewModel::setPlayInputMode(const QString& mode) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().setPlayInputMode(mode, true);
        syncGamepadOwnership();
    }
}

void AppViewModel::togglePlayInputMode() {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().togglePlayInputMode();
        syncGamepadOwnership();
    }
}

void AppViewModel::setClipboardSyncEnabled(bool enabled) {
    if (uiPrefs_.clipboardSyncEnabled() == enabled) { return; }
    uiPrefs_.setClipboardSyncEnabled(enabled);
    emit clipboardSyncChanged();
}

void AppViewModel::sendPlayKeyEvent(int qtKey, int qtModifiers, bool pressed, bool autoRepeat,
                                    int nativeScanCode) {
    if (model_->multiStream() != nullptr) {
        const auto scan = nativeScanCode > 0 ? static_cast<std::uint32_t>(nativeScanCode) : 0U;
        model_->multiStream()->input().sendPlayKeyEvent(
            qtKey, static_cast<std::uint32_t>(qtModifiers), pressed, autoRepeat, scan);
    }
}

void AppViewModel::sendPlayTextCommit(const QString& text) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().sendPlayTextCommit(text);
    }
}

void AppViewModel::sendPlayClipboard() {
    if (model_->multiStream() == nullptr) { return; }
    const auto* clipboard = QGuiApplication::clipboard();
    if (clipboard == nullptr) { return; }
    const QString text = clipboard->text();
    if (!text.isEmpty()) { model_->multiStream()->input().sendPlayClipboard(text); }
}

void AppViewModel::sendPlayPointerAbs(double normX, double normY, int buttons, int wheelV,
                                      int wheelH) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().sendPlayPointerAbs(
            normX, normY, static_cast<std::uint8_t>(buttons), wheelV, wheelH);
    }
}

void AppViewModel::sendPlayPointerRel(int dx, int dy, int buttons, int wheelV, int wheelH) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().sendPlayPointerRel(
            dx, dy, static_cast<std::uint8_t>(buttons), wheelV, wheelH);
    }
}

void AppViewModel::sendPlayMouseButton(int buttonMask, bool pressed, int moonlightBtn) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().sendPlayMouseButton(static_cast<std::uint8_t>(buttonMask),
                                                           pressed, moonlightBtn);
    }
}

void AppViewModel::sendPlaySpecialKey(const QString& chordId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().sendPlaySpecialKey(chordId);
    }
}

void AppViewModel::sendPlayGuideButton(const QString& connectionId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->input().sendPlayGuideButton(connectionId);
    }
}

void AppViewModel::releaseAllPlayKeys() {
    if (model_->multiStream() != nullptr) { model_->multiStream()->input().releaseAllPlayKeys(); }
}

void AppViewModel::bindAppLibraryPc(const QString& connectionId) {
    if (boundAppLibraryPcId_ == connectionId && appLibraryModel_.connectionId() == connectionId) {
        return;
    }
    boundAppLibraryPcId_ = connectionId;
    const QSet<QString> favs = loadFavoritesForPc(connectionId);
    appLibraryModel_.setLocalFavorites(favs);
    appLaunchersModel_.setLocalFavorites(favs);
    syncAppLibraryModels();
}

void AppViewModel::toggleAppFavorite(const QString& connectionId, const QString& appId) {
    if (connectionId.isEmpty() || appId.isEmpty()) { return; }
    QSet<QString> favs = loadFavoritesForPc(connectionId);
    if (favs.contains(appId)) {
        favs.remove(appId);
    } else {
        favs.insert(appId);
    }
    saveFavoritesForPc(connectionId, favs);
    if (connectionId == boundAppLibraryPcId_) {
        appLibraryModel_.setLocalFavorites(favs);
        appLaunchersModel_.setLocalFavorites(favs);
    }
}

bool AppViewModel::isAppFavorite(const QString& connectionId, const QString& appId) const {
    if (connectionId.isEmpty() || appId.isEmpty()) { return false; }
    return loadFavoritesForPc(connectionId).contains(appId);
}

void AppViewModel::syncAppLibraryModels() {
    if (boundAppLibraryPcId_.isEmpty()) {
        appLibraryModel_.setSourceApps(QString(), QVariantList{});
        appLaunchersModel_.setSourceApps(QString(), QVariantList{});
        return;
    }
    const QVariantList apps = allAppsFor(boundAppLibraryPcId_);
    appLibraryModel_.setSourceApps(boundAppLibraryPcId_, apps);
    appLaunchersModel_.setSourceApps(boundAppLibraryPcId_, apps);
}

QSet<QString> AppViewModel::loadFavoritesForPc(const QString& connectionId) const {
    QSet<QString> out;
    if (connectionId.isEmpty()) { return out; }
    QSettings s(QStringLiteral("TinkerNorth"), QStringLiteral("Dish"));
    const QStringList list =
        s.value(QStringLiteral("libraryFavorites/%1").arg(connectionId)).toStringList();
    for (const QString& id : list) {
        if (!id.isEmpty()) { out.insert(id); }
    }
    return out;
}

void AppViewModel::saveFavoritesForPc(const QString& connectionId,
                                      const QSet<QString>& favs) const {
    if (connectionId.isEmpty()) { return; }
    QSettings s(QStringLiteral("TinkerNorth"), QStringLiteral("Dish"));
    QStringList list(favs.cbegin(), favs.cend());
    list.sort();
    s.setValue(QStringLiteral("libraryFavorites/%1").arg(connectionId), list);
}

void AppViewModel::refreshAppLibrary(const QString& connectionId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->refreshAppLibrary(connectionId);
    }
}

bool AppViewModel::isAppLibraryScanning(const QString& connectionId) const {
    return model_->multiStream() != nullptr &&
           model_->multiStream()->library().isAppLibraryScanning(connectionId);
}

QVariantList AppViewModel::allAppsFor(const QString& connectionId) const {
    return playUiController_.allAppsFor(connectionId);
}

void AppViewModel::requestAppArt(const QString& connectionId, const QString& appId,
                                 const QString& variant) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->library().requestAppArt(connectionId, appId, variant);
    }
}

void AppViewModel::playMoonlightApp(const QString& hostUuid, const QString& appId,
                                    const QString& appName) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->playMoonlightApp(hostUuid, appId, appName);
    }
}

void AppViewModel::openMoonlightWebUi(const QString& address) {
    const QString trimmed = address.trimmed();
    if (trimmed.isEmpty()) { return; }
    openExternalUrl(QStringLiteral("https://%1:47990").arg(trimmed));
}

QString AppViewModel::moonlightVendorLabel(const QString& uuid) const {
    if (const auto row = model_->moonlight()->row(uuid)) {
        if (row->vendor == QLatin1String("apollo")) { return QStringLiteral("Apollo"); }
        if (row->vendor == QLatin1String("vibepollo")) { return QStringLiteral("Vibepollo"); }
        if (row->vendor == QLatin1String("sunshine")) { return QStringLiteral("Sunshine"); }
        if (row->vendor == QLatin1String("wolf")) { return QStringLiteral("Wolf"); }
        if (row->vendor == QLatin1String("punktfunk")) { return QStringLiteral("Punktfunk"); }
    }
    return tr("Moonlight host");
}

void AppViewModel::probeAndConnectAddress(const QString& rawAddress, const QString& protocolHint,
                                          int customPort, const QString& name) {
    const QString trimmed = rawAddress.trimmed();
    if (trimmed.isEmpty()) {
        customConnectionError_ = tr("Enter an IP address or hostname.");
        emit customConnectionStateChanged();
        return;
    }
    if (protocolHint == QLatin1String("satellite")) {
        const QString addr =
            customPort > 0 ? QStringLiteral("%1:%2").arg(trimmed).arg(customPort) : trimmed;
        addCustomConnection(addr, QStringLiteral("satellite"), name, models::kDefaultUdpPort);
        return;
    }
    if (protocolHint == QLatin1String("moonlight") || protocolHint == QLatin1String("punktfunk")) {
        const QString addr =
            customPort > 0 ? QStringLiteral("%1:%2").arg(trimmed).arg(customPort) : trimmed;
        addCustomConnection(addr, QStringLiteral("moonlight"), name, 0);
        return;
    }

    auto* prober = model_->parallelProbe();
    if (prober == nullptr) {
        addCustomConnection(trimmed, QStringLiteral("auto"), name, models::kDefaultUdpPort);
        return;
    }

    customConnectionBusy_ = true;
    customConnectionError_.clear();
    emit customConnectionStateChanged();

    prober->start(trimmed, protocolHint, customPort,
                  [this, trimmed, name](const source::connection::ParallelProbeResult& res) {
                      customConnectionBusy_ = false;
                      const auto best = res.bestMatch();
                      if (!best.has_value()) {
                          customConnectionError_ = tr("No PC answered at %1. Check that Satellite, "
                                                      "Sunshine, or Apollo is running.")
                                                       .arg(trimmed);
                          emit customConnectionStateChanged();
                          return;
                      }
                      emit customConnectionStateChanged();
                      const QString label = !name.trimmed().isEmpty() ? name.trimmed() : best->name;
                      if (best->protocol == reducer::HostProtocol::Satellite) {
                          const QString addr =
                              best->port != models::kDefaultHttpPort
                                  ? QStringLiteral("%1:%2").arg(best->host).arg(best->port)
                                  : best->host;
                          addCustomConnection(addr, QStringLiteral("satellite"), label,
                                              models::kDefaultUdpPort);
                      } else {
                          const QString addr =
                              best->port != moonproto::kDefaultHttpPort
                                  ? QStringLiteral("%1:%2").arg(best->host).arg(best->port)
                                  : best->host;
                          addCustomConnection(addr, QStringLiteral("moonlight"), label, 0);
                      }
                  });
}

QString AppViewModel::resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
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

QVariantMap AppViewModel::clampedPlayWindowSize(int availableWidth, int availableHeight) const {
    const ui::WindowSize sz = ui::clampedPlayWindowSize(
        uiPrefs_.playWindowWidth(), uiPrefs_.playWindowHeight(), availableWidth, availableHeight);
    return QVariantMap{
        {QStringLiteral("width"), sz.width},
        {QStringLiteral("height"), sz.height},
    };
}

void AppViewModel::savePlayWindowSize(int width, int height) {
    uiPrefs_.setPlayWindowSize(width, height);
}

void AppViewModel::raisePlayWindow() {
    if (playSurfaceOpen()) { emit raisePlayWindowRequested(); }
}

void AppViewModel::prepareQuit() {
    if (model_->multiStream() == nullptr) {
        emit quitReady();
        return;
    }
    auto fired = std::make_shared<bool>(false);
    auto finish = [this, fired]() {
        if (*fired) { return; }
        *fired = true;
        emit quitReady();
    };
    const bool dispatched = model_->multiStream()->shutdown(finish);
    if (dispatched) {
        constexpr int kQuitFlushBudgetMs = 250;
        QTimer::singleShot(kQuitFlushBudgetMs, this, finish);
    }
}

QVariantMap AppViewModel::screenSectionFor(const QString& connectionId) const {
    if (!model_->wifi()->hasPersistedPairing(connectionId)) {
        return QVariantMap{{QStringLiteral("visible"), false}};
    }
    return playUiController_.screenSectionFor(connectionId);
}

QString AppViewModel::screenCastTvName(const QString& connectionId) const {
    return model_->multiStream() != nullptr ? model_->multiStream()->castTvNameFor(connectionId)
                                            : QString();
}

bool AppViewModel::screenCastSentBySelf(const QString& connectionId) const {
    return model_->multiStream() != nullptr &&
           model_->multiStream()->castSentBySelfFor(connectionId);
}

void AppViewModel::playScreenApp(const QString& connectionId, const QString& appId) {
    if (model_->multiStream() != nullptr) { model_->multiStream()->playApp(connectionId, appId); }
}

void AppViewModel::showScreenHere(const QString& connectionId) {
    if (model_->multiStream() != nullptr) { model_->multiStream()->showScreenHere(connectionId); }
}

void AppViewModel::showScreenOn(const QString& connectionId, const QString& target) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->showScreenOn(connectionId, target);
    }
}

void AppViewModel::stopScreen(const QString& connectionId) {
    if (model_->multiStream() != nullptr) { model_->multiStream()->stopScreen(connectionId); }
}

void AppViewModel::toggleSoundHere(const QString& connectionId) {
    if (model_->multiStream() != nullptr) { model_->multiStream()->toggleSoundHere(connectionId); }
}

void AppViewModel::setScreenSoundRoute(const QString& connectionId, const QString& route) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->setSoundRoute(connectionId, route);
    }
}

void AppViewModel::setScreenSoundLocalMuted(const QString& connectionId, bool muted) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->setLocalSoundMuted(connectionId, muted);
    }
}

void AppViewModel::closeScreenApp(const QString& connectionId, const QString& appId) {
    if (model_->multiStream() != nullptr) { model_->multiStream()->closeApp(connectionId, appId); }
}

void AppViewModel::forceCloseScreenApp(const QString& connectionId, const QString& appId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->forceCloseApp(connectionId, appId);
    }
}

void AppViewModel::dismissStillRunningBanner(const QString& connectionId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->dismissStillRunningBanner(connectionId);
    }
}

void AppViewModel::refreshScreenTargets(const QString& connectionId) {
    if (model_->multiStream() != nullptr) { model_->multiStream()->refreshTargets(connectionId); }
}

void AppViewModel::leavePlaySurface() {
    if (model_->multiStream() != nullptr) { model_->multiStream()->leavePlaySurface(); }
}

void AppViewModel::setPlaySurfaceVisible(bool visible) {
    playSurfaceVisible_ = visible;
    updateTelemetryTimer();
    if (model_->multiStream() != nullptr) { model_->multiStream()->setPlaySurfaceVisible(visible); }
}

void AppViewModel::cancelPendingPlay(const QString& connectionId) {
    if (model_->multiStream() != nullptr) {
        model_->multiStream()->cancelPendingPlay(connectionId);
    }
}

} // namespace dish::qml
