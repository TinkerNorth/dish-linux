// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppViewModel.h"

#include "source/net/DeepLinkCodec.h"

#include "Network/WifiConnectionManager.h"
#include "Util/LocalizedCopy.h"
#include "Util/Sandbox.h"
#include "app/AppModel.h"
#include "composer/BackgroundCoordinator.h"
#include "core/reducer/LinuxPlatformPolicy.h"
#include "qml/AppViewModelWiring.h"
#include "source/notification/DishNotifications.h"
#include "source/system/WindowActivator.h"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QWindow>

#include <cmath>
#include <memory>
#include <utility>

#ifndef DISH_VERSION
#define DISH_VERSION "0.0.0"
#endif

namespace dish::qml {

AppViewModel::AppViewModel(dish::AppModel* model, QObject* parent)
    : QObject(parent), model_(model), applyCoordinator_({}, nullptr, this),
      captureCoordinator_({}, nullptr, this) {
    snapshotGateway_ = std::make_unique<source::ConnectionSnapshotGateway>(
        [model = model_](const QString& key, int timeoutMs,
                         const source::ConnectionSnapshotGateway::RawReply& reply) {
            fetchConnectionSnapshot(model, key, timeoutMs, reply);
        });
    diagnosticsSession_ = std::make_unique<composer::DiagnosticsSessionCoordinator>(
        *snapshotGateway_, model_->diagnosticsHandoff());

    buildFacades();
    wireModelSignals();
    wireGamepadNavSignals();

    model_->wifi()->setHandheldFormFactor(handheldMode());
    model_->wifi()->setDeviceName(uiPrefs_.deviceName());
    onboardingNeeded_ = !model_->onboardingStore()->welcomeCompleted();

    onStateChanged();
    connections_->onConnectionsChanged();
    diagnostics_->updateTelemetryTimer();
    syncGamepadOwnership();
}

void AppViewModel::buildFacades() {
    connections_ = std::make_unique<ConnectionsViewModel>(
        ConnectionsViewModel::Deps{
            model_->connections(),
            model_->wifi(),
            model_->moonlight(),
            model_->parallelProbe(),
            model_->multiStream() != nullptr ? &model_->multiStream()->power() : nullptr,
            [this]() { return model_->discoveryActive(); },
            [this](bool active) { model_->setDiscoverySurfaceActive(active); },
            [this]() { model_->rescanNow(); },
            [this](const QString& id) { model_->purgePerPcState(id); },
            [this](const QString& uuid) { model_->forgetMoonlightHost(uuid); },
            [this]() { model_->clearPairingTarget(); },
            [this](const QString& uuid, const QString& host, int port, const QString& name) {
                return model_->updateMoonlightHostAddress(uuid, host, port, name);
            },
            [this](const QString& connId) {
                return setup_ != nullptr ? setup_->hostBoundSlotCount(connId) : 0;
            },
            [this](const QString& url) { openExternalUrl(url); },
            [this](const std::vector<composer::ConnectionRow>& rows) {
                if (controllers_ != nullptr) { controllers_->applyConnectionRows(rows); }
            },
            [this]() {
                if (diagnostics_ != nullptr) { diagnostics_->notifyDiagnosticsHostsChanged(); }
            },
            [this]() { refreshEmptySummaryText(); },
        },
        this);

    controllers_ = std::make_unique<ControllersViewModel>(
        buildControllersDeps(
            model_, &slotTracker_, &captureCoordinator_, [this]() { return handheldMode(); },
            [this]() { return setup_.get(); },
            [this]() {
                if (diagnostics_ != nullptr) { diagnostics_->updateTelemetryTimer(); }
                syncGamepadOwnership();
            }),
        this);

    setup_ = std::make_unique<BindingSetupViewModel>(
        buildSetupDeps(model_, &slotTracker_, controllers_.get()), this);

    applyCoordinator_.setCallbacks(
        buildApplyBindingCallbacks(model_, controllers_.get(), [this](const QString& slotId) {
            return setup_->resolveSlotIdForBind(slotId);
        }));
    apply_ = std::make_unique<ApplyBindingViewModel>(&applyCoordinator_, this);

    captureCoordinator_.setCallbacks(composer::CaptureModeCoordinator::Callbacks{
        [this](bool enabled) { model_->setInputCaptureEnabled(enabled); },
        [this](const QString& slotId) { return model_->armDirectCapture(slotId); },
        [this](const QString& slotId) { return model_->directCapturedReports(slotId); },
        [this](const QString& slotId) { return model_->directDeviceFor(slotId); },
        []() { return QDateTime::currentMSecsSinceEpoch(); },
    });

    settings_ = std::make_unique<SettingsViewModel>(
        SettingsViewModel::Deps{
            model_->themeStore(),
            model_->crashStore(),
            model_->backgroundStore(),
            model_->background(),
            model_->keepAwakeStore(),
            &model_->wakeState(),
            &uiPrefs_,
            [this](const QString& name) { model_->wifi()->setDeviceName(name); },
            [this]() { Q_EMIT stateChanged(); },
        },
        this);

    play_ = std::make_unique<PlayViewModel>(PlayViewModel::Deps{
                                                model_->multiStream(),
                                                model_->notifications(),
                                                &uiPrefs_,
                                                [this](const QString& id) {
                                                    return model_->wifi()->trust(id) !=
                                                           reducer::SatelliteTrust::NotPaired;
                                                },
                                                [this]() { return singleWindowPlay(); },
                                                [this]() { syncGamepadOwnership(); },
                                                [this](bool visible) {
                                                    playSurfaceVisible_ = visible;
                                                    if (diagnostics_ != nullptr) {
                                                        diagnostics_->updateTelemetryTimer();
                                                    }
                                                },
                                            },
                                            this);

    streamSettings_ = std::make_unique<StreamSettingsViewModel>(
        StreamSettingsViewModel::Deps{
            model_->multiStream(),
            model_->quickSettingsStore(),
            [this](const QString& id) { return model_->moonlight()->knows(id); },
            [this]() { return play_->playWindowState(); },
        },
        this);

    library_ = std::make_unique<AppLibraryViewModel>(model_->multiStream(),
                                                     model_->appFavoritesRepository(), this);

    diagnostics_ = std::make_unique<DiagnosticsViewModel>(
        buildDiagnosticsDeps(
            model_, appVersion(), &captureCoordinator_, diagnosticsSession_.get(),
            controllers_.get(), setup_.get(), [this]() { syncGamepadOwnership(); },
            [this]() {
                return windowVisible_ &&
                       (controllers_->streamingSlotCount() > 0 || playSurfaceVisible_);
            }),
        this);

    updates_ = std::make_unique<UpdateViewModel>(
        model_->updates(), model_->updatePreferenceStore(),
        []() { return util::runningInFlatpak(); },
        [this](const QString& url) { openExternalUrl(url); }, this);
}

void AppViewModel::wireModelSignals() {
    QObject::connect(model_, &dish::AppModel::stateChanged, this, &AppViewModel::onStateChanged);
    QObject::connect(model_, &dish::AppModel::slotRatesChanged, this,
                     [this] { controllers_->applySlotRates(model_->state().slotList); });
    QObject::connect(model_, &dish::AppModel::errorMessage, this, &AppViewModel::errorMessage);
    QObject::connect(setup_.get(), &BindingSetupViewModel::errorMessage, this,
                     &AppViewModel::errorMessage);
    QObject::connect(model_, &dish::AppModel::discoveryActiveChanged, this,
                     [this] { connections_->notifyDiscoveryActiveChanged(); });
    QObject::connect(model_, &dish::AppModel::catalogStateChanged, this,
                     [this] { setup_->notifyCatalogStateChanged(); });
    QObject::connect(model_, &dish::AppModel::pairingFailed, this,
                     [this](const QString& id, const QString& reason) {
                         connections_->notifyPairingFailed(id, reason);
                     });
    QObject::connect(model_, &dish::AppModel::rawJoystickInput, this,
                     [this](const QString& devId, int kind, int index, int value) {
                         captureCoordinator_.onRawJoystickInput(devId, kind, index, value);
                     });
    QObject::connect(
        model_->wifi(), &net::WifiConnectionManager::slotRegistrationFailed, this,
        [this](const QString& slotId) { applyCoordinator_.onSlotRegistrationFailed(slotId); });
    QObject::connect(&captureCoordinator_,
                     &composer::CaptureModeCoordinator::inputCaptureStateChanged, this,
                     [this] { syncGamepadOwnership(); });
    QObject::connect(model_, &dish::AppModel::raiseWindowRequested, this,
                     [this] { Q_EMIT showWindowRequested(QString()); });
    QObject::connect(model_->notifications(), &source::DishNotifications::notificationPosted, this,
                     [this](const models::DishNotification& n) {
                         QString sev = QStringLiteral("error");
                         if (n.severity == models::DishNotification::Severity::Success ||
                             n.severity == models::DishNotification::Severity::Info) {
                             sev = QStringLiteral("success");
                         } else if (n.severity == models::DishNotification::Severity::Warn) {
                             sev = QStringLiteral("warning");
                         }
                         Q_EMIT toastRequested(n.message, sev, n.actionLabel, n.actionToken);
                     });
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::showWindowRequested,
                     this, &AppViewModel::showWindowRequested);
    QObject::connect(model_->background(),
                     &composer::BackgroundCoordinator::openDiagnosticsRequested, this,
                     [this](const QString& token) {
                         const reducer::DeepLink link{
                             reducer::DeepLinkTarget::Diagnostics, {}, {}, "auto", {}, 0};
                         Q_EMIT deepLinkRequested(deepLinkToVariantMap(link), token);
                     });
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::openSettingsRequested,
                     this, [this](const QString& token) {
                         const reducer::DeepLink link{
                             reducer::DeepLinkTarget::Settings, {}, {}, "auto", {}, 0};
                         Q_EMIT deepLinkRequested(deepLinkToVariantMap(link), token);
                     });
    QObject::connect(model_->background(), &composer::BackgroundCoordinator::quitRequested, this,
                     &AppViewModel::quitRequested);
    onboardingSub_ = model_->onboardingStore()->state().subscribe(
        [this](const source::OnboardingState&) {
            const bool needed = !model_->onboardingStore()->welcomeCompleted();
            if (needed != onboardingNeeded_) {
                onboardingNeeded_ = needed;
                Q_EMIT onboardingNeededChanged();
            }
        },
        false);
}

