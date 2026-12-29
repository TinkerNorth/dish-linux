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

    readonly property bool hasActiveSessionForQuit: App.controllers.streamingSlotCount > 0
                                                    || App.play.playSurfaceOpen
                                                    || App.play.hasActiveScreenOrSound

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
            if (!App.settings.trayAvailable && !root.visible)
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
        enabled: !root.inlineDesktopInputActive && !App.play.playSurfaceOpen
        onActivated: root.requestQuit()
    }

    // The tray item is derived from this, and the shell is the only thing that
    // knows it.
    // Foreground means shown AND not minimized; hidden-to-tray or minimized
    // pauses continuous foreground LAN discovery and decorative animations cleanly,
    // while keeping Play animations live whenever ScreenPlayWindow is visible (DRIFT-022).
    readonly property bool foregroundVisible: root.visible
                                            && root.visibility !== Window.Minimized
    readonly property bool anyWindowVisible: root.foregroundVisible || playWindow.playSurfaceVisible
    onForegroundVisibleChanged: App.setWindowVisible(root.foregroundVisible)
    onAnyWindowVisibleChanged: Tokens.windowVisible = root.anyWindowVisible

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
        App.setMainWindowFocused(root.active);
        if (root.active) {
            if (!Tokens.portalSubscribed)
                Tokens.refreshDesktopPreferences();
            if (!Theme.portalSubscribed)
                Theme.refreshDesktopPreferences();
            App.setup.refreshBluetoothState();
            App.setup.refreshUdevRuleState();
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
            enabled: appRoot.depth === 1 && !App.play.playSurfaceOpen
            onTapped: shell.handleBack()
        }

        initialItem: AppShell { id: shell }
    }

    // Dedicated D-94 desktop Play window beside the main shell window (disabled
    // in Gamescope / Handheld Mode where Play renders inline in this window).
    ScreenPlayWindow {
        id: playWindow
        onQuitDishRequested: root.requestQuit()
    }

    // D-100/D-111 Single-window borderless fullscreen Play layer for Gamescope /
    // SteamOS Gaming Mode and Handheld Mode — hosts the exact same PlaySurfaceHost
    // component as Desktop ScreenPlayWindow with zero duplicated logic.
    Loader {
        id: inlinePlayLoader
        anchors.fill: parent
        z: 50
        active: App.play.singleWindowPlay && App.play.playSurfaceOpen
        visible: active
        onActiveChanged: {
            if (App.play.singleWindowPlay) {
                const vis = inlinePlayLoader.active && root.foregroundVisible;
                App.play.setPlaySurfaceVisible(vis);
                App.play.setPlayWindowIdleInhibit(root, vis);
            }
            if (inlinePlayLoader.active) {
                const playItem = inlinePlayLoader.item as Item;
                if (playItem)
                    playItem.forceActiveFocus(Qt.OtherFocusReason);
            } else {
                root.inlineDesktopInputActive = false;
                App.play.input.releasePlayPointerLock();
                App.play.overlay.dismissAll(false);
                App.play.preparePlayWindowFormat(root, false);
            }
        }
        sourceComponent: PlaySurfaceHost {
            inlineMode: true
            isFullScreen: true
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
            const pcPart = (App.play.playSurfaceOpen || App.play.hasActiveScreenOrSound) && App.controllers.streamingSlotCount > 0
                ? qsTr("Your active screen, sound, and controller streams will stop.")
                : App.play.playSurfaceOpen
                  ? qsTr("Your active screen stream will stop.")
                  : App.play.hasActiveScreenOrSound
                    ? qsTr("Your active screen or sound stream will stop.")
                    : App.connections.onlineCount === 1 && App.connections.firstOnlineName.length > 0
                      ? qsTr("Streaming to %1 will stop.").arg(App.connections.firstOnlineName)
                      : App.connections.onlineCount > 1
                        ? qsTr("Streaming to %n PC(s) will stop.", "", App.connections.onlineCount)
                        : qsTr("Your active controller stream will stop.");
            const wakePart = App.settings.keepAwakeLid
                ? qsTr(" This machine will no longer stay awake with the lid closed.")
                : App.settings.keepAwakeReach === "display"
                  ? qsTr(" The display will no longer be kept awake.")
                  : App.settings.keepAwakeReach === "system"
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
            const keepHidden = App.settings.runInBackground && !App.onboardingNeeded
                               && (App.settings.trayAvailable || App.settings.trayWatcherPresent);
            if (!keepHidden)
                root.presentWindow("");
            else if (!App.settings.trayAvailable)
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
