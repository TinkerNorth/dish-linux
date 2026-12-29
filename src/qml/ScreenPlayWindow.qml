// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ScreenPlayWindow — thin D-96/D-111 dedicated desktop Play ApplicationWindow
// hosting the shared PlaySurfaceHost component. Automatically suppressed when
// App.play.singleWindowPlay is true (Gamescope / Handheld Mode mounts the exact
// same PlaySurfaceHost inline inside Main.qml).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome

ApplicationWindow {
    id: playWindow

    readonly property var stateMap: App.play.playWindowState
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
    readonly property bool overlayVisible: App.play.overlay.commandOverlayOpen
    readonly property bool anyConfirmOpen: App.play.overlay.activeConfirm !== "none"

    function handleEscapeKey() { playHost.handleBackAction("escape"); }

    property int priorVisibility: Window.Windowed
    property bool geometryReady: false
    property int normalWidth: Tokens.playWindowDefaultWidth
    property int normalHeight: Tokens.playWindowDefaultHeight
    property bool cursorIdle: false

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
            App.play.savePlayWindowSize(playWindow.normalWidth, playWindow.normalHeight);
    }

    function scheduleSizeSave() {
        if (!playWindow.geometryReady || playWindow.visibility !== Window.Windowed)
            return;
        playWindow.recordNormalSize();
        saveTimer.restart();
    }

    function noteCursorActivity() {
        playWindow.cursorIdle = false;
        if (playWindow.isFullScreen && !playHost.desktopInputActive)
            cursorHideTimer.restart();
        else
            cursorHideTimer.stop();
    }

    function openWindowed() {
        Tokens.refreshScreenReaderState();
        const availW = Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 0;
        const availH = Screen.desktopAvailableHeight > 0 ? Screen.desktopAvailableHeight : 0;
        const sz = App.play.clampedPlayWindowSize(availW, availH);
        playWindow.geometryReady = false;
        if (sz && sz.width > 0 && sz.height > 0) {
            playWindow.width = sz.width;
            playWindow.height = sz.height;
            playWindow.normalWidth = sz.width;
            playWindow.normalHeight = sz.height;
        }
        playWindow.priorVisibility = Window.Windowed;
        playWindow.cursorIdle = false;
        cursorHideTimer.stop();
        playHost.resetChrome();
        App.play.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        playWindow.showNormal();
        App.activateWindow(playWindow, "");
        playWindow.geometryReady = true;
        App.play.setPlaySurfaceVisible(playWindow.playSurfaceVisible);
        App.play.setPlayWindowIdleInhibit(playWindow, playWindow.playSurfaceVisible);
    }

    function bringToFront() {
        if (App.play.singleWindowPlay)
            return;
        if (!playWindow.visible) {
            playWindow.openWindowed();
            return;
        }
        App.activateWindow(playWindow, "");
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
        playWindow.noteCursorActivity();
    }

    function syncPlayOpenState() {
        if (App.play.singleWindowPlay) {
            if (playWindow.visible) {
                playHost.resetChrome();
                App.play.input.releasePlayPointerLock();
                App.play.setPlayWindowIdleInhibit(playWindow, false);
                playWindow.hide();
            }
            return;
        }
        if (App.play.playSurfaceOpen) {
            if (!playWindow.visible)
                playWindow.openWindowed();
        } else if (playWindow.visible) {
            saveTimer.stop();
            cursorHideTimer.stop();
            playWindow.persistSize();
            playHost.resetChrome();
            App.play.input.releasePlayPointerLock();
            App.play.setPlayWindowIdleInhibit(playWindow, false);
            playWindow.hide();
            App.play.setPlaySurfaceVisible(false);
        }
    }

    onVisibleChanged: {
        if (playWindow.visible)
            App.play.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
    }

    Timer {
        id: saveTimer
        interval: 400
        repeat: false
        onTriggered: playWindow.persistSize()
    }

    // D-96: 4 s idle cursor hide in fullscreen Game Mode only; never reveals chrome.
    Timer {
        id: cursorHideTimer
        interval: 4000
        repeat: false
        onTriggered: {
            if (playWindow.isFullScreen && !playHost.desktopInputActive
                && !App.play.overlay.chromeInteractive)
                playWindow.cursorIdle = true;
        }
    }

    onWidthChanged: playWindow.scheduleSizeSave()
    onHeightChanged: playWindow.scheduleSizeSave()
    onVisibilityChanged: {
        playWindow.scheduleSizeSave();
        playWindow.noteCursorActivity();
    }
    onPlaySurfaceVisibleChanged: {
        if (!App.play.singleWindowPlay) {
            App.play.setPlaySurfaceVisible(playWindow.playSurfaceVisible);
            App.play.setPlayWindowIdleInhibit(playWindow, playWindow.playSurfaceVisible);
        }
    }
    onActiveChanged: {
        if (playWindow.active) {
            Tokens.refreshScreenReaderState();
        } else {
            App.play.input.releaseAllPlayKeys();
            App.play.input.releasePlayPointerLock();
        }
    }

    onClosing: function (close) {
        saveTimer.stop();
        cursorHideTimer.stop();
        playWindow.persistSize();
        if (App.play.playSurfaceOpen && !App.play.singleWindowPlay) {
            close.accepted = false;
            App.play.leavePlaySurface();
        } else if (!App.play.singleWindowPlay) {
            App.play.setPlaySurfaceVisible(false);
        }
    }

    Shortcut {
        sequence: "Ctrl+W"
        enabled: playWindow.visible && !playHost.desktopInputActive
        onActivated: App.play.leavePlaySurface()
    }

    Shortcut {
        sequence: "Ctrl+Q"
        enabled: playWindow.visible && !playHost.desktopInputActive
        onActivated: playWindow.quitDishRequested()
    }

    Shortcut {
        sequence: "Ctrl+Shift+O"
        enabled: playWindow.visible
        onActivated: {
            App.play.input.releaseAllPlayKeys();
            App.play.overlay.toggleChromeChord();
        }
    }

    Connections {
        target: App.play
        function onScreenStateChanged() {
            playWindow.syncPlayOpenState();
            if (playWindow.visible)
                App.play.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        }
        function onRaisePlayWindowRequested() { playWindow.bringToFront(); }
    }
    Connections {
        target: App.streamSettings
        function onStreamSettingsChanged() {
            if (playWindow.visible)
                App.play.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        }
    }
    Connections {
        target: App
        function onHandheldModeChanged() { playWindow.syncPlayOpenState(); }
    }

    Component.onCompleted: playWindow.syncPlayOpenState()
    Component.onDestruction: {
        saveTimer.stop();
        cursorHideTimer.stop();
        playWindow.persistSize();
        App.play.input.releasePlayPointerLock();
        App.play.setPlayWindowIdleInhibit(playWindow, false);
        if (!App.play.singleWindowPlay)
            App.play.setPlaySurfaceVisible(false);
    }

    PlaySurfaceHost {
        id: playHost
        anchors.fill: parent
        inlineMode: false
        isFullScreen: playWindow.isFullScreen
        cursorIdle: playWindow.cursorIdle
        onToggleFullscreenRequested: playWindow.toggleFullscreen()
        onCursorActivity: playWindow.noteCursorActivity()
    }
}
