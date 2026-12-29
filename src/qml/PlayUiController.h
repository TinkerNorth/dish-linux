// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thin QML/i18n controller for the Play surface, Multi-Stream UX, Video/Audio
// stream drawers, App Library cards, and Cast sessions:
//   - Owns the pure PlayOverlayStackState shared by BOTH Desktop ScreenPlayWindow
//     and SteamOS Gamescope inlinePlay (D-111, NAV-LIN-1..11)
//   - Localizes every Play/MultiStream/Audio/Sleep/Binding user string via tr()
//   - Projects MultiStreamController's typed structs into QVariantMap/QVariantList
//     for QML without leaking any QVariant or tr() into src/composer/ or src/source/.

#pragma once

#include "composer/MultiStreamController.h"
#include "core/reducer/PlayOverlayStack.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace dish::source {
class DishNotifications;
} // namespace dish::source

namespace dish::qml {

class PlayUiController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool chromeInteractive READ chromeInteractive NOTIFY overlayStackChanged)
    Q_PROPERTY(bool commandOverlayOpen READ commandOverlayOpen NOTIFY overlayStackChanged)
    Q_PROPERTY(
        bool commandOverlayInteractive READ commandOverlayInteractive NOTIFY overlayStackChanged)
    Q_PROPERTY(QString activeSubDrawer READ activeSubDrawer NOTIFY overlayStackChanged)
    Q_PROPERTY(QString activeConfirm READ activeConfirm NOTIFY overlayStackChanged)
    Q_PROPERTY(bool specialKeysMenuOpen READ specialKeysMenuOpen NOTIFY overlayStackChanged)
    Q_PROPERTY(bool autoHidePaused READ autoHidePaused NOTIFY overlayStackChanged)
    Q_PROPERTY(QString pendingOverlayFocus READ pendingOverlayFocus NOTIFY overlayStackChanged)

  public:
    explicit PlayUiController(composer::MultiStreamController* controller,
                              source::DishNotifications* notifications = nullptr,
                              QObject* parent = nullptr);
    ~PlayUiController() override = default;

    PlayUiController(const PlayUiController&) = delete;
    PlayUiController& operator=(const PlayUiController&) = delete;

    // ── Shared PlayOverlayStack surface (Desktop + Steam Deck inlinePlay) ────
    bool chromeInteractive() const noexcept { return overlayStack_.isChromeInteractive(); }
    bool commandOverlayOpen() const noexcept { return overlayStack_.commandOverlayOpen(); }
    bool commandOverlayInteractive() const noexcept {
        return overlayStack_.commandOverlayInteractive();
    }
    QString activeSubDrawer() const;
    QString activeConfirm() const;
    bool specialKeysMenuOpen() const noexcept { return overlayStack_.specialKeysMenuOpen(); }
    bool autoHidePaused() const noexcept { return overlayStack_.autoHideOverlayPaused(); }
    QString pendingOverlayFocus() const;
    const reducer::PlayOverlayStackState& overlayStackState() const noexcept {
        return overlayStack_;
    }

    Q_INVOKABLE void summonOverlay(const QString& focusControl = QString());
    Q_INVOKABLE void openSubDrawer(const QString& drawer, const QString& openerControl = QString());
    Q_INVOKABLE void openConfirm(const QString& confirm,
                                 const QString& openerControl = QStringLiteral("closeAppBtn"));
    Q_INVOKABLE void setSpecialKeysMenuOpen(bool open);
    Q_INVOKABLE void toggleChromeChord();
    Q_INVOKABLE QString handleBack(const QString& source, bool isFullScreen = false);
    Q_INVOKABLE QString handlePictureClick(bool pointerLocked);
    Q_INVOKABLE void dismissAll(bool focusVideo = true);
    Q_INVOKABLE QString consumePendingOverlayFocus();

    // ── Localized QVariant projections over MultiStreamController ────────────
    QVariantList playCards() const;
    QVariantList activeCastSessions() const;
    QVariantMap screenSectionFor(const QString& connectionId) const;
    QVariantMap multiStreamStateFor(const QString& connectionId) const;
    QVariantMap playWindowState() const;
    QVariantMap playTelemetryState() const;
    QVariantList allAppsFor(const QString& connectionId) const;
    QVariantMap hostStreamCapabilitiesFor(const QString& connectionId) const;

    QString playSurfaceTitle() const;
    QString playSurfaceStatus() const;
    QString playSurfaceStats() const;
    QString resolvedAutoDisplaySummary() const;

    static QString formatStatusText(const dish::screen::PlayStatus& status);
    static QString formatFixLabel(dish::screen::PlayStatusKind kind, bool& tonal);
    static QString formatFixAction(dish::screen::PlayStatusKind kind);
    static QString ctaToken(reducer::StreamCtaKind kind);

  Q_SIGNALS:
    void overlayStackChanged();
    void focusRootVideoRequested();

  private:
    void applyOverlayState(const reducer::PlayOverlayStackState& next);
    void onBindingsMade(const QString& connectionId, const QString& pcName,
                        const std::vector<composer::BoundPadRecord>& boundPads);
    void onSoundEndedNotice(dish::screen::SoundEndNotice notice);
    void onCastTargetUnavailable(const QString& targetName);
    void onMultiStreamError(const QString& connectionId, reducer::MultiStreamErrorKind kind,
                            const QString& fallbackDisplayId, const QString& installedVersion,
                            const QString& bundledVersion);
    void onHostSleepCompleted(const QString& connectionId, composer::HostSleepOutcome outcome);
    void onAdminStoppedStream(const QString& connectionId, const QString& pcName);

    composer::MultiStreamController* controller_ = nullptr;
    source::DishNotifications* notifications_ = nullptr;
    reducer::PlayOverlayStackState overlayStack_{};
};

} // namespace dish::qml
