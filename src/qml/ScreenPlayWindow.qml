// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// ScreenPlayWindow — D-96/D-99/D-100/D-101 dedicated desktop Play window
// separate from Dish's main shell window. Automatically suppressed when
// App.singleWindowPlay is true (Gamescope / Handheld Mode pushes Play directly
// onto the single fullscreen Main window).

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
    readonly property string inputMode: App.playInputMode
    readonly property bool desktopInputActive: playWindow.inputMode === "desktop"
                                               && !playWindow.playChromeInteractive
    readonly property bool playChromeInteractive: playWindow.overlayVisible
                                                  || quickSettingsDrawer.drawerOpen
                                                  || audioStreamDrawer.drawerOpen
                                                  || rosterDrawer.drawerOpen
                                                  || destinationSheet.opened
                                                  || osk.keyboardOpen
                                                  || playWindow.anyConfirmOpen
    readonly property string displayAppName: {
        const raw = String(playWindow.stateMap.appName || "");
        if (raw.length > 0)
            return raw;
        if (playWindow.appKind === "desktop" || playWindow.appId === "desktop")
            return qsTr("Desktop");
        return "";
    }
    readonly property string stillRunningAppId: String(playWindow.stateMap.stillRunningAppId || playWindow.appId)
    readonly property string stillRunningAppName: {
        const raw = String(playWindow.stateMap.stillRunningAppName || "");
        if (raw.length > 0)
            return raw;
        return playWindow.displayAppName;
    }
    readonly property bool isFullScreen: playWindow.visibility === Window.FullScreen
    readonly property bool playSurfaceVisible: playWindow.visible
                                               && playWindow.visibility !== Window.Minimized
    readonly property bool anyConfirmOpen: closeAppConfirm.visible || forceCloseConfirm.visible
    readonly property bool overlayVisible: commandOverlay.overlayOpen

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
            App.savePlayWindowSize(playWindow.normalWidth, playWindow.normalHeight);
    }

    function scheduleSizeSave() {
        if (!playWindow.geometryReady || playWindow.visibility !== Window.Windowed)
            return;
        playWindow.recordNormalSize();
        saveTimer.restart();
    }

    function noteCursorActivity() {
        playWindow.cursorIdle = false;
        if (playWindow.isFullScreen && !playWindow.desktopInputActive)
            cursorHideTimer.restart();
        else
            cursorHideTimer.stop();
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
        playWindow.cursorIdle = false;
        cursorHideTimer.stop();
        commandOverlay.dismiss();
        quickSettingsDrawer.close();
        audioStreamDrawer.close();
        rosterDrawer.close();
        if (destinationSheet.opened)
            destinationSheet.close();
        osk.close();
        App.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        playWindow.showNormal();
        App.activateWindow(playWindow, "");
        playWindow.geometryReady = true;
        App.setPlaySurfaceVisible(playWindow.playSurfaceVisible);
        App.setPlayWindowIdleInhibit(playWindow, playWindow.playSurfaceVisible);
    }

    function bringToFront() {
        if (App.singleWindowPlay)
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

    function runSoundAction() {
        if (playWindow.pcId.length <= 0)
            return;
        const act = String(playWindow.stateMap.soundAction || playWindow.stateMap.pillSoundAction || "mute");
        if (act === "mute")
            App.setScreenSoundRoute(playWindow.pcId, "none");
        else if (act === "unmute" || act === "soundWithScreen" || act === "soundHere")
            App.setScreenSoundRoute(playWindow.pcId, "picture");
    }

    function cycleTelemetryMode() {
        const cur = App.playTelemetryHudMode;
        if (cur === "off")
            App.setPlayTelemetryHudMode("compact");
        else if (cur === "compact")
            App.setPlayTelemetryHudMode("full");
        else
            App.setPlayTelemetryHudMode("off");
    }

    function handleEscapeKey() {
        if (destinationSheet.opened) {
            destinationSheet.close();
            return;
        }
        if (rosterDrawer.drawerOpen) {
            rosterDrawer.close();
            return;
        }
        if (audioStreamDrawer.drawerOpen) {
            audioStreamDrawer.close();
            return;
        }
        if (quickSettingsDrawer.drawerOpen) {
            quickSettingsDrawer.close();
            return;
        }
        if (osk.keyboardOpen) {
            osk.close();
            return;
        }
        const action = App.resolvePlayEscapeAction(
            playWindow.anyConfirmOpen, playWindow.overlayVisible, playWindow.isFullScreen);
        if (action === "closeDialog") {
            if (forceCloseConfirm.visible)
                forceCloseConfirm.close();
            else if (closeAppConfirm.visible)
                closeAppConfirm.close();
        } else if (action === "dismissOverlay") {
            commandOverlay.dismiss();
        } else if (action === "exitFullScreen") {
            playWindow.toggleFullscreen();
        } else if (action === "summonOverlay") {
            commandOverlay.summon(true);
        }
    }

    function syncPlayOpenState() {
        if (App.singleWindowPlay) {
            if (playWindow.visible) {
                commandOverlay.dismiss();
                quickSettingsDrawer.close();
                audioStreamDrawer.close();
                rosterDrawer.close();
                if (destinationSheet.opened)
                    destinationSheet.close();
                osk.close();
                App.releasePlayPointerLock();
                App.setPlayWindowIdleInhibit(playWindow, false);
                App.setPlayChromeInteractive(false);
                playWindow.hide();
            }
            return;
        }
        if (App.playSurfaceOpen) {
            if (!playWindow.visible)
                playWindow.openWindowed();
        } else if (playWindow.visible) {
            saveTimer.stop();
            cursorHideTimer.stop();
            desktopEscHoldTimer.stop();
            playWindow.persistSize();
            commandOverlay.dismiss();
            quickSettingsDrawer.close();
            audioStreamDrawer.close();
            rosterDrawer.close();
            if (destinationSheet.opened)
                destinationSheet.close();
            osk.close();
            if (closeAppConfirm.visible)
                closeAppConfirm.close();
            if (forceCloseConfirm.visible)
                forceCloseConfirm.close();
            App.releasePlayPointerLock();
            App.setPlayWindowIdleInhibit(playWindow, false);
            App.setPlayChromeInteractive(false);
            playWindow.hide();
            App.setPlaySurfaceVisible(false);
        }
    }

    onVisibleChanged: {
        if (playWindow.visible)
            App.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
    }

    Connections {
        target: App
        function onStreamQuickSettingsChanged() {
            if (playWindow.visible)
                App.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        }
    }

    Timer {
        id: saveTimer
        interval: 400
        repeat: false
        onTriggered: playWindow.persistSize()
    }

    // D-99 Desktop Mode: holding Esc for 1.2 s summons the overlay without
    // interfering with single Esc presses inside remote apps.
    Timer {
        id: desktopEscHoldTimer
        interval: 1200
        repeat: false
        onTriggered: {
            App.releaseAllPlayKeys();
            commandOverlay.summon(true);
        }
    }

    // D-96: 4 s idle cursor hide in fullscreen Game Mode only; never reveals chrome.
    Timer {
        id: cursorHideTimer
        interval: 4000
        repeat: false
        onTriggered: {
            if (playWindow.isFullScreen && !playWindow.desktopInputActive
                && !playWindow.overlayVisible && !playWindow.anyConfirmOpen)
                playWindow.cursorIdle = true;
        }
    }

    onWidthChanged: playWindow.scheduleSizeSave()
    onHeightChanged: playWindow.scheduleSizeSave()
    onVisibilityChanged: {
        playWindow.scheduleSizeSave();
        playWindow.noteCursorActivity();
    }
    onPlayChromeInteractiveChanged: {
        if (!App.singleWindowPlay)
            App.setPlayChromeInteractive(playWindow.playChromeInteractive);
        if (playWindow.playChromeInteractive && App.pointerLocked)
            App.releasePlayPointerLock();
    }
    onPlaySurfaceVisibleChanged: {
        if (!App.singleWindowPlay) {
            App.setPlaySurfaceVisible(playWindow.playSurfaceVisible);
            App.setPlayWindowIdleInhibit(playWindow, playWindow.playSurfaceVisible);
        }
    }
    onActiveChanged: {
        if (playWindow.active) {
            Tokens.refreshScreenReaderState();
        } else {
            App.releaseAllPlayKeys();
            App.releasePlayPointerLock();
        }
    }

    onClosing: function (close) {
        saveTimer.stop();
        cursorHideTimer.stop();
        desktopEscHoldTimer.stop();
        playWindow.persistSize();
        if (App.playSurfaceOpen && !App.singleWindowPlay) {
            close.accepted = false;
            App.leavePlaySurface();
        } else if (!App.singleWindowPlay) {
            App.setPlaySurfaceVisible(false);
        }
    }

    Shortcut {
        sequence: "Ctrl+W"
        enabled: playWindow.visible && !playWindow.desktopInputActive
        onActivated: App.leavePlaySurface()
    }

    Shortcut {
        sequence: "Ctrl+Q"
        enabled: playWindow.visible && !playWindow.desktopInputActive
        onActivated: playWindow.quitDishRequested()
    }

    Shortcut {
        sequence: "Ctrl+Shift+O"
        enabled: playWindow.visible
        onActivated: {
            App.releaseAllPlayKeys();
            if (playWindow.overlayVisible)
                commandOverlay.dismiss();
            else
                commandOverlay.summon(true);
        }
    }

    Connections {
        target: App
        function onScreenStateChanged() {
            playWindow.syncPlayOpenState();
            if (playWindow.visible)
                App.preparePlayWindowFormat(playWindow, Boolean(playWindow.stateMap.hdrActive));
        }
        function onHandheldModeChanged() { playWindow.syncPlayOpenState(); }
        function onRaisePlayWindowRequested() { playWindow.bringToFront(); }
        function onPlayOverlayChordTriggered() {
            if (!playWindow.visible)
                return;
            if (playWindow.overlayVisible)
                commandOverlay.dismiss();
            else
                commandOverlay.summon(true);
        }
        function onPlayOskToggleRequested() {
            if (!playWindow.visible)
                return;
            if (osk.keyboardOpen)
                osk.close();
            else
                osk.open();
        }
        function onGamepadBack() {
            if (!playWindow.visible)
                return;
            if (playWindow.playChromeInteractive)
                playWindow.handleEscapeKey();
        }
    }

    Component.onCompleted: playWindow.syncPlayOpenState()
    Component.onDestruction: {
        saveTimer.stop();
        cursorHideTimer.stop();
        desktopEscHoldTimer.stop();
        playWindow.persistSize();
        App.releasePlayPointerLock();
        App.setPlayWindowIdleInhibit(playWindow, false);
        App.setPlayChromeInteractive(false);
        if (!App.singleWindowPlay)
            App.setPlaySurfaceVisible(false);
    }

    Item {
        id: rootItem
        anchors.fill: parent
        focus: true

        Keys.onPressed: function (event) {
            // Ctrl+Shift+O always toggles overlay regardless of mode
            if (event.key === Qt.Key_O
                && (event.modifiers & Qt.ControlModifier)
                && (event.modifiers & Qt.ShiftModifier)) {
                App.releaseAllPlayKeys();
                if (playWindow.overlayVisible)
                    commandOverlay.dismiss();
                else
                    commandOverlay.summon(true);
                event.accepted = true;
                return;
            }

            if (playWindow.desktopInputActive) {
                if (event.key === Qt.Key_Escape && !event.isAutoRepeat)
                    desktopEscHoldTimer.restart();
                App.sendPlayKeyEvent(event.key, event.modifiers, true, event.isAutoRepeat,
                                     event.nativeScanCode);
                event.accepted = true;
                return;
            }

            if (event.key === Qt.Key_F11) {
                playWindow.toggleFullscreen();
                event.accepted = true;
            } else if (event.key === Qt.Key_Escape) {
                playWindow.handleEscapeKey();
                event.accepted = true;
            } else if (event.key === Qt.Key_Tab) {
                if (!playWindow.overlayVisible) {
                    commandOverlay.summon(true);
                    event.accepted = true;
                }
            } else if (event.key === Qt.Key_Menu
                       || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))
                       || (event.key === Qt.Key_M && (event.modifiers & Qt.ControlModifier))) {
                commandOverlay.summon(true);
                event.accepted = true;
            }
        }

        Keys.onReleased: function (event) {
            if (event.key === Qt.Key_Escape)
                desktopEscHoldTimer.stop();
            if (playWindow.desktopInputActive) {
                App.sendPlayKeyEvent(event.key, event.modifiers, false, event.isAutoRepeat,
                                     event.nativeScanCode);
                event.accepted = true;
            }
        }

        ScreenPlaySurface {
            id: surface
            objectName: "playSurface"
            anchors.fill: parent
            desktopMode: playWindow.inputMode === "desktop"
            overlayOpen: playWindow.playChromeInteractive
            hideCursor: (App.pointerLocked && playWindow.desktopInputActive)
                        || (playWindow.isFullScreen
                            && !playWindow.desktopInputActive
                            && playWindow.cursorIdle
                            && !playWindow.playChromeInteractive)
            onCursorActivity: playWindow.noteCursorActivity()
            onPictureSingleClicked: {
                if (playWindow.overlayVisible)
                    commandOverlay.dismiss();
                else
                    commandOverlay.summon(false);
            }
            onSummonOverlayRequested: commandOverlay.summon(true)
            onToggleFullscreenRequested: playWindow.toggleFullscreen()
        }

        PlayTelemetryHud {
            id: telemetryHud
            objectName: "playTelemetryHud"
            anchors.left: parent.left
            anchors.leftMargin: Tokens.s8
            anchors.top: parent.top
            anchors.topMargin: playWindow.overlayVisible
                ? (Tokens.s11 + Tokens.s8 + Tokens.s4)
                : Tokens.s8
            hudEnabled: App.playTelemetryHudEnabled
            hudMode: App.playTelemetryHudMode
            overlayVisible: playWindow.overlayVisible
            stateMap: App.playTelemetryState

            Behavior on anchors.topMargin {
                NumberAnimation {
                    duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                    easing.type: Easing.OutCubic
                }
            }
        }

        PlayStatusBanner {
            id: statusBanner
            objectName: "playStatusBanner"
            anchors.top: parent.top
            anchors.topMargin: playWindow.overlayVisible
                ? (Tokens.s11 + Tokens.s8 + Tokens.s4)
                : Tokens.s8
            anchors.horizontalCenter: parent.horizontalCenter
            appStarting: Boolean(playWindow.stateMap.appStarting)
            hasFirstFrame: Boolean(playWindow.stateMap.hasFirstFrame) || surface.hasPicture
            viewerStalled: Boolean(playWindow.stateMap.viewerStalled)
            cannotCapture: Boolean(playWindow.stateMap.cannotCapture)
            closingApp: Boolean(playWindow.stateMap.closingApp)
            appStillRunning: Boolean(playWindow.stateMap.appStillRunning)
                             || Boolean(playWindow.stateMap.stillRunningTransient)
            stillRunningAppName: playWindow.stillRunningAppName
            soundFailedTransient: Boolean(playWindow.stateMap.soundFailedTransient)
            soundOffTransient: Boolean(playWindow.stateMap.soundOffTransient)
            reconfigureStatus: String(playWindow.stateMap.reconfigureStatus || "")
            reconfigureNotice: String(playWindow.stateMap.reconfigureNotice || "")

            onForceCloseRequested: forceCloseConfirm.open()
            onDismissStillRunningRequested: {
                if (playWindow.pcId.length > 0)
                    App.dismissStillRunningBanner(playWindow.pcId);
            }

            Behavior on anchors.topMargin {
                NumberAnimation {
                    duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                    easing.type: Easing.OutCubic
                }
            }
        }

        PlayCommandOverlay {
            id: commandOverlay
            objectName: "playCommandOverlay"
            anchors.fill: parent
            pcLabel: playWindow.pcLabel
            displayAppName: playWindow.displayAppName
            soundAction: String(playWindow.stateMap.soundAction
                                || playWindow.stateMap.pillSoundAction || "mute")
            showCloseApp: Boolean(playWindow.stateMap.showCloseApp)
            appStillRunning: Boolean(playWindow.stateMap.appStillRunning)
                             || Boolean(playWindow.stateMap.stillRunningTransient)
            telemetryEnabled: App.playTelemetryHudEnabled
            telemetryMode: App.playTelemetryHudMode
            isFullScreen: playWindow.isFullScreen
            confirmOpen: playWindow.anyConfirmOpen || quickSettingsDrawer.drawerOpen
                         || audioStreamDrawer.drawerOpen || rosterDrawer.drawerOpen
                         || destinationSheet.opened || osk.keyboardOpen
            screenReaderActive: Tokens.screenReaderActive
            inputMode: playWindow.inputMode
            handheldMode: App.handheldMode
            soundMuted: Boolean(playWindow.stateMap.mutedLocally || playWindow.stateMap.soundMuted)
            soundElsewhere: Boolean(playWindow.stateMap.soundElsewhere)
            activeAppId: playWindow.appId
            switchApps: playWindow.stateMap.switchApps || []
            diagnosticToken: String(playWindow.stateMap.diagnosticKind
                                    || playWindow.stateMap.diagnosticToken || "")
            supportsMultiStream: !Boolean(playWindow.stateMap.isMoonlight)
                                 && playWindow.pcId.length > 0
                                 && App.supportsMultiStream(playWindow.pcId)
            pointerLocked: App.pointerLocked
            canMoveToTv: !Boolean(playWindow.stateMap.isMoonlight) && playWindow.pcId.length > 0

            onDismissed: rootItem.forceActiveFocus(Qt.OtherFocusReason)
            onLeaveStreamRequested: {
                commandOverlay.dismiss();
                App.leavePlaySurface();
            }
            onCloseAppRequested: closeAppConfirm.open()
            onForceCloseRequested: forceCloseConfirm.open()
            onToggleTelemetryRequested: {
                playWindow.cycleTelemetryMode();
                commandOverlay.restartAutoHide();
            }
            onSoundActionRequested: {
                playWindow.runSoundAction();
                commandOverlay.restartAutoHide();
            }
            onOpenAudioStreamRequested: {
                commandOverlay.dismiss();
                quickSettingsDrawer.close();
                rosterDrawer.close();
                osk.close();
                audioStreamDrawer.open();
            }
            onToggleFullscreenRequested: {
                playWindow.toggleFullscreen();
                commandOverlay.restartAutoHide();
            }
            onToggleInputModeRequested: App.togglePlayInputMode()
            onOpenQuickSettingsRequested: {
                commandOverlay.dismiss();
                audioStreamDrawer.close();
                rosterDrawer.close();
                quickSettingsDrawer.open();
            }
            onOpenKeyboardRequested: {
                commandOverlay.dismiss();
                audioStreamDrawer.close();
                rosterDrawer.close();
                osk.open();
            }
            onSwitchAppRequested: function (targetAppId, targetAppName) {
                commandOverlay.dismiss();
                if (Boolean(playWindow.stateMap.isMoonlight))
                    App.playMoonlightApp(playWindow.pcId, targetAppId, targetAppName);
                else
                    App.playScreenApp(playWindow.pcId, targetAppId);
            }
            onSpecialKeyRequested: function (chordId) {
                App.sendPlaySpecialKey(chordId);
                commandOverlay.dismiss();
            }
            onSendGuideRequested: App.sendPlayGuideButton()
            onDiagnosticFixRequested: function (token) {
                if (token === "congestion")
                    App.lowerBitrateForCongestion();
                else if (token === "swDecode")
                    App.switchCodecToH264();
            }
            onMoveToTvRequested: {
                commandOverlay.dismiss();
                destinationSheet.openFor(playWindow.pcId, playWindow.pcLabel, "this_device", true);
            }
            onTogglePointerLockRequested: {
                commandOverlay.dismiss();
                App.togglePlayPointerLock(playWindow);
            }
            onSendClipboardRequested: App.sendPlayClipboard()
            onOpenRosterRequested: {
                commandOverlay.dismiss();
                quickSettingsDrawer.close();
                audioStreamDrawer.close();
                rosterDrawer.openFor(playWindow.pcId);
            }
        }

        PlayQuickSettingsDrawer {
            id: quickSettingsDrawer
            anchors.fill: parent
            onClosed: rootItem.forceActiveFocus(Qt.OtherFocusReason)
        }

        PlayAudioStreamDrawer {
            id: audioStreamDrawer
            objectName: "playAudioStreamDrawer"
            anchors.fill: parent
            pcId: playWindow.pcId
            appId: playWindow.appId
            stateMap: playWindow.stateMap
            onClosed: rootItem.forceActiveFocus(Qt.OtherFocusReason)
        }

        MultiStreamRosterDrawer {
            id: rosterDrawer
            objectName: "playRosterDrawer"
            anchors.fill: parent
            onClosed: rootItem.forceActiveFocus(Qt.OtherFocusReason)
        }

        PlayDestinationSheet {
            id: destinationSheet
            objectName: "playDestinationSheet"
            onClosed: rootItem.forceActiveFocus(Qt.OtherFocusReason)
        }

        OnScreenKeyboard {
            id: osk
            anchors.fill: parent
            onClosed: rootItem.forceActiveFocus(Qt.OtherFocusReason)
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        objectName: "playCloseAppConfirm"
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

    Kit.ConfirmDialog {
        id: forceCloseConfirm
        objectName: "playForceCloseConfirm"
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(playWindow.stillRunningAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(playWindow.stillRunningAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseConfirm.close();
            if (playWindow.pcId.length > 0 && playWindow.stillRunningAppId.length > 0)
                App.forceCloseScreenApp(playWindow.pcId, playWindow.stillRunningAppId);
        }
    }
}
