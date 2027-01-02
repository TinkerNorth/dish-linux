// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for Play surface, Multi-Stream UX, Cast sessions,
// and localized domain notifications, exposed at `App.play`.
// Exposes 3 isolated leaves:
//   - `App.play.telemetry` (2 Hz leaf, never dirties PlayViewModel!)
//   - `App.play.overlay`   (shared desktop + inlinePlay overlay stack)
//   - `App.play.input`     (pointer lock + remote desktop keyboard/mouse)

#pragma once

#include "composer/MultiStreamController.h"
#include "qml/PlayInputViewModel.h"
#include "qml/PlayOverlayController.h"
#include "qml/PlayTelemetryModel.h"
#include "source/store/UiPreferenceStore.h"

#include <QHash>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <vector>

class QWindow;

namespace dish::source {
class DishNotifications;
} // namespace dish::source

namespace dish::qml {

class PlayViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::PlayTelemetryModel* telemetry READ telemetry CONSTANT)
    Q_PROPERTY(dish::qml::PlayOverlayController* overlay READ overlay CONSTANT)
    Q_PROPERTY(dish::qml::PlayInputViewModel* input READ input CONSTANT)

    Q_PROPERTY(QVariantList playCards READ playCards NOTIFY screenStateChanged)
    Q_PROPERTY(QVariantList activeCastSessions READ activeCastSessions NOTIFY screenStateChanged)
    Q_PROPERTY(bool playSurfaceOpen READ playSurfaceOpen NOTIFY screenStateChanged)
    Q_PROPERTY(bool hasActiveScreenOrSound READ hasActiveScreenOrSound NOTIFY screenStateChanged)
    Q_PROPERTY(QVariantMap playWindowState READ playWindowState NOTIFY screenStateChanged)
    Q_PROPERTY(bool singleWindowPlay READ singleWindowPlay NOTIFY handheldModeChanged)
    Q_PROPERTY(int playWindowWidth READ playWindowWidth CONSTANT)
    Q_PROPERTY(int playWindowHeight READ playWindowHeight CONSTANT)

  public:
    struct Deps {
        composer::MultiStreamController* controller = nullptr;
        source::DishNotifications* notifications = nullptr;
        source::UiPreferenceStore* uiPrefs = nullptr;
        std::function<bool(const QString&)> isSatellitePaired;
        std::function<bool()> isSingleWindowPlay;
        std::function<void()> onOwnershipChanged;
        std::function<void(bool)> onPlaySurfaceVisibleChanged;
    };

    explicit PlayViewModel(Deps deps, QObject* parent = nullptr);
    // Convenience constructor for unit tests exercising localized projections directly.
    explicit PlayViewModel(composer::MultiStreamController* controller,
                           source::DishNotifications* notifications = nullptr,
                           QObject* parent = nullptr);
    ~PlayViewModel() override = default;

    PlayViewModel(const PlayViewModel&) = delete;
    PlayViewModel& operator=(const PlayViewModel&) = delete;

    PlayTelemetryModel* telemetry() noexcept { return &telemetry_; }
    PlayOverlayController* overlay() noexcept { return &overlay_; }
    PlayInputViewModel* input() noexcept { return &input_; }

    QVariantList playCards() const;
    QVariantList activeCastSessions() const;
    bool playSurfaceOpen() const;
    bool hasActiveScreenOrSound() const;
    QVariantMap playWindowState() const;
    QVariantMap playTelemetryState() const;
    QString playSurfaceTitle() const;
    QString playSurfaceStatus() const;
    QString playSurfaceStats() const;
    QVariantList allAppsFor(const QString& connectionId) const;
    QVariantMap hostStreamCapabilitiesFor(const QString& connectionId) const;
    QString resolvedAutoDisplaySummary() const;
    bool singleWindowPlay() const;
    int playWindowWidth() const;
    int playWindowHeight() const;

    // ── Multi-Stream & Cast controls ─────────────────────────────────────────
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

    // ── Screen, Sound & Play Surface controls ────────────────────────────────
    Q_INVOKABLE QVariantMap screenSectionFor(const QString& connectionId) const;
    Q_INVOKABLE QString screenCastTvName(const QString& connectionId) const;
    Q_INVOKABLE bool screenCastSentBySelf(const QString& connectionId) const;
    Q_INVOKABLE void playScreenApp(const QString& connectionId, const QString& appId);
    Q_INVOKABLE void playMoonlightApp(const QString& hostUuid, const QString& appId,
                                      const QString& appName = QString());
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
    Q_INVOKABLE void raisePlayWindow();
    Q_INVOKABLE void preparePlayWindowFormat(QObject* windowObj, bool hdrRequested);
    Q_INVOKABLE void setPlayWindowIdleInhibit(QObject* windowObj, bool inhibit);
    Q_INVOKABLE QVariantMap clampedPlayWindowSize(int availableWidth, int availableHeight) const;
    Q_INVOKABLE void savePlayWindowSize(int width, int height);
    Q_INVOKABLE QString resolvePlayEscapeAction(bool confirmOpen, bool overlayOpen,
                                                bool isFullScreen) const;

    void setPlayOverlayOpen(bool open);
    void setActivePlayWindow(QObject* windowObj);

    // ── Test seam helpers (used by QmlTestAppRoot) ───────────────────────────
    void setTestPlayWindowState(const QVariantMap& state);
    void setTestMultiStreamState(const QString& connectionId, const QVariantMap& state);
    void setTestCloseAppCounter(std::function<void(const QString&, const QString&, bool)> hook);
    void setTestLeaveStreamHook(std::function<void(const QString&, bool)> hook);
    void clearTestOverrides();

  Q_SIGNALS:
    void screenStateChanged();
    void handheldModeChanged();
    void raisePlayWindowRequested();

  private:
    void setActivePlayWindow(QWindow* window);
    void onBindingsMade(const QString& connectionId, const QString& pcName,
                        const std::vector<composer::BoundPadRecord>& boundPads);
    void onSoundEndedNotice(dish::screen::SoundEndNotice notice);
    void onCastTargetUnavailable(const QString& targetName);
    void onMultiStreamError(const QString& connectionId, reducer::MultiStreamErrorKind kind,
                            const QString& fallbackDisplayId, const QString& installedVersion,
                            const QString& bundledVersion);
    void onHostSleepCompleted(const QString& connectionId, composer::HostSleepOutcome outcome);
    void onWakeTimedOut(const QString& connectionId, const QString& pcName);
    void onAdminStoppedStream(const QString& connectionId, const QString& pcName);

    Deps deps_;
    PlayTelemetryModel telemetry_;
    PlayOverlayController overlay_;
    PlayInputViewModel input_;
    QPointer<QWindow> trackedPlayWindow_;
    QMetaObject::Connection playWindowScreenConn_;

    std::optional<QVariantMap> testWindowState_;
    QHash<QString, QVariantMap> testMultiStreamStates_;
    std::function<void(const QString&, const QString&, bool)> testCloseHook_;
    std::function<void(const QString&, bool)> testLeaveStreamHook_;
};

} // namespace dish::qml