void AppViewModel::wireGamepadNavSignals() {
    auto* const nav = model_->gamepadNav();
    if (nav == nullptr) { return; }
    QObject::connect(nav, &source::nav::GamepadNavBridge::activeFamilyChanged, this,
                     [this] { controllers_->notifyActiveGamepadFamilyChanged(); });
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
                         play_->input()->togglePlayInputMode();
                         Q_EMIT playModeToggleChordTriggered();
                     });
    QObject::connect(nav, &source::nav::GamepadNavBridge::sendGuideChordTriggered, this,
                     [this] { play_->input()->sendPlayGuideButton(); });
    QObject::connect(nav, &source::nav::GamepadNavBridge::oskToggleRequested, this,
                     &AppViewModel::playOskToggleRequested);
}

QString AppViewModel::statusTextFor(const ConnectionTally& tally) const {
    if (tally.live == 0 && tally.total == 0) { return tr("No connections yet"); }
    if (tally.live == 0) { return tr("%n paired", "", tally.total); }
    if (tally.live == 1) { return tally.firstLabel; }
    return tr("%n online", "", tally.live);
}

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
    if (connections_->connectionCount() != 0) { return; }
    const QString next = summaryTextFor(tallyConnections(model_->state().connections));
    if (next == summaryText_) { return; }
    summaryText_ = next;
    connections_->refreshReadyPcCounts();
    Q_EMIT stateChanged();
}

