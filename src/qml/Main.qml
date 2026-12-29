// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The entry window. The window manager draws the decorations, so the shell's
// own header is the only chrome Dish paints. It owns the close policies the
// shell cannot see — hide-to-background, the keep-awake confirm and the wizard
// leave guard — and all of them run before the window may go.

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Dish.Chrome
import "kit" as Kit

ApplicationWindow {
    id: root
    width: Tokens.windowDefaultWidth
    height: Tokens.windowDefaultHeight
    minimumWidth: Tokens.minWindowWidth
    minimumHeight: Tokens.minWindowHeight
    visible: !App.startInBackground
    title: qsTr("Dish")

    // The themed solid. Tiling and compositing WMs both get a window that is
    // opaque everywhere, so no desktop can show through a rounded corner.
    color: Theme.background

    // Set once both guards have cleared, so the re-entrant close() the guard
    // callback issues passes straight through.
    property bool closeApproved: false
    property var pendingDeepLink: null
    property int lastNormalWidth: Tokens.windowDefaultWidth
    property int lastNormalHeight: Tokens.windowDefaultHeight
    property bool geometryReady: false
    property bool restoreMaximizedOnFirstShow: App.windowMaximized

    function persistWindowGeometry() {
        if (!root.geometryReady)
            return;
        const maxState = root.visibility === Window.Maximized;
        App.saveWindowGeometry(root.lastNormalWidth, root.lastNormalHeight, maxState);
    }

    function presentWindow(activationToken) {
        backgroundRescueTimer.stop();
        if (root.restoreMaximizedOnFirstShow && !root.visible) {
            root.restoreMaximizedOnFirstShow = false;
            root.showMaximized();
        }
        App.activateWindow(root, activationToken || "");
    }

    function routeDeepLink(route, activationToken) {
        if (!route || !route.target || String(route.target).length === 0)
            return;
        root.presentWindow(activationToken);
        if (appRoot.depth > 1)
            root.pendingDeepLink = route;
        else
            shell.handleDeepLink(route);
    }

    function approveClose() {
        geometrySaveTimer.stop();
        root.persistWindowGeometry();
        root.closeApproved = true;
        // Flush any active screen/sound stop write cleanly before exiting the
        // event loop; onQuitReady invokes Qt.quit() once dispatched/settled.
        App.prepareQuit();
    }

    readonly property bool hasActiveSessionForQuit: App.streamingSlotCount > 0
                                                    || App.playSurfaceOpen
                                                    || App.hasActiveScreenOrSound

    function requestQuit() {
        shell.requestNavigation(function () {
            if (root.hasActiveSessionForQuit)
                quitConfirm.open();
            else
                root.approveClose();
        });
    }

    Timer {
        id: geometrySaveTimer
        interval: 400
        repeat: false
        onTriggered: root.persistWindowGeometry()
    }

    Timer {
        id: backgroundRescueTimer
        interval: 2500
        repeat: false
        onTriggered: {
            if (!App.trayAvailable && !root.visible)
                root.presentWindow("");
        }
    }

    onWidthChanged: {
        if (!root.geometryReady)
            return;
        if (root.visibility === Window.Windowed) {
            root.lastNormalWidth = Math.round(root.width);
            geometrySaveTimer.restart();
        }
    }

    onHeightChanged: {
        if (!root.geometryReady)
            return;
        if (root.visibility === Window.Windowed) {
            root.lastNormalHeight = Math.round(root.height);
            geometrySaveTimer.restart();
        }
    }

    onVisibilityChanged: {
        if (!root.geometryReady)
            return;
        if (root.visibility === Window.Windowed || root.visibility === Window.Maximized)
            geometrySaveTimer.restart();
    }

    property bool inlineDesktopInputActive: false

    Shortcut {
        sequence: "Ctrl+Q"
        enabled: !root.inlineDesktopInputActive
        onActivated: root.requestQuit()
    }

    // The tray item is derived from this, and the shell is the only thing that
    // knows it.
    // Foreground means shown AND not minimized; hidden-to-tray or minimized
    // pauses continuous foreground LAN discovery and decorative animations cleanly.
    readonly property bool foregroundVisible: root.visible
                                            && root.visibility !== Window.Minimized
    onForegroundVisibleChanged: {
        App.setWindowVisible(root.foregroundVisible);
        Tokens.windowVisible = root.foregroundVisible;
    }

    Connections {
        target: App

        function onShowWindowRequested(activationToken) {
            root.presentWindow(activationToken);
        }

        function onQuitRequested(activationToken) {
            if (root.hasActiveSessionForQuit || shell.currentPageBlocksLeave) {
                root.presentWindow(activationToken);
                root.requestQuit();
            } else {
                root.approveClose();
            }
        }

        function onDeepLinkRequested(route, activationToken) {
            root.routeDeepLink(route, activationToken);
        }

        function onQuitReady() {
            // Qt.quit(), not close(): quitOnLastWindowClosed is false so the
            // process outlives its window, and closing one would only hide it.
            Qt.callLater(function () { Qt.quit(); });
        }
    }

    // Re-sample desktop reduced-motion, contrast, accent, and text-scale
    // preferences whenever Dish regains focus when portal push subscriptions
    // are not live; always refresh Bluetooth and udev rule state.
    onActiveChanged: {
        if (root.active) {
            if (!Tokens.portalSubscribed)
                Tokens.refreshDesktopPreferences();
            if (!Theme.portalSubscribed)
                Theme.refreshDesktopPreferences();
            App.refreshBluetoothState();
            App.refreshUdevRuleState();
        }
    }

    // Closing is an intent, not a fact: a page holding an unsaved draft gets
    // first refusal, and an active stream is confirmed rather than dropped.
    onClosing: function (close) {
        if (root.closeApproved)
            return;
        close.accepted = false;
        // A hide discards nothing, so it skips the leave guard and the
        // keep-awake confirm: the stream is meant to survive it.
        if (App.requestWindowClose()) {
            geometrySaveTimer.stop();
            root.persistWindowGeometry();
            root.hide();
            return;
        }
        root.requestQuit();
    }

    // Transparent, so the window's themed body shows through. A first-run flow
    // is pushed here full-screen — over, not inside, the nav shell.
    StackView {
        id: appRoot
        anchors.fill: parent
        background: null

        pushEnter: Transition {
            NumberAnimation {
                property: "opacity"
                from: 0
                to: 1
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }
        pushExit: Transition {
            NumberAnimation {
                property: "opacity"
                from: 1
                to: 0
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }
        popEnter: Transition {
            NumberAnimation {
                property: "opacity"
                from: 0
                to: 1
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }
        popExit: Transition {
            NumberAnimation {
                property: "opacity"
                from: 1
                to: 0
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }
        replaceEnter: Transition {
            NumberAnimation {
                property: "opacity"
                from: 0
                to: 1
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }
        replaceExit: Transition {
            NumberAnimation {
                property: "opacity"
                from: 1
                to: 0
                duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                easing.type: Easing.OutCubic
            }
        }

        TapHandler {
            acceptedButtons: Qt.BackButton
            enabled: appRoot.depth === 1 && shell.backVisible && shell.focusInShell
            onTapped: shell.requestNavigation(function () { shell.navigateBack(); })
        }

        initialItem: AppShell { id: shell }
    }

    // Dedicated D-94 desktop Play window beside the main shell window (disabled
    // in Gamescope / Handheld Mode where Play renders inline in this window).
    ScreenPlayWindow {
        id: playWindow
        onQuitDishRequested: root.requestQuit()
    }

    // D-100 Single-window borderless fullscreen Play layer for Gamescope /
    // SteamOS Gaming Mode and Handheld Mode (NEVER spawns a second OS window).
    Loader {
        id: inlinePlayLoader
        anchors.fill: parent
        z: 50
        active: App.singleWindowPlay && App.playSurfaceOpen
        visible: active
        onActiveChanged: {
            if (App.singleWindowPlay) {
                const vis = inlinePlayLoader.active && root.foregroundVisible;
                App.setPlaySurfaceVisible(vis);
                App.setPlayWindowIdleInhibit(root, vis);
            }
            if (inlinePlayLoader.active) {
                const playItem = inlinePlayLoader.item as Item;
                if (playItem)
                    playItem.forceActiveFocus(Qt.OtherFocusReason);
            } else {
                root.inlineDesktopInputActive = false;
                App.releasePlayPointerLock();
                App.setPlayChromeInteractive(false);
                App.preparePlayWindowFormat(root, false);
            }
        }
        sourceComponent: FocusScope {
            id: inlinePlay
            focus: true

            readonly property var stateMap: App.playWindowState
            readonly property string pcId: String(inlinePlay.stateMap.pcId || "")
            readonly property string pcLabel: String(inlinePlay.stateMap.pcLabel || qsTr("PC"))
            readonly property string appId: String(inlinePlay.stateMap.appId || "")
            readonly property string displayAppName: {
                const raw = String(inlinePlay.stateMap.appName || "");
                if (raw.length > 0)
                    return raw;
                const kind = String(inlinePlay.stateMap.appKind || "");
                if (kind === "desktop" || inlinePlay.appId === "desktop")
                    return qsTr("Desktop");
                return "";
            }
            readonly property string stillRunningAppId: String(inlinePlay.stateMap.stillRunningAppId || inlinePlay.appId)
            readonly property string stillRunningAppName: {
                const raw = String(inlinePlay.stateMap.stillRunningAppName || "");
                return raw.length > 0 ? raw : inlinePlay.displayAppName;
            }
            readonly property string inputMode: App.playInputMode
            readonly property bool playChromeInteractive: inlineOverlay.overlayOpen
                                                          || inlineQuickSettings.drawerOpen
                                                          || inlineAudioStream.drawerOpen
                                                          || inlineRoster.drawerOpen
                                                          || inlineDestination.opened
                                                          || inlineOsk.keyboardOpen
                                                          || inlineCloseConfirm.visible
                                                          || inlineForceCloseConfirm.visible
            readonly property bool desktopInputActive: inlinePlay.inputMode === "desktop"
                                                       && !inlinePlay.playChromeInteractive

            signal desktopInputActiveUpdated(bool active)

            onDesktopInputActiveChanged: inlinePlay.desktopInputActiveUpdated(inlinePlay.desktopInputActive)

            onPlayChromeInteractiveChanged: {
                App.setPlayChromeInteractive(inlinePlay.playChromeInteractive);
                if (inlinePlay.playChromeInteractive && App.pointerLocked)
                    App.releasePlayPointerLock();
            }

            Timer {
                id: inlineDesktopEscHoldTimer
                interval: 1200
                repeat: false
                onTriggered: {
                    App.releaseAllPlayKeys();
                    inlineOverlay.summon(true);
                }
            }

            function runSoundAction() {
                if (inlinePlay.pcId.length <= 0)
                    return;
                const act = String(inlinePlay.stateMap.soundAction || inlinePlay.stateMap.pillSoundAction || "mute");
                if (act === "mute")
                    App.setScreenSoundRoute(inlinePlay.pcId, "none");
                else if (act === "unmute" || act === "soundWithScreen" || act === "soundHere")
                    App.setScreenSoundRoute(inlinePlay.pcId, "picture");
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

            Component.onCompleted: {
                Qt.callLater(function () {
                    inlinePlay.desktopInputActiveUpdated(inlinePlay.desktopInputActive);
                });
                App.preparePlayWindowFormat(inlinePlay.Window.window, Boolean(inlinePlay.stateMap.hdrActive));
            }
            Component.onDestruction: {
                if (inlinePlay.Window.window)
                    App.preparePlayWindowFormat(inlinePlay.Window.window, false);
            }

            Connections {
                target: App
                function onScreenStateChanged() {
                    App.preparePlayWindowFormat(inlinePlay.Window.window, Boolean(inlinePlay.stateMap.hdrActive));
                }
                function onStreamQuickSettingsChanged() {
                    App.preparePlayWindowFormat(inlinePlay.Window.window, Boolean(inlinePlay.stateMap.hdrActive));
                }
                function onPlayOverlayChordTriggered() {
                    if (inlineDestination.opened) {
                        inlineDestination.close();
                        return;
                    }
                    if (inlineRoster.drawerOpen) {
                        inlineRoster.close();
                        return;
                    }
                    if (inlineAudioStream.drawerOpen) {
                        inlineAudioStream.close();
                        return;
                    }
                    if (inlineQuickSettings.drawerOpen) {
                        inlineQuickSettings.close();
                        return;
                    }
                    if (inlineOsk.keyboardOpen) {
                        inlineOsk.close();
                        return;
                    }
                    if (inlineOverlay.overlayOpen)
                        inlineOverlay.dismiss();
                    else
                        inlineOverlay.summon(true);
                }
                function onPlayOskToggleRequested() {
                    if (inlineOsk.keyboardOpen)
                        inlineOsk.close();
                    else
                        inlineOsk.open();
                }
                function onGamepadBack() {
                    if (inlineDestination.opened)
                        inlineDestination.close();
                    else if (inlineRoster.drawerOpen)
                        inlineRoster.close();
                    else if (inlineAudioStream.drawerOpen)
                        inlineAudioStream.close();
                    else if (inlineQuickSettings.drawerOpen)
                        inlineQuickSettings.close();
                    else if (inlineOsk.keyboardOpen)
                        inlineOsk.close();
                    else if (inlineOverlay.overlayOpen)
                        inlineOverlay.dismiss();
                }
            }

            Keys.onPressed: function (event) {
                if (event.key === Qt.Key_O
                    && (event.modifiers & Qt.ControlModifier)
                    && (event.modifiers & Qt.ShiftModifier)) {
                    App.releaseAllPlayKeys();
                    if (inlineOverlay.overlayOpen)
                        inlineOverlay.dismiss();
                    else
                        inlineOverlay.summon(true);
                    event.accepted = true;
                    return;
                }
                if (inlinePlay.desktopInputActive) {
                    if (event.key === Qt.Key_Escape && !event.isAutoRepeat)
                        inlineDesktopEscHoldTimer.restart();
                    App.sendPlayKeyEvent(event.key, event.modifiers, true, event.isAutoRepeat,
                                         event.nativeScanCode);
                    event.accepted = true;
                    return;
                }
                if (event.key === Qt.Key_Escape) {
                    if (inlineDestination.opened)
                        inlineDestination.close();
                    else if (inlineRoster.drawerOpen)
                        inlineRoster.close();
                    else if (inlineAudioStream.drawerOpen)
                        inlineAudioStream.close();
                    else if (inlineQuickSettings.drawerOpen)
                        inlineQuickSettings.close();
                    else if (inlineOsk.keyboardOpen)
                        inlineOsk.close();
                    else if (inlineOverlay.overlayOpen)
                        inlineOverlay.dismiss();
                    else
                        inlineOverlay.summon(true);
                    event.accepted = true;
                }
            }

            Keys.onReleased: function (event) {
                if (event.key === Qt.Key_Escape)
                    inlineDesktopEscHoldTimer.stop();
                if (inlinePlay.desktopInputActive) {
                    App.sendPlayKeyEvent(event.key, event.modifiers, false, event.isAutoRepeat,
                                         event.nativeScanCode);
                    event.accepted = true;
                }
            }

            ScreenPlaySurface {
                id: inlineSurface
                anchors.fill: parent
                desktopMode: inlinePlay.inputMode === "desktop"
                overlayOpen: inlinePlay.playChromeInteractive
                hideCursor: !inlinePlay.desktopInputActive && !inlinePlay.playChromeInteractive
                onPictureSingleClicked: {
                    if (inlineOverlay.overlayOpen)
                        inlineOverlay.dismiss();
                    else
                        inlineOverlay.summon(false);
                }
                onSummonOverlayRequested: inlineOverlay.summon(true)
            }

            PlayTelemetryHud {
                anchors.left: parent.left
                anchors.leftMargin: Tokens.s8
                anchors.top: parent.top
                anchors.topMargin: inlineOverlay.overlayOpen
                    ? (Tokens.s11 + Tokens.s8 + Tokens.s4)
                    : Tokens.s8
                hudEnabled: App.playTelemetryHudEnabled
                hudMode: App.playTelemetryHudMode
                overlayVisible: inlineOverlay.overlayOpen
                stateMap: App.playTelemetryState
            }

            PlayStatusBanner {
                anchors.top: parent.top
                anchors.topMargin: inlineOverlay.overlayOpen
                    ? (Tokens.s11 + Tokens.s8 + Tokens.s4)
                    : Tokens.s8
                anchors.horizontalCenter: parent.horizontalCenter
                appStarting: Boolean(inlinePlay.stateMap.appStarting)
                hasFirstFrame: Boolean(inlinePlay.stateMap.hasFirstFrame) || inlineSurface.hasPicture
                viewerStalled: Boolean(inlinePlay.stateMap.viewerStalled)
                cannotCapture: Boolean(inlinePlay.stateMap.cannotCapture)
                closingApp: Boolean(inlinePlay.stateMap.closingApp)
                appStillRunning: Boolean(inlinePlay.stateMap.appStillRunning)
                                 || Boolean(inlinePlay.stateMap.stillRunningTransient)
                stillRunningAppName: inlinePlay.stillRunningAppName
                soundFailedTransient: Boolean(inlinePlay.stateMap.soundFailedTransient)
                soundOffTransient: Boolean(inlinePlay.stateMap.soundOffTransient)
                reconfigureStatus: String(inlinePlay.stateMap.reconfigureStatus || "")
                reconfigureNotice: String(inlinePlay.stateMap.reconfigureNotice || "")
                onForceCloseRequested: inlineForceCloseConfirm.open()
                onDismissStillRunningRequested: {
                    if (inlinePlay.pcId.length > 0)
                        App.dismissStillRunningBanner(inlinePlay.pcId);
                }
            }

            PlayCommandOverlay {
                id: inlineOverlay
                anchors.fill: parent
                pcLabel: inlinePlay.pcLabel
                displayAppName: inlinePlay.displayAppName
                soundAction: String(inlinePlay.stateMap.soundAction
                                    || inlinePlay.stateMap.pillSoundAction || "mute")
                showCloseApp: Boolean(inlinePlay.stateMap.showCloseApp)
                appStillRunning: Boolean(inlinePlay.stateMap.appStillRunning)
                                 || Boolean(inlinePlay.stateMap.stillRunningTransient)
                telemetryEnabled: App.playTelemetryHudEnabled
                telemetryMode: App.playTelemetryHudMode
                isFullScreen: true
                confirmOpen: inlineCloseConfirm.visible || inlineForceCloseConfirm.visible
                             || inlineQuickSettings.drawerOpen || inlineAudioStream.drawerOpen
                             || inlineRoster.drawerOpen || inlineDestination.opened
                             || inlineOsk.keyboardOpen
                screenReaderActive: Tokens.screenReaderActive
                inputMode: inlinePlay.inputMode
                handheldMode: true
                soundMuted: Boolean(inlinePlay.stateMap.mutedLocally || inlinePlay.stateMap.soundMuted)
                soundElsewhere: Boolean(inlinePlay.stateMap.soundElsewhere)
                activeAppId: inlinePlay.appId
                switchApps: inlinePlay.stateMap.switchApps || []
                diagnosticToken: String(inlinePlay.stateMap.diagnosticKind
                                        || inlinePlay.stateMap.diagnosticToken || "")
                supportsMultiStream: !Boolean(inlinePlay.stateMap.isMoonlight)
                                     && inlinePlay.pcId.length > 0
                                     && App.supportsMultiStream(inlinePlay.pcId)
                pointerLocked: App.pointerLocked
                canMoveToTv: !Boolean(inlinePlay.stateMap.isMoonlight) && inlinePlay.pcId.length > 0

                onDismissed: inlinePlay.forceActiveFocus(Qt.OtherFocusReason)
                onLeaveStreamRequested: {
                    inlineOverlay.dismiss();
                    App.leavePlaySurface();
                }
                onCloseAppRequested: inlineCloseConfirm.open()
                onForceCloseRequested: inlineForceCloseConfirm.open()
                onToggleTelemetryRequested: {
                    inlinePlay.cycleTelemetryMode();
                    inlineOverlay.restartAutoHide();
                }
                onSoundActionRequested: {
                    inlinePlay.runSoundAction();
                    inlineOverlay.restartAutoHide();
                }
                onOpenAudioStreamRequested: {
                    inlineOverlay.dismiss();
                    inlineQuickSettings.close();
                    inlineRoster.close();
                    inlineOsk.close();
                    inlineAudioStream.open();
                }
                onToggleInputModeRequested: App.togglePlayInputMode()
                onOpenQuickSettingsRequested: {
                    inlineOverlay.dismiss();
                    inlineAudioStream.close();
                    inlineRoster.close();
                    inlineQuickSettings.open();
                }
                onOpenKeyboardRequested: {
                    inlineOverlay.dismiss();
                    inlineAudioStream.close();
                    inlineRoster.close();
                    inlineOsk.open();
                }
                onSwitchAppRequested: function (targetAppId, targetAppName) {
                    inlineOverlay.dismiss();
                    if (Boolean(inlinePlay.stateMap.isMoonlight))
                        App.playMoonlightApp(inlinePlay.pcId, targetAppId, targetAppName);
                    else
                        App.playScreenApp(inlinePlay.pcId, targetAppId);
                }
                onSpecialKeyRequested: function (chordId) {
                    App.sendPlaySpecialKey(chordId);
                    inlineOverlay.dismiss();
                }
                onSendGuideRequested: App.sendPlayGuideButton()
                onDiagnosticFixRequested: function (token) {
                    if (token === "congestion")
                        App.lowerBitrateForCongestion();
                    else if (token === "swDecode")
                        App.switchCodecToH264();
                }
                onMoveToTvRequested: {
                    inlineOverlay.dismiss();
                    inlineDestination.openFor(inlinePlay.pcId, inlinePlay.pcLabel, "this_device", true);
                }
                onTogglePointerLockRequested: {
                    inlineOverlay.dismiss();
                    App.togglePlayPointerLock(inlinePlay.Window.window);
                }
                onSendClipboardRequested: App.sendPlayClipboard()
                onOpenRosterRequested: {
                    inlineOverlay.dismiss();
                    inlineQuickSettings.close();
                    inlineAudioStream.close();
                    inlineRoster.openFor(inlinePlay.pcId);
                }
            }

            PlayQuickSettingsDrawer {
                id: inlineQuickSettings
                anchors.fill: parent
                onClosed: inlinePlay.forceActiveFocus(Qt.OtherFocusReason)
            }

            PlayAudioStreamDrawer {
                id: inlineAudioStream
                anchors.fill: parent
                pcId: inlinePlay.pcId
                appId: inlinePlay.appId
                stateMap: inlinePlay.stateMap
                onClosed: inlinePlay.forceActiveFocus(Qt.OtherFocusReason)
            }

            MultiStreamRosterDrawer {
                id: inlineRoster
                anchors.fill: parent
                onClosed: inlinePlay.forceActiveFocus(Qt.OtherFocusReason)
            }

            PlayDestinationSheet {
                id: inlineDestination
                onClosed: inlinePlay.forceActiveFocus(Qt.OtherFocusReason)
            }

            OnScreenKeyboard {
                id: inlineOsk
                anchors.fill: parent
                onClosed: inlinePlay.forceActiveFocus(Qt.OtherFocusReason)
            }

            Kit.ConfirmDialog {
                id: inlineCloseConfirm
                eyebrow: qsTr("Close app")
                heading: qsTr("Close %1?").arg(inlinePlay.displayAppName)
                bodyText: qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
                          + "\n\n"
                          + qsTr("The picture stops on every device when it has closed.")
                acceptText: qsTr("Close app")
                rejectText: qsTr("Cancel")
                destructiveAccept: true
                onAccepted: {
                    inlineCloseConfirm.close();
                    if (inlinePlay.pcId.length > 0 && inlinePlay.appId.length > 0)
                        App.closeScreenApp(inlinePlay.pcId, inlinePlay.appId);
                }
            }

            Kit.ConfirmDialog {
                id: inlineForceCloseConfirm
                eyebrow: qsTr("Force close")
                heading: qsTr("Force close %1?").arg(inlinePlay.stillRunningAppName)
                bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(inlinePlay.stillRunningAppName)
                acceptText: qsTr("Force close")
                rejectText: qsTr("Cancel")
                destructiveAccept: true
                onAccepted: {
                    inlineForceCloseConfirm.close();
                    if (inlinePlay.pcId.length > 0 && inlinePlay.stillRunningAppId.length > 0)
                        App.forceCloseScreenApp(inlinePlay.pcId, inlinePlay.stillRunningAppId);
                }
            }
        }
    }

    Connections {
        target: inlinePlayLoader.item
        ignoreUnknownSignals: true
        function onDesktopInputActiveUpdated(active) {
            root.inlineDesktopInputActive = active;
        }
    }

    Kit.ConfirmDialog {
        id: quitConfirm
        eyebrow: qsTr("Streaming")
        heading: qsTr("Quit while streaming?")
        bodyText: {
            const pcPart = (App.playSurfaceOpen || App.hasActiveScreenOrSound) && App.streamingSlotCount > 0
                ? qsTr("Your active screen, sound, and controller streams will stop.")
                : App.playSurfaceOpen
                  ? qsTr("Your active screen stream will stop.")
                  : App.hasActiveScreenOrSound
                    ? qsTr("Your active screen or sound stream will stop.")
                    : App.onlineCount === 1 && App.firstOnlineName.length > 0
                      ? qsTr("Streaming to %1 will stop.").arg(App.firstOnlineName)
                      : App.onlineCount > 1
                        ? qsTr("Streaming to %n PC(s) will stop.", "", App.onlineCount)
                        : qsTr("Your active controller stream will stop.");
            const wakePart = App.keepAwakeLid
                ? qsTr(" This machine will no longer stay awake with the lid closed.")
                : App.keepAwakeReach === "display"
                  ? qsTr(" The display will no longer be kept awake.")
                  : App.keepAwakeReach === "system"
                    ? qsTr(" The computer will no longer be kept awake.")
                    : "";
            return pcPart + wakePart;
        }
        acceptText: qsTr("Quit")
        rejectText: qsTr("Keep streaming")
        destructiveAccept: true
        onAccepted: {
            quitConfirm.close();
            root.approveClose();
        }
    }

    // Skip is a completion too, or the welcome loops forever.
    Component.onCompleted: {
        // Restore and clamp launch size (never window position on Wayland) to
        // available screen minus 24 px, floored at D-80 minimums.
        const savedW = App.windowWidth > 0 ? App.windowWidth : Tokens.windowDefaultWidth;
        const savedH = App.windowHeight > 0 ? App.windowHeight : Tokens.windowDefaultHeight;
        let targetW = Math.max(Tokens.minWindowWidth, savedW);
        let targetH = Math.max(Tokens.minWindowHeight, savedH);
        if (Screen.desktopAvailableWidth > 0) {
            const maxW = Math.max(Tokens.minWindowWidth,
                                  Screen.desktopAvailableWidth - Tokens.pagePadding);
            if (targetW > maxW)
                targetW = maxW;
        }
        if (Screen.desktopAvailableHeight > 0) {
            const maxH = Math.max(Tokens.minWindowHeight,
                                  Screen.desktopAvailableHeight - Tokens.pagePadding);
            if (targetH > maxH)
                targetH = maxH;
        }
        root.width = targetW;
        root.height = targetH;
        root.lastNormalWidth = targetW;
        root.lastNormalHeight = targetH;

        if (App.insideGamescope) {
            root.restoreMaximizedOnFirstShow = false;
            root.showFullScreen();
        } else if (App.startInBackground) {
            const keepHidden = App.runInBackground && !App.onboardingNeeded
                               && (App.trayAvailable || App.trayWatcherPresent);
            if (!keepHidden)
                root.presentWindow("");
            else if (!App.trayAvailable)
                backgroundRescueTimer.start();
        } else if (App.windowMaximized) {
            root.restoreMaximizedOnFirstShow = false;
            root.showMaximized();
        }
        root.geometryReady = true;
        App.setWindowVisible(root.foregroundVisible);
        Tokens.windowVisible = root.foregroundVisible;

        const initialRoute = App.takeInitialDeepLink();
        if (App.onboardingNeeded) {
            if (initialRoute && initialRoute.target && String(initialRoute.target).length > 0)
                root.pendingDeepLink = initialRoute;
            const flow = appRoot.push(Qt.resolvedUrl("onboarding/OnboardingFlow.qml"));
            flow.completed.connect(function (runSetup) {
                appRoot.pop();
                App.markOnboardingComplete();
                if (root.pendingDeepLink) {
                    const queued = root.pendingDeepLink;
                    root.pendingDeepLink = null;
                    shell.handleDeepLink(queued);
                } else if (runSetup) {
                    shell.openSetupWizard("");
                }
            });
        } else if (initialRoute && initialRoute.target && String(initialRoute.target).length > 0) {
            Qt.callLater(function () { root.routeDeepLink(initialRoute, ""); });
        }
    }
}
