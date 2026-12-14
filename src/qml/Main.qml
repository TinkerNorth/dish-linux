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
    visible: true
    title: qsTr("Dish")

    // The themed solid. Tiling and compositing WMs both get a window that is
    // opaque everywhere, so no desktop can show through a rounded corner.
    color: Theme.background

    // Set once both guards have cleared, so the re-entrant close() the guard
    // callback issues passes straight through.
    property bool closeApproved: false

    function approveClose() {
        root.closeApproved = true;
        // Qt.quit(), not close(): quitOnLastWindowClosed is false so the process
        // outlives its window, and closing one would only hide it.
        Qt.callLater(function () { Qt.quit(); });
    }

    function requestQuit() {
        shell.requestNavigation(function () {
            if (App.streamingSlotCount > 0)
                quitConfirm.open();
            else
                root.approveClose();
        });
    }

    Shortcut {
        sequence: "Ctrl+Q"
        onActivated: root.requestQuit()
    }

    // The tray item is derived from this, and the shell is the only thing that
    // knows it.
    // Foreground means shown AND not minimized; hidden-to-tray or minimized
    // pauses continuous foreground LAN discovery cleanly.
    readonly property bool foregroundVisible: root.visible
                                            && root.visibility !== Window.Minimized
    onForegroundVisibleChanged: App.setWindowVisible(root.foregroundVisible)
    Component.onCompleted: App.setWindowVisible(root.foregroundVisible)

    Connections {
        target: App

        function onShowWindowRequested() {
            if (root.visibility === Window.Minimized)
                root.showNormal();
            else
                root.show();
            root.raise();
            root.requestActivate();
        }

        function onQuitRequested() {
            root.approveClose();
        }
    }

    // Re-sample desktop reduced-motion, contrast, accent, and text-scale
    // preferences whenever Dish regains focus in case a setting changed.
    onActiveChanged: {
        if (root.active) {
            Tokens.refreshDesktopPreferences();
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

        initialItem: AppShell { id: shell }
    }

    Kit.ConfirmDialog {
        id: quitConfirm
        eyebrow: qsTr("Streaming")
        heading: qsTr("Quit while streaming?")
        bodyText: {
            const pcPart = App.onlineCount === 1 && App.firstOnlineName.length > 0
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
        // Clamp default launch geometry to available screen minus 24 px, floored at D-80 minimums.
        if (Screen.desktopAvailableHeight > 0) {
            const maxH = Math.max(Tokens.minWindowHeight,
                                  Screen.desktopAvailableHeight - Tokens.pagePadding);
            if (root.height > maxH)
                root.height = maxH;
        }
        if (Screen.desktopAvailableWidth > 0) {
            const maxW = Math.max(Tokens.minWindowWidth,
                                  Screen.desktopAvailableWidth - Tokens.pagePadding);
            if (root.width > maxW)
                root.width = maxW;
        }
        if (App.onboardingNeeded) {
            const flow = appRoot.push(Qt.resolvedUrl("onboarding/OnboardingFlow.qml"));
            flow.completed.connect(function (runSetup) {
                appRoot.pop();
                App.markOnboardingComplete();
                if (runSetup)
                    shell.openSetupWizard("");
            });
        }
    }
}