void AppViewModel::onStateChanged() {
    const auto& st = model_->state();
    const ConnectionTally tally = tallyConnections(st.connections);
    statusText_ = statusTextFor(tally);
    summaryText_ = summaryTextFor(tally);
    busy_ = st.busy;
    connections_->applyStateTally(tally, st.pairingTarget);
    controllers_->applySlotsState(st.slotList);
    Q_EMIT stateChanged();
}

QString AppViewModel::appVersion() const { return QStringLiteral(DISH_VERSION); }
bool AppViewModel::railCollapsed() const { return uiPrefs_.railCollapsed(); }

void AppViewModel::setRailCollapsed(bool collapsed) {
    if (uiPrefs_.railCollapsed() == collapsed) { return; }
    uiPrefs_.setRailCollapsed(collapsed);
    Q_EMIT railCollapsedChanged();
}

qreal AppViewModel::uiScale() const { return uiPrefs_.uiScale(); }

void AppViewModel::setUiScale(qreal scale) {
    const qreal before = uiPrefs_.uiScale();
    uiPrefs_.setUiScale(scale);
    if (std::abs(uiPrefs_.uiScale() - before) > 1e-4) { Q_EMIT uiScaleChanged(); }
}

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
    Q_EMIT handheldModeChanged();
    Q_EMIT play_->handheldModeChanged();
}

