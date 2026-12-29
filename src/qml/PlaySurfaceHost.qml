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

    readonly property var stateMap: App.play.playWindowState
    readonly property string pcId: String(host.stateMap.pcId || "")
    readonly property string pcLabel: String(host.stateMap.pcLabel || qsTr("PC"))
    readonly property string appId: String(host.stateMap.appId || "")
    readonly property string appKind: String(host.stateMap.appKind || "")
    readonly property int viewerCount: Number(host.stateMap.viewerCount || 0)
    readonly property string inputMode: App.play.input.playInputMode
    readonly property bool playChromeInteractive: App.play.overlay.chromeInteractive
    readonly property bool overlayVisible: App.play.overlay.commandOverlayOpen
    readonly property bool desktopInputActive: (host.inputMode === "desktop" || App.play.input.pointerLocked)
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
            App.play.setScreenSoundRoute(host.pcId, "none");
        else if (act === "unmute" || act === "soundWithScreen" || act === "soundHere")
            App.play.setScreenSoundRoute(host.pcId, "picture");
    }

    function cycleTelemetryMode() {
        const cur = App.settings.playTelemetryHudMode;
        if (cur === "off")
            App.settings.setPlayTelemetryHudMode("compact");
        else if (cur === "compact")
            App.settings.setPlayTelemetryHudMode("full");
        else
            App.settings.setPlayTelemetryHudMode("off");
    }

    function handleBackAction(source) {
        if (App.play.overlay.specialKeysMenuOpen) {
            commandOverlay.closeSubMenu();
            App.play.overlay.setSpecialKeysMenuOpen(false);
            return;
        }
        const eff = App.play.overlay.handleBack(source, host.isFullScreen);
        if (eff === "exitFullScreen")
            host.toggleFullscreenRequested();
        else if (eff === "poppedToVideo")
            host.forceActiveFocus(Qt.OtherFocusReason);
    }

    function syncStackChrome() {
        if (App.play.overlay.chromeInteractive && App.play.input.pointerLocked)
            App.play.input.releasePlayPointerLock();

        const drawer = App.play.overlay.activeSubDrawer;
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

        const confirm = App.play.overlay.activeConfirm;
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

        if (!App.play.overlay.specialKeysMenuOpen)
            commandOverlay.closeSubMenu();

        if (App.play.overlay.commandOverlayInteractive) {
            const tok = App.play.overlay.consumePendingOverlayFocus();
            Qt.callLater(function () {
                if (App.play.overlay.commandOverlayInteractive)
                    commandOverlay.focusControl(tok);
            });
        }
    }

    function resetChrome() {
        desktopEscHoldTimer.stop();
        App.play.overlay.dismissAll(false);
        host.syncStackChrome();
    }

    Component.onCompleted: {
        Qt.callLater(function () {
            host.desktopInputActiveUpdated(host.desktopInputActive);
            host.syncStackChrome();
        });
        if (host.inlineMode && host.Window.window)
            App.play.preparePlayWindowFormat(host.Window.window, Boolean(host.stateMap.hdrActive));
    }

    Component.onDestruction: {
        desktopEscHoldTimer.stop();
        if (host.inlineMode && host.Window.window)
            App.play.preparePlayWindowFormat(host.Window.window, false);
    }

    // D-99 Desktop Mode: holding Esc for 1.2 s summons the overlay without
    // interfering with single Esc presses inside remote apps.
    Timer {
        id: desktopEscHoldTimer
        interval: 1200
        repeat: false
        onTriggered: {
            App.play.input.releaseAllPlayKeys();
            App.play.overlay.summonOverlay("");
        }
    }

    Connections {
        target: App.play.overlay
        function onOverlayStackChanged() { host.syncStackChrome(); }
        function onFocusRootVideoRequested() { host.forceActiveFocus(Qt.OtherFocusReason); }
    }

    function syncInlineFormat() {
        if (host.inlineMode && host.Window.window)
            App.play.preparePlayWindowFormat(host.Window.window, Boolean(host.stateMap.hdrActive));
    }
    Connections { target: App.play; function onScreenStateChanged() { host.syncInlineFormat(); } }
    Connections { target: App.streamSettings; function onStreamSettingsChanged() { host.syncInlineFormat(); } }
    Connections {
        target: App
        function onPlayOverlayChordTriggered() {
            if (!host.visible)
                return;
            App.play.input.releaseAllPlayKeys();
            App.play.overlay.toggleChromeChord();
        }
        function onPlayOskToggleRequested() {
            if (!host.visible)
                return;
            if (App.play.overlay.activeSubDrawer === "virtualKeyboard")
                host.handleBackAction("drawerDone");
            else
                App.play.overlay.openSubDrawer("virtualKeyboard", "keyboardBtn");
        }
        function onGamepadBack() {
            if (!host.visible)
                return;
            if (App.play.overlay.chromeInteractive)
                host.handleBackAction("gamepadB");
        }
    }

    TapHandler {
        acceptedButtons: Qt.BackButton
        enabled: host.visible && App.play.overlay.chromeInteractive
        onTapped: host.handleBackAction("mouseBack")
    }

    Keys.onPressed: function (event) {
        if (event.key === Qt.Key_O
            && (event.modifiers & Qt.ControlModifier)
            && (event.modifiers & Qt.ShiftModifier)) {
            App.play.input.releaseAllPlayKeys();
            App.play.overlay.toggleChromeChord();
            event.accepted = true;
            return;
        }

        if (host.desktopInputActive) {
            if (event.key === Qt.Key_Escape && !event.isAutoRepeat)
                desktopEscHoldTimer.restart();
            App.play.input.sendPlayKeyEvent(event.key, event.modifiers, true, event.isAutoRepeat,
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
        } else if (event.key === Qt.Key_Tab && !App.play.overlay.chromeInteractive) {
            App.play.overlay.summonOverlay("");
            event.accepted = true;
        } else if (event.key === Qt.Key_Menu
                   || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))
                   || (event.key === Qt.Key_M && (event.modifiers & Qt.ControlModifier))) {
            App.play.overlay.summonOverlay("");
            event.accepted = true;
        }
    }

    Keys.onReleased: function (event) {
        if (event.key === Qt.Key_Escape)
            desktopEscHoldTimer.stop();
        if (host.desktopInputActive) {
            App.play.input.sendPlayKeyEvent(event.key, event.modifiers, false, event.isAutoRepeat,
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
        hideCursor: (App.play.input.pointerLocked && host.desktopInputActive)
                    || (host.inlineMode
                        ? (!host.desktopInputActive && !host.playChromeInteractive)
                        : (host.isFullScreen
                           && !host.desktopInputActive
                           && host.cursorIdle
                           && !host.playChromeInteractive))
        onCursorActivity: host.cursorActivity()
        onPictureSingleClicked: {
            if (App.play.input.pointerLocked)
                return;
            if (App.play.overlay.activeSubDrawer !== "none" || App.play.overlay.specialKeysMenuOpen) {
                App.play.overlay.handlePictureClick(false);
            } else if (App.play.overlay.commandOverlayOpen) {
                App.play.overlay.dismissAll(true);
            } else {
                App.play.overlay.summonOverlay("");
            }
        }
        onSummonOverlayRequested: App.play.overlay.summonOverlay("")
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
        hudEnabled: App.settings.playTelemetryHudEnabled
        hudMode: App.settings.playTelemetryHudMode
        overlayVisible: host.overlayVisible
        stateMap: App.play.telemetry.state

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

        onForceCloseRequested: App.play.overlay.openConfirm("forceClose", "closeAppBtn")
        onDismissStillRunningRequested: {
            if (host.pcId.length > 0)
                App.play.dismissStillRunningBanner(host.pcId);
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
        overlayOpen: App.play.overlay.commandOverlayOpen
        autoHidePaused: App.play.overlay.autoHidePaused
        pcLabel: host.pcLabel
        displayAppName: host.displayAppName
        soundAction: String(host.stateMap.soundAction
                            || host.stateMap.pillSoundAction || "audioStream")
        showCloseApp: Boolean(host.stateMap.showCloseApp)
        appStillRunning: Boolean(host.stateMap.appStillRunning)
                         || Boolean(host.stateMap.stillRunningTransient)
        telemetryEnabled: App.settings.playTelemetryHudEnabled
        telemetryMode: App.settings.playTelemetryHudMode
        isFullScreen: host.isFullScreen
        confirmOpen: App.play.overlay.autoHidePaused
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
                             && App.play.supportsMultiStream(host.pcId)
        pointerLocked: App.play.input.pointerLocked
        canMoveToTv: !Boolean(host.stateMap.isMoonlight) && host.pcId.length > 0

        onSpecialKeysMenuOpenChanged: function (open) { App.play.overlay.setSpecialKeysMenuOpen(open); }
        onDismissed: App.play.overlay.dismissAll(true)
        onLeaveStreamRequested: {
            App.play.overlay.dismissAll(false);
            App.play.leavePlaySurface();
        }
        onCloseAppRequested: App.play.overlay.openConfirm("closeApp", "closeAppBtn")
        onForceCloseRequested: App.play.overlay.openConfirm("forceClose", "closeAppBtn")
        onToggleTelemetryRequested: {
            host.cycleTelemetryMode();
            commandOverlay.restartAutoHide();
        }
        onSoundActionRequested: {
            host.runSoundAction();
            commandOverlay.restartAutoHide();
        }
        onOpenAudioStreamRequested: App.play.overlay.openSubDrawer("audioStream", "soundBtn")
        onToggleFullscreenRequested: {
            if (!host.inlineMode)
                host.toggleFullscreenRequested();
            commandOverlay.restartAutoHide();
        }
        onToggleInputModeRequested: App.play.input.togglePlayInputMode()
        onOpenQuickSettingsRequested: App.play.overlay.openSubDrawer("videoStream", "videoBtn")
        onOpenKeyboardRequested: App.play.overlay.openSubDrawer("virtualKeyboard", "keyboardBtn")
        onSwitchAppRequested: function (targetAppId, targetAppName) {
            App.play.overlay.dismissAll(true);
            if (Boolean(host.stateMap.isMoonlight))
                App.play.playMoonlightApp(host.pcId, targetAppId, targetAppName);
            else
                App.play.playScreenApp(host.pcId, targetAppId);
        }
        onSpecialKeyRequested: function (chordId) {
            App.play.input.sendPlaySpecialKey(chordId);
            App.play.overlay.dismissAll(true);
        }
        onSendGuideRequested: App.play.input.sendPlayGuideButton()
        onDiagnosticFixRequested: function (token) {
            if (token === "congestion")
                App.streamSettings.lowerBitrateForCongestion();
            else if (token === "swDecode")
                App.streamSettings.switchCodecToH264();
        }
        onMoveToTvRequested: App.play.overlay.openSubDrawer("destination", "destinationBtn")
        onTogglePointerLockRequested: {
            App.play.overlay.dismissAll(true);
            App.play.input.togglePlayPointerLock(host.Window.window);
        }
        onSendClipboardRequested: App.play.input.sendPlayClipboard()
        onOpenRosterRequested: App.play.overlay.openSubDrawer("roster", "rosterBtn")
    }

    PlayQuickSettingsDrawer {
        id: quickSettingsDrawer
        objectName: "playQuickSettingsDrawer"
        anchors.fill: parent
        onClosed: {
            if (App.play.overlay.activeSubDrawer === "videoStream")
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
            if (App.play.overlay.activeSubDrawer === "audioStream")
                host.handleBackAction("drawerDone");
        }
    }

    MultiStreamRosterDrawer {
        id: rosterDrawer
        objectName: "playRosterDrawer"
        anchors.fill: parent
        onClosed: {
            if (App.play.overlay.activeSubDrawer === "roster")
                host.handleBackAction("drawerDone");
        }
    }

    PlayDestinationSheet {
        id: destinationSheet
        objectName: "playDestinationSheet"
        onClosed: {
            if (App.play.overlay.activeSubDrawer === "destination")
                host.handleBackAction("drawerDone");
        }
    }

    OnScreenKeyboard {
        id: osk
        objectName: "playOnScreenKeyboard"
        anchors.fill: parent
        onClosed: {
            if (App.play.overlay.activeSubDrawer === "virtualKeyboard")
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
            App.play.overlay.dismissAll(true);
            if (host.pcId.length > 0 && host.appId.length > 0)
                App.play.closeScreenApp(host.pcId, host.appId);
        }
        onClosed: {
            if (App.play.overlay.activeConfirm === "closeApp")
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
            App.play.overlay.dismissAll(true);
            if (host.pcId.length > 0 && host.stillRunningAppId.length > 0)
                App.play.forceCloseScreenApp(host.pcId, host.stillRunningAppId);
        }
        onClosed: {
            if (App.play.overlay.activeConfirm === "forceClose")
                host.handleBackAction("drawerDone");
        }
    }
}
