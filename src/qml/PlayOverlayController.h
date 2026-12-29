// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the pure PlayOverlayStackState shared by both desktop ScreenPlayWindow
// and SteamOS Gamescope inlinePlay (D-111). Exposed at `App.play.overlay`.

#pragma once

#include "core/reducer/PlayOverlayStack.h"

#include <QObject>
#include <QString>

namespace dish::qml {

class PlayOverlayController : public QObject {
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
    explicit PlayOverlayController(QObject* parent = nullptr);
    ~PlayOverlayController() override = default;

    PlayOverlayController(const PlayOverlayController&) = delete;
    PlayOverlayController& operator=(const PlayOverlayController&) = delete;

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

  Q_SIGNALS:
    void overlayStackChanged();
    void focusRootVideoRequested();

  private:
    void applyOverlayState(const reducer::PlayOverlayStackState& next);

    reducer::PlayOverlayStackState overlayStack_{};
};

} // namespace dish::qml