void AppViewModel::setCliHandheldMode(bool cliHandheld) {
    if (cliHandheldMode_ == cliHandheld) { return; }
    cliHandheldMode_ = cliHandheld;
    model_->wifi()->setHandheldFormFactor(handheldMode());
    syncGamepadOwnership();
    Q_EMIT handheldModeChanged();
    Q_EMIT play_->handheldModeChanged();
}

void AppViewModel::setThemeAppliedSink(ThemeAppliedSink sink) {
    if (settings_ != nullptr) { settings_->setThemeAppliedSink(std::move(sink)); }
}

void AppViewModel::setPlayChromeInteractive(bool interactive) {
    if (auto* nav = model_->gamepadNav()) { nav->setPlayChromeInteractive(interactive); }
    syncGamepadOwnership();
}

void AppViewModel::saveWindowGeometry(int width, int height, bool maximized) {
    uiPrefs_.setWindowGeometry(width, height, maximized);
}

void AppViewModel::activateWindow(QObject* windowObj, const QString& activationToken) {
    dish::source::activateWindow(qobject_cast<QWindow*>(windowObj), activationToken);
}

void AppViewModel::setInitialDeepLink(const reducer::DeepLink& link) { initialDeepLink_ = link; }

QVariantMap AppViewModel::takeInitialDeepLink() {
    if (!initialDeepLink_.has_value()) { return {}; }
    const QVariantMap route = deepLinkToVariantMap(*initialDeepLink_);
    initialDeepLink_.reset();
    return route;
}

void AppViewModel::dispatchActivate(const QString& activationToken) {
    Q_EMIT showWindowRequested(activationToken);
}

void AppViewModel::dispatchDeepLinkUri(const QString& uri, const QString& activationToken) {
    const auto parsed = net::parseDeepLink(uri.toStdString());
    if (!parsed.has_value()) {
        Q_EMIT showWindowRequested(activationToken);
        return;
    }
    Q_EMIT deepLinkRequested(deepLinkToVariantMap(*parsed), activationToken);
}

