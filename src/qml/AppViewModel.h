// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thin shell coordinator registered as the `App` QML singleton.
// Owns and exposes the 10 harmonized bounded-context facades plus shell-wide
// window, header, deep-link, toast, and gamepad navigation hooks.

#pragma once

#include "architecture/Observable.h"
#include "composer/ApplyBindingCoordinator.h"
#include "composer/CaptureModeCoordinator.h"
#include "composer/DiagnosticsSessionCoordinator.h"
#include "composer/SlotIdentityTracker.h"
#include "core/model/Protocol.h"
#include "core/reducer/DeepLink.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionMaps.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"
#include "source/http/ConnectionSnapshotGateway.h"
#include "source/store/OnboardingPreferenceStore.h"
#include "source/store/UiPreferenceStore.h"

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>

namespace dish {
class AppModel;
} // namespace dish

namespace dish::qml {

class AppViewModel : public QObject {
    Q_OBJECT

    // ── 10 Harmonized Bounded-Context Facades (ERR-R4-08: fully qualified) ───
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

    // ── Shell header, identity, onboarding, layout & window geometry ─────────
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

  public:
    using ExternalOpenSink = std::function<bool(const QString& url)>;
    using ThemeAppliedSink = SettingsViewModel::ThemeAppliedSink;

    explicit AppViewModel(dish::AppModel* model, QObject* parent = nullptr);
    ~AppViewModel() override = default;

    AppViewModel(const AppViewModel&) = delete;
    AppViewModel& operator=(const AppViewModel&) = delete;

    // ── Facade accessors ─────────────────────────────────────────────────────
    ConnectionsViewModel* connections() noexcept { return connections_.get(); }
    ControllersViewModel* controllers() noexcept { return controllers_.get(); }
    BindingSetupViewModel* setup() noexcept { return setup_.get(); }
    ApplyBindingViewModel* apply() noexcept { return apply_.get(); }
    SettingsViewModel* settings() noexcept { return settings_.get(); }
    StreamSettingsViewModel* streamSettings() noexcept { return streamSettings_.get(); }
    AppLibraryViewModel* library() noexcept { return library_.get(); }
    PlayViewModel* play() noexcept { return play_.get(); }
    DiagnosticsViewModel* diagnostics() noexcept { return diagnostics_.get(); }
    UpdateViewModel* updates() noexcept { return updates_.get(); }

    // ── Shell properties ─────────────────────────────────────────────────────
    QString statusText() const { return statusText_; }
    QString summaryText() const { return summaryText_; }
    bool busy() const noexcept { return busy_; }
    QString appVersion() const;
    int protocolVersion() const noexcept { return proto::kProtocolVersion; }
    bool onboardingNeeded() const noexcept { return onboardingNeeded_; }
    bool startInBackground() const noexcept { return startInBackground_; }
    bool railCollapsed() const;
    qreal uiScale() const;
    QString layoutMode() const { return uiPrefs_.layoutMode(); }
    bool handheldMode() const;
    bool insideGamescope() const;
    bool singleWindowPlay() const;
    int windowWidth() const { return uiPrefs_.windowWidth(); }
    int windowHeight() const { return uiPrefs_.windowHeight(); }
    bool windowMaximized() const { return uiPrefs_.windowMaximized(); }

    // ── Startup / native entry-point hooks ───────────────────────────────────
    void setStartInBackground(bool startInBackground) { startInBackground_ = startInBackground; }
    void setCliHandheldMode(bool cliHandheld);
    void setInitialDeepLink(const reducer::DeepLink& link);
    void setExternalOpenSink(ExternalOpenSink sink) { externalOpenSink_ = std::move(sink); }
    void setThemeAppliedSink(ThemeAppliedSink sink);
    void setPlayChromeInteractive(bool interactive);
    void dispatchActivate(const QString& activationToken);
    void dispatchDeepLinkUri(const QString& uri, const QString& activationToken);
    void dispatchDesktopAction(const QString& actionName, const QString& activationToken);
    void announceStartupNotices();

    // ── Shell Q_INVOKABLE commands ───────────────────────────────────────────
    Q_INVOKABLE void setRailCollapsed(bool collapsed);
    Q_INVOKABLE void setUiScale(qreal scale);
    Q_INVOKABLE void setLayoutMode(const QString& mode);
    Q_INVOKABLE void saveWindowGeometry(int width, int height, bool maximized);
    Q_INVOKABLE void activateWindow(QObject* windowObj, const QString& activationToken = QString());
    Q_INVOKABLE QVariantMap takeInitialDeepLink();
    Q_INVOKABLE bool requestWindowClose();
    Q_INVOKABLE void setWindowVisible(bool visible);
    Q_INVOKABLE void setMainWindowFocused(bool focused);
    Q_INVOKABLE void markOnboardingComplete();
    Q_INVOKABLE void openExternalUrl(const QString& url);
    Q_INVOKABLE void copyToClipboard(const QString& text) const;
    Q_INVOKABLE void triggerToastAction(const QString& actionToken);
    Q_INVOKABLE void prepareQuit();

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

  private:
    void buildFacades();
    void wireModelSignals();
    void wireGamepadNavSignals();
    void onStateChanged();
    void refreshEmptySummaryText();
    void syncGamepadOwnership();
    QString statusTextFor(const ConnectionTally& tally) const;
    QString summaryTextFor(const ConnectionTally& tally) const;

    dish::AppModel* model_ = nullptr;
    source::UiPreferenceStore uiPrefs_;
    composer::SlotIdentityTracker slotTracker_;
    composer::ApplyBindingCoordinator applyCoordinator_;
    composer::CaptureModeCoordinator captureCoordinator_;
    std::unique_ptr<source::ConnectionSnapshotGateway> snapshotGateway_;
    std::unique_ptr<composer::DiagnosticsSessionCoordinator> diagnosticsSession_;

    // Declared in acyclic ownership order: foundational facades first,
    // dependent facades after, so reverse destruction is always dangling-free.
    std::unique_ptr<ConnectionsViewModel> connections_;
    std::unique_ptr<ControllersViewModel> controllers_;
    std::unique_ptr<BindingSetupViewModel> setup_;
    std::unique_ptr<ApplyBindingViewModel> apply_;
    std::unique_ptr<SettingsViewModel> settings_;
    std::unique_ptr<PlayViewModel> play_;
    std::unique_ptr<StreamSettingsViewModel> streamSettings_;
    std::unique_ptr<AppLibraryViewModel> library_;
    std::unique_ptr<DiagnosticsViewModel> diagnostics_;
    std::unique_ptr<UpdateViewModel> updates_;

    QString statusText_;
    QString summaryText_;
    bool busy_ = false;
    bool onboardingNeeded_ = false;
    bool startInBackground_ = false;
    bool cliHandheldMode_ = false;
    bool windowVisible_ = true;
    bool mainWindowFocused_ = true;
    bool playSurfaceVisible_ = false;
    std::optional<reducer::DeepLink> initialDeepLink_;
    ExternalOpenSink externalOpenSink_;
    arch::Observable<source::OnboardingState>::Subscription onboardingSub_;
};

} // namespace dish::qml
