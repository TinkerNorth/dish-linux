// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlaySurfaceHost — single unified Play chrome and input surface shared by
// BOTH Desktop ScreenPlayWindow and SteamOS Gamescope Main.qml inlinePlay.
// All overlay/drawer/dialog transitions flow strictly through App.play
// (PlayOverlayStack) so Escape, Gamepad B, Mouse Back, Ctrl+Shift+O, and
// gamepad chords behave identically on Desktop and Steam Deck.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import "kit" as Kit

FocusScope {
    id: host
    focus: true

    property bool isFullScreen: false
    property bool inlineMode: false
    property bool cursorIdle: false

    readonly property var stateMap: App.playWindowState
    readonly property string pcId: String(host.stateMap.pcId || "")
    readonly property string pcLabel: String(host.stateMap.pcLabel || qsTr("PC"))
    readonly property string appId: String(host.stateMap.appId || "")
    readonly property string appKind: String(host.stateMap.appKind || "")
    readonly property int viewerCount: Number(host.stateMap.viewerCount || 0)
    readonly property string inputMode: App.playInputMode
    readonly property bool playChromeInteractive: App.play.chromeInteractive
    readonly property bool overlayVisible: App.play.commandOverlayOpen
    readonly property bool desktopInputActive: (host.inputMode === "desktop" || App.pointerLocked)
                                               && !host.playChromeInteractive
    readonly property string displayAppName: {
        const raw = String(host.stateMap.appName || "");
        if (raw.length > 0)
            return raw;
        if (host.appKind === "desktop" || host.appId === "desktop")
            return qsTr("Desktop");
        return "";
    }
    readonly property string stillRunningAppId: String(host.stateMap.stillRunningAppId || host.appId)
    readonly property string stillRunningAppName: {
        const raw = String(host.stateMap.stillRunningAppName || "");
        return raw.length > 0 ? raw : host.displayAppName;
    }

    signal toggleFullscreenRequested()
    signal cursorActivity()
    signal desktopInputActiveUpdated(bool active)

    onDesktopInputActiveChanged: host.desktopInputActiveUpdated(host.desktopInputActive)

    function runSoundAction() {
        if (host.pcId.length <= 0)
            return;
        const act = String(host.stateMap.soundAction || host.stateMap.pillSoundAction || "mute");
        if (act === "mute")
            App.setScreenSoundRoute(host.pcId, "none");
        else if (act === "unmute" || act === "soundWithScreen" || act === "soundHere")
            App.setScreenSoundRoute(host.pcId, "picture");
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

    function handleBackAction(source) {
        if (App.play.specialKeysMenuOpen) {
            commandOverlay.closeSubMenu();
            App.play.setSpecialKeysMenuOpen(false);
            return;
        }
        const eff = App.play.handleBack(source, host.isFullScreen);
        if (eff === "exitFullScreen")
            host.toggleFullscreenRequested();
        else if (eff === "poppedToOverlay")
            commandOverlay.focusControl(App.play.consumePendingOverlayFocus());
        else if (eff === "poppedToVideo")
            host.forceActiveFocus(Qt.OtherFocusReason);
    }

    function syncStackChrome() {
        if (App.play.chromeInteractive && App.pointerLocked)
            App.releasePlayPointerLock();

        const drawer = App.play.activeSubDrawer;
        if (drawer === "videoStream") {
            if (!quickSettingsDrawer.drawerOpen)
                quickSettingsDrawer.open();
        } else if (quickSettingsDrawer.drawerOpen) {
            quickSettingsDrawer.close();
        }

        if (drawer === "audioStream") {
            if (!audioStreamDrawer.drawerOpen)
                audioStreamDrawer.open();
        } else if (audioStreamDrawer.drawerOpen) {
            audioStreamDrawer.close();
        }

        if (drawer === "roster") {
            if (!rosterDrawer.drawerOpen)
                rosterDrawer.openFor(host.pcId);
        } else if (rosterDrawer.drawerOpen) {
            rosterDrawer.close();
        }

        if (drawer === "destination") {
            if (!destinationSheet.opened)
                destinationSheet.openFor(host.pcId, host.pcLabel, "this_device", true);
        } else if (destinationSheet.opened) {
            destinationSheet.close();
        }

        if (drawer === "virtualKeyboard") {
            if (!osk.keyboardOpen)
                osk.open();
        } else if (osk.keyboardOpen) {
            osk.close();
        }

        const confirm = App.play.activeConfirm;
        if (confirm === "closeApp") {
            if (!closeAppConfirm.visible)
                closeAppConfirm.open();
        } else if (closeAppConfirm.visible) {
            closeAppConfirm.close();
        }

        if (confirm === "forceClose") {
            if (!forceCloseConfirm.visible)
                forceCloseConfirm.open();
        } else if (forceCloseConfirm.visible) {
            forceCloseConfirm.close();
        }

        if (!App.play.specialKeysMenuOpen)
            commandOverlay.closeSubMenu();

        if (App.play.commandOverlayInteractive) {
            const tok = App.play.consumePendingOverlayFocus();
            commandOverlay.focusControl(tok);
        }
    }

    function resetChrome() {
        desktopEscHoldTimer.stop();
        App.play.dismissAll(false);
        host.syncStackChrome();
    }

    Component.onCompleted: {
        Qt.callLater(function () {
            host.desktopInputActiveUpdated(host.desktopInputActive);
            host.syncStackChrome();
        });
        if (host.inlineMode && host.Window.window)
            App.preparePlayWindowFormat(host.Window.window, Boolean(host.stateMap.hdrActive));
    }

    Component.onDestruction: {
        desktopEscHoldTimer.stop();
        if (host.inlineMode && host.Window.window)
            App.preparePlayWindowFormat(host.Window.window, false);
    }

    // D-99 Desktop Mode: holding Esc for 1.2 s summons the overlay without
    // interfering with single Esc presses inside remote apps.
    Timer {
        id: desktopEscHoldTimer
        interval: 1200
        repeat: false
        onTriggered: {
            App.releaseAllPlayKeys();
            App.play.summonOverlay("");
        }
    }

    Connections {
        target: App.play
        function onOverlayStackChanged() { host.syncStackChrome(); }
        function onFocusRootVideoRequested() { host.forceActiveFocus(Qt.OtherFocusReason); }
    }

    Connections {
        target: App
        function onScreenStateChanged() {
            if (host.inlineMode && host.Window.window)
                App.preparePlayWindowFormat(host.Window.window, Boolean(host.stateMap.hdrActive));
        }
        function onStreamQuickSettingsChanged() {
            if (host.inlineMode && host.Window.window)
                App.preparePlayWindowFormat(host.Window.window, Boolean(host.stateMap.hdrActive));
        }
        function onPlayOverlayChordTriggered() {
            if (!host.visible)
                return;
            App.releaseAllPlayKeys();
            App.play.toggleChromeChord();
        }
        function onPlayOskToggleRequested() {
            if (!host.visible)
                return;
            if (App.play.activeSubDrawer === "virtualKeyboard")
                host.handleBackAction("drawerDone");
            else
                App.play.openSubDrawer("virtualKeyboard", "keyboardBtn");
        }
        function onGamepadBack() {
            if (!host.visible)
                return;
            if (App.play.chromeInteractive)
                host.handleBackAction("gamepadB");
        }
    }

    TapHandler {
        acceptedButtons: Qt.BackButton
        enabled: host.visible && App.play.chromeInteractive
        onTapped: host.handleBackAction("mouseBack")
    }

    Keys.onPressed: function (event) {
        if (event.key === Qt.Key_O
            && (event.modifiers & Qt.ControlModifier)
            && (event.modifiers & Qt.ShiftModifier)) {
            App.releaseAllPlayKeys();
            App.play.toggleChromeChord();
            event.accepted = true;
            return;
        }

        if (host.desktopInputActive) {
            if (event.key === Qt.Key_Escape && !event.isAutoRepeat)
                desktopEscHoldTimer.restart();
            App.sendPlayKeyEvent(event.key, event.modifiers, true, event.isAutoRepeat,
                                 event.nativeScanCode);
            event.accepted = true;
            return;
        }

        if (event.key === Qt.Key_F11 && !host.inlineMode) {
            host.toggleFullscreenRequested();
            event.accepted = true;
        } else if (event.key === Qt.Key_Escape) {
            host.handleBackAction("escape");
            event.accepted = true;
        } else if (event.key === Qt.Key_Tab && !App.play.chromeInteractive) {
            App.play.summonOverlay("");
            event.accepted = true;
        } else if (event.key === Qt.Key_Menu
                   || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))
                   || (event.key === Qt.Key_M && (event.modifiers & Qt.ControlModifier))) {
            App.play.summonOverlay("");
            event.accepted = true;
        }
    }

    Keys.onReleased: function (event) {
        if (event.key === Qt.Key_Escape)
            desktopEscHoldTimer.stop();
        if (host.desktopInputActive) {
            App.sendPlayKeyEvent(event.key, event.modifiers, false, event.isAutoRepeat,
                                 event.nativeScanCode);
            event.accepted = true;
        }
    }

    ScreenPlaySurface {
        id: surface
        objectName: "playSurface"
        anchors.fill: parent
        desktopMode: host.inputMode === "desktop"
        overlayOpen: host.playChromeInteractive
        hideCursor: (App.pointerLocked && host.desktopInputActive)
                    || (host.inlineMode
                        ? (!host.desktopInputActive && !host.playChromeInteractive)
                        : (host.isFullScreen
                           && !host.desktopInputActive
                           && host.cursorIdle
                           && !host.playChromeInteractive))
        onCursorActivity: host.cursorActivity()
        onPictureSingleClicked: {
            if (App.pointerLocked)
                return;
            if (App.play.activeSubDrawer !== "none" || App.play.specialKeysMenuOpen) {
                const eff = App.play.handlePictureClick(false);
                if (eff === "poppedToOverlay")
                    commandOverlay.focusControl(App.play.consumePendingOverlayFocus());
            } else if (App.play.commandOverlayOpen) {
                App.play.dismissAll(true);
            } else {
                App.play.summonOverlay("");
            }
        }
        onSummonOverlayRequested: App.play.summonOverlay("")
        onToggleFullscreenRequested: {
            if (!host.inlineMode)
                host.toggleFullscreenRequested();
        }
    }

    PlayTelemetryHud {
        id: telemetryHud
        objectName: "playTelemetryHud"
        anchors.left: parent.left
        anchors.leftMargin: Tokens.s8
        anchors.top: parent.top
        anchors.topMargin: host.overlayVisible
            ? (Tokens.s11 + Tokens.s8 + Tokens.s4)
            : Tokens.s8
        hudEnabled: App.playTelemetryHudEnabled
        hudMode: App.playTelemetryHudMode
        overlayVisible: host.overlayVisible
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
        anchors.topMargin: host.overlayVisible
            ? (Tokens.s11 + Tokens.s8 + Tokens.s4)
            : Tokens.s8
        anchors.horizontalCenter: parent.horizontalCenter
        appStarting: Boolean(host.stateMap.appStarting)
        hasFirstFrame: Boolean(host.stateMap.hasFirstFrame) || surface.hasPicture
        viewerStalled: Boolean(host.stateMap.viewerStalled)
        cannotCapture: Boolean(host.stateMap.cannotCapture)
        closingApp: Boolean(host.stateMap.closingApp)
        appStillRunning: Boolean(host.stateMap.appStillRunning)
                         || Boolean(host.stateMap.stillRunningTransient)
        stillRunningAppName: host.stillRunningAppName
        soundFailedTransient: Boolean(host.stateMap.soundFailedTransient)
        soundOffTransient: Boolean(host.stateMap.soundOffTransient)
        reconfigureStatus: String(host.stateMap.reconfigureStatus || "")
        reconfigureNotice: String(host.stateMap.reconfigureNotice || "")

        onForceCloseRequested: App.play.openConfirm("forceClose", "closeAppBtn")
        onDismissStillRunningRequested: {
            if (host.pcId.length > 0)
                App.dismissStillRunningBanner(host.pcId);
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
        overlayOpen: App.play.commandOverlayOpen
        autoHidePaused: App.play.autoHidePaused
        pcLabel: host.pcLabel
        displayAppName: host.displayAppName
        soundAction: String(host.stateMap.soundAction
                            || host.stateMap.pillSoundAction || "audioStream")
        showCloseApp: Boolean(host.stateMap.showCloseApp)
        appStillRunning: Boolean(host.stateMap.appStillRunning)
                         || Boolean(host.stateMap.stillRunningTransient)
        telemetryEnabled: App.playTelemetryHudEnabled
        telemetryMode: App.playTelemetryHudMode
        isFullScreen: host.isFullScreen
        confirmOpen: App.play.autoHidePaused
        screenReaderActive: Tokens.screenReaderActive
        inputMode: host.inputMode
        handheldMode: host.inlineMode || App.handheldMode
        soundMuted: Boolean(host.stateMap.mutedLocally || host.stateMap.soundMuted)
        soundElsewhere: Boolean(host.stateMap.soundElsewhere)
        activeAppId: host.appId
        switchApps: host.stateMap.switchApps || []
        diagnosticToken: String(host.stateMap.diagnosticKind
                                || host.stateMap.diagnosticToken || "")
        supportsMultiStream: !Boolean(host.stateMap.isMoonlight)
                             && host.pcId.length > 0
                             && App.supportsMultiStream(host.pcId)
        pointerLocked: App.pointerLocked
        canMoveToTv: !Boolean(host.stateMap.isMoonlight) && host.pcId.length > 0

        onSpecialKeysMenuOpenChanged: function (open) { App.play.setSpecialKeysMenuOpen(open); }
        onDismissed: App.play.dismissAll(true)
        onLeaveStreamRequested: {
            App.play.dismissAll(false);
            App.leavePlaySurface();
        }
        onCloseAppRequested: App.play.openConfirm("closeApp", "closeAppBtn")
        onForceCloseRequested: App.play.openConfirm("forceClose", "closeAppBtn")
        onToggleTelemetryRequested: {
            host.cycleTelemetryMode();
            commandOverlay.restartAutoHide();
        }
        onSoundActionRequested: {
            host.runSoundAction();
            commandOverlay.restartAutoHide();
        }
        onOpenAudioStreamRequested: App.play.openSubDrawer("audioStream", "soundBtn")
        onToggleFullscreenRequested: {
            if (!host.inlineMode)
                host.toggleFullscreenRequested();
            commandOverlay.restartAutoHide();
        }
        onToggleInputModeRequested: App.togglePlayInputMode()
        onOpenQuickSettingsRequested: App.play.openSubDrawer("videoStream", "videoBtn")
        onOpenKeyboardRequested: App.play.openSubDrawer("virtualKeyboard", "keyboardBtn")
        onSwitchAppRequested: function (targetAppId, targetAppName) {
            App.play.dismissAll(true);
            if (Boolean(host.stateMap.isMoonlight))
                App.playMoonlightApp(host.pcId, targetAppId, targetAppName);
            else
                App.playScreenApp(host.pcId, targetAppId);
        }
        onSpecialKeyRequested: function (chordId) {
            App.sendPlaySpecialKey(chordId);
            App.play.dismissAll(true);
        }
        onSendGuideRequested: App.sendPlayGuideButton()
        onDiagnosticFixRequested: function (token) {
            if (token === "congestion")
                App.lowerBitrateForCongestion();
            else if (token === "swDecode")
                App.switchCodecToH264();
        }
        onMoveToTvRequested: App.play.openSubDrawer("destination", "destinationBtn")
        onTogglePointerLockRequested: {
            App.play.dismissAll(true);
            App.togglePlayPointerLock(host.Window.window);
        }
        onSendClipboardRequested: App.sendPlayClipboard()
        onOpenRosterRequested: App.play.openSubDrawer("roster", "rosterBtn")
    }

    PlayQuickSettingsDrawer {
        id: quickSettingsDrawer
        objectName: "playQuickSettingsDrawer"
        anchors.fill: parent
        onClosed: {
            if (App.play.activeSubDrawer === "videoStream")
                host.handleBackAction("drawerDone");
        }
    }

    PlayAudioStreamDrawer {
        id: audioStreamDrawer
        objectName: "playAudioStreamDrawer"
        anchors.fill: parent
        pcId: host.pcId
        appId: host.appId
        stateMap: host.stateMap
        onClosed: {
            if (App.play.activeSubDrawer === "audioStream")
                host.handleBackAction("drawerDone");
        }
    }

    MultiStreamRosterDrawer {
        id: rosterDrawer
        objectName: "playRosterDrawer"
        anchors.fill: parent
        onClosed: {
            if (App.play.activeSubDrawer === "roster")
                host.handleBackAction("drawerDone");
        }
    }

    PlayDestinationSheet {
        id: destinationSheet
        objectName: "playDestinationSheet"
        onClosed: {
            if (App.play.activeSubDrawer === "destination")
                host.handleBackAction("drawerDone");
        }
    }

    OnScreenKeyboard {
        id: osk
        objectName: "playOnScreenKeyboard"
        anchors.fill: parent
        onClosed: {
            if (App.play.activeSubDrawer === "virtualKeyboard")
                host.handleBackAction("drawerDone");
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        objectName: "playCloseAppConfirm"
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(host.displayAppName)
        bodyText: host.viewerCount > 1
            ? qsTr("Closes %1 for all %n viewers. Unsaved progress may be lost.",
                   "", host.viewerCount).arg(host.displayAppName)
            : (qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
               + "\n\n"
               + qsTr("The picture stops on every device when it has closed."))
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            App.play.dismissAll(true);
            if (host.pcId.length > 0 && host.appId.length > 0)
                App.closeScreenApp(host.pcId, host.appId);
        }
        onClosed: {
            if (App.play.activeConfirm === "closeApp")
                host.handleBackAction("drawerDone");
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseConfirm
        objectName: "playForceCloseConfirm"
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(host.stillRunningAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(host.stillRunningAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            App.play.dismissAll(true);
            if (host.pcId.length > 0 && host.stillRunningAppId.length > 0)
                App.forceCloseScreenApp(host.pcId, host.stillRunningAppId);
        }
        onClosed: {
            if (App.play.activeConfirm === "forceClose")
                host.handleBackAction("drawerDone");
        }
    }
}