void AppViewModel::dispatchDesktopAction(const QString& actionName,
                                         const QString& activationToken) {
    const auto parsed = reducer::parseDesktopAction(actionName.toStdString());
    if (!parsed.has_value()) {
        Q_EMIT showWindowRequested(activationToken);
        return;
    }
    Q_EMIT deepLinkRequested(deepLinkToVariantMap(*parsed), activationToken);
}

void AppViewModel::announceStartupNotices() {
    if (model_ == nullptr) { return; }
    if (model_->identityRenewed()) {
        models::DishNotification notice;
        notice.severity = models::DishNotification::Severity::Warn;
        notice.message = util::localizedCopy(util::CopyKey::InstallIdentityRenewed);
        model_->notifications()->post(std::move(notice));
    } else if (model_->identityMixed()) {
        models::DishNotification notice;
        notice.severity = models::DishNotification::Severity::Warn;
        notice.message = util::localizedCopy(util::CopyKey::InstallIdentityResetIncomplete);
        model_->notifications()->post(std::move(notice));
    }
}

bool AppViewModel::requestWindowClose() {
    if (insideGamescope() || handheldMode()) { return false; }
    return model_->background()->closeRequested() == reducer::WindowCloseAction::HideToBackground;
}

void AppViewModel::setWindowVisible(bool visible) {
    model_->background()->setWindowVisible(visible);
    if (windowVisible_ == visible) { return; }
    windowVisible_ = visible;
    diagnostics_->updateTelemetryTimer();
}

void AppViewModel::setMainWindowFocused(bool focused) {
    if (mainWindowFocused_ == focused) { return; }
    mainWindowFocused_ = focused;
    syncGamepadOwnership();
}

void AppViewModel::markOnboardingComplete() { model_->onboardingStore()->markWelcomeCompleted(); }

void AppViewModel::openExternalUrl(const QString& url) {
    if (url.isEmpty()) { return; }
    const bool ok =
        externalOpenSink_ ? externalOpenSink_(url) : QDesktopServices::openUrl(QUrl(url));
    if (!ok) { Q_EMIT errorMessage(tr("Couldn’t open browser")); }
}

void AppViewModel::copyToClipboard(const QString& text) const {
    if (auto* clipboard = QGuiApplication::clipboard()) { clipboard->setText(text); }
}

void AppViewModel::triggerToastAction(const QString& actionToken) {
    model_->notifications()->invokeAction(actionToken);
}

void AppViewModel::prepareQuit() {
    if (model_->multiStream() == nullptr) {
        Q_EMIT quitReady();
        return;
    }
    auto fired = std::make_shared<bool>(false);
    auto finish = [self = QPointer<AppViewModel>(this), fired]() {
        auto* const s = self.data();
        if (*fired || s == nullptr) { return; }
        *fired = true;
        Q_EMIT s->quitReady();
    };
    const bool dispatched = model_->multiStream()->shutdown(finish);
    if (dispatched) {
        constexpr int kQuitFlushBudgetMs = 250;
        QTimer::singleShot(kQuitFlushBudgetMs, this, finish);
    }
}

void AppViewModel::syncGamepadOwnership() {
    if (model_ == nullptr || model_->multiStream() == nullptr) { return; }
    reducer::GamepadOwnershipInputs in;
    in.handheldMode = handheldMode();
    in.mainWindowFocused = mainWindowFocused_;
    in.playSurfaceOpen = model_->multiStream()->playSurfaceOpen();
    in.playChromeInteractive = play_ != nullptr && play_->overlay()->chromeInteractive();
    in.playDesktopInputMode =
        model_->multiStream()->input().playInputMode() == QLatin1String("desktop");
    in.hasLiveSatelliteBinding = controllers_ != nullptr && controllers_->streamingSlotCount() > 0;
    in.onInputDiagnosticsOrRemap = (diagnostics_ != nullptr && diagnostics_->isInspecting()) ||
                                   captureCoordinator_.isInputCapturing();
    model_->multiStream()->input().applyOwnership(in);
}

} // namespace dish::qml
