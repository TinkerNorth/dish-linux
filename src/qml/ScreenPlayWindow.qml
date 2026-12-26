// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ScreenPlayWindow — D-94 dedicated desktop Play window separate from Dish's
// single four-place main window. Uses native compositor server-side decorations
// (K-4), restores clamped windowed size only on Wayland (1280x720 default
// clamped to 85% work area at 16:9, 480x270 floor), hosts ScreenPlaySurface and
// auto-hiding PlayPill, toggles native fullscreen (F11 / double-click / pill
// menu), keeps Escape strictly for closing dialogs/menus or exiting fullscreen
// (never stopping a windowed picture), stops picture and attached sound on
// window close (Close / Alt+F4 / Ctrl+W), and suspends display-sleep inhibition
// while minimized while keeping picture and sound live.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import "kit" as Kit

ApplicationWindow {
    id: playWindow

    readonly property var stateMap: App.playWindowState
    readonly property string pcId: String(playWindow.stateMap.pcId || "")
    readonly property string pcLabel: String(playWindow.stateMap.pcLabel || qsTr("PC"))
    readonly property string appId: String(playWindow.stateMap.appId || "")
    readonly property string appKind: String(playWindow.stateMap.appKind || "")
    readonly property string displayAppName: {
        const raw = String(playWindow.stateMap.appName || "");
        if (raw.length > 0)
            return raw;
        if (playWindow.appKind === "desktop" || playWindow.appId === "desktop")
            return qsTr("Desktop");
        return "";
    }
    readonly property bool isFullScreen: playWindow.visibility === Window.FullScreen
    readonly property bool playSurfaceVisible: playWindow.visible
                                               && playWindow.visibility !== Window.Minimized

    property int priorVisibility: Window.Windowed
    property bool geometryReady: false
    property int normalWidth: Tokens.playWindowDefaultWidth
    property int normalHeight: Tokens.playWindowDefaultHeight

    signal quitDishRequested()

    visible: false
    transientParent: null
    color: Theme.pictureGround
    minimumWidth: Tokens.playWindowMinWidth
    minimumHeight: Tokens.playWindowMinHeight
    width: Tokens.playWindowDefaultWidth
    height: Tokens.playWindowDefaultHeight
    title: {
        const raw = String(playWindow.stateMap.title || "");
        if (raw.length > 0)
            return raw;
        return playWindow.displayAppName.length > 0
            ? qsTr("%1 · %2").arg(playWindow.displayAppName).arg(playWindow.pcLabel)
            : playWindow.pcLabel;
    }

    function recordNormalSize() {
        if (!playWindow.geometryReady || playWindow.visibility !== Window.Windowed)
            return;
        if (playWindow.width <= 0 || playWindow.height <= 0)
            return;
        playWindow.normalWidth = Math.round(playWindow.width);
        playWindow.normalHeight = Math.round(playWindow.height);
    }

    function persistSize() {
        if (!playWindow.geometryReady)
            return;
        if (playWindow.visibility === Window.Windowed)
            playWindow.recordNormalSize();
        if (playWindow.normalWidth > 0 && playWindow.normalHeight > 0)
            App.savePlayWindowSize(playWindow.normalWidth, playWindow.normalHeight);
    }

    function scheduleSizeSave() {
        if (!playWindow.geometryReady || playWindow.visibility !== Window.Windowed)
            return;
        playWindow.recordNormalSize();
        saveTimer.restart();
    }

    function openWindowed() {
        Tokens.refreshScreenReaderState();
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 0;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 0;
        const sz = App.clampedPlayWindowSize(availW, availH);
        playWindow.geometryReady = false;
        if (sz && sz.width > 0 && sz.height > 0) {
            playWindow.width = sz.width;
            playWindow.height = sz.height;
            playWindow.normalWidth = sz.width;
            playWindow.normalHeight = sz.height;
        }
        playWindow.priorVisibility = Window.Windowed;
        App.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        playWindow.showNormal();
        App.activateWindow(playWindow, "");
        playWindow.geometryReady = true;
        pill.reveal();
        App.setPlaySurfaceVisible(playWindow.playSurfaceVisible);
    }

    function bringToFront() {
        if (!playWindow.visible) {
            playWindow.openWindowed();
            return;
        }
        App.activateWindow(playWindow, "");
        pill.reveal();
    }

    function toggleFullscreen() {
        if (playWindow.isFullScreen) {
            if (playWindow.priorVisibility === Window.Maximized)
                playWindow.showMaximized();
            else
                playWindow.showNormal();
        } else {
            playWindow.persistSize();
            playWindow.priorVisibility = playWindow.visibility === Window.Maximized
                ? Window.Maximized : Window.Windowed;
            playWindow.showFullScreen();
        }
        pill.reveal();
    }

    function syncPlayOpenState() {
        if (App.playSurfaceOpen) {
            if (!playWindow.visible)
                playWindow.openWindowed();
        } else if (playWindow.visible) {
            saveTimer.stop();
            playWindow.persistSize();
            pill.closeMenu();
            if (closeAppConfirm.visible)
                closeAppConfirm.close();
            playWindow.hide();
            App.setPlaySurfaceVisible(false);
        }
    }

    Timer {
        id: saveTimer
        interval: 400
        repeat: false
        onTriggered: playWindow.persistSize()
    }

    onWidthChanged: playWindow.scheduleSizeSave()
    onHeightChanged: playWindow.scheduleSizeSave()
    onVisibilityChanged: playWindow.scheduleSizeSave()
    onPlaySurfaceVisibleChanged: App.setPlaySurfaceVisible(playWindow.playSurfaceVisible)
    onActiveChanged: {
        if (playWindow.active)
            Tokens.refreshScreenReaderState();
    }

    // Closing the Play window (Close button or Alt+F4) stops the picture and its
    // attached sound via POST /api/screen {"video":"none"} and leaves the main
    // shell window intact.
    onClosing: function (close) {
        saveTimer.stop();
        playWindow.persistSize();
        if (App.playSurfaceOpen) {
            close.accepted = false;
            App.leavePlaySurface();
        } else {
            App.setPlaySurfaceVisible(false);
        }
    }

    Shortcut {
        sequence: "Ctrl+W"
        enabled: playWindow.visible
        onActivated: App.leavePlaySurface()
    }

    Shortcut {
        sequence: "Ctrl+Q"
        enabled: playWindow.visible
        onActivated: playWindow.quitDishRequested()
    }

    Connections {
        target: App
        function onScreenStateChanged() { playWindow.syncPlayOpenState(); }
        function onRaisePlayWindowRequested() { playWindow.bringToFront(); }
    }

    Component.onCompleted: playWindow.syncPlayOpenState()
    Component.onDestruction: {
        saveTimer.stop();
        playWindow.persistSize();
        App.setPlaySurfaceVisible(false);
    }

    Item {
        id: rootItem
        anchors.fill: parent
        focus: true

        Keys.onPressed: function (event) {
            if (event.key === Qt.Key_F11) {
                playWindow.toggleFullscreen();
                event.accepted = true;
            } else if (event.key === Qt.Key_Escape) {
                if (closeAppConfirm.visible) {
                    closeAppConfirm.close();
                    event.accepted = true;
                } else if (pill.menuOpen) {
                    pill.closeMenu();
                    event.accepted = true;
                } else if (playWindow.isFullScreen) {
                    playWindow.toggleFullscreen();
                    event.accepted = true;
                }
                // Windowed Escape never closes the Play window or stops the picture (D-94).
            } else if (event.key === Qt.Key_Tab) {
                pill.reveal();
            } else if (event.key === Qt.Key_Menu
                       || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))
                       || (event.key === Qt.Key_M && (event.modifiers & Qt.ControlModifier))) {
                pill.openMenu();
                event.accepted = true;
            }
        }

        ScreenPlaySurface {
            id: surface
            anchors.fill: parent
            hideCursor: playWindow.isFullScreen && !pill.pillVisible && !closeAppConfirm.visible
            onPointerActivity: pill.reveal()
            onToggleFullscreenRequested: playWindow.toggleFullscreen()
        }

        PlayPill {
            id: pill
            anchors.top: parent.top
            anchors.topMargin: Tokens.s8
            anchors.horizontalCenter: parent.horizontalCenter
            pcLabel: playWindow.pcLabel
            appStarting: Boolean(playWindow.stateMap.appStarting)
            hasFirstFrame: Boolean(playWindow.stateMap.hasFirstFrame) || surface.hasPicture
            viewerStalled: Boolean(playWindow.stateMap.viewerStalled)
            cannotCapture: Boolean(playWindow.stateMap.cannotCapture)
            closingApp: Boolean(playWindow.stateMap.closingApp)
            stillRunningTransient: Boolean(playWindow.stateMap.stillRunningTransient)
            soundFailedTransient: Boolean(playWindow.stateMap.soundFailedTransient)
            soundOffTransient: Boolean(playWindow.stateMap.soundOffTransient)
            soundAction: String(playWindow.stateMap.pillSoundAction || "none")
            pictureFigures: App.playSurfaceStats
            isFullScreen: playWindow.isFullScreen
            showCloseApp: Boolean(playWindow.stateMap.showCloseApp)
            screenReaderActive: Tokens.screenReaderActive

            onSoundWithScreenRequested: {
                if (playWindow.pcId.length > 0)
                    App.setScreenSoundRoute(playWindow.pcId, "picture");
            }
            onSoundHereRequested: {
                if (playWindow.pcId.length > 0)
                    App.setScreenSoundRoute(playWindow.pcId, "picture");
            }
            onToggleFullscreenRequested: playWindow.toggleFullscreen()
            onCloseAppRequested: closeAppConfirm.open()
            onStopRequested: App.leavePlaySurface()
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(playWindow.displayAppName)
        bodyText: qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
                  + "\n\n"
                  + qsTr("The picture stops on every device when it has closed.")
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (playWindow.pcId.length > 0 && playWindow.appId.length > 0)
                App.closeScreenApp(playWindow.pcId, playWindow.appId);
        }
    }
}
