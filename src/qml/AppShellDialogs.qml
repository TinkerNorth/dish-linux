// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome
import "kit" as Kit

Item {
    id: dialogs

    required property bool handheldMode
    required property var currentPage

    readonly property bool pairingDialogOpen: shellPairDialog.visible || shellMoonlightPairDialog.visible
    readonly property bool modalDialogOpen: shellPairDialog.opened
                                            || shellMoonlightPairDialog.opened
                                            || deepLinkCustomDialog.opened
                                            || shellDestinationSheet.opened
                                            || shellMultiStreamJoin.opened
                                            || shellQuickSettingsDrawer.drawerOpen
    readonly property string activePairingServerId: shellPairDialog.visible
        ? shellPairDialog.serverId
        : (shellMoonlightPairDialog.visible ? shellMoonlightPairDialog.hostId : "")

    signal pairingDialogClosed(string serverId, bool approved)
    signal destinationChosen(string pcId, string target, string label)

    function openDestinationSheet(pcId, pcName, curTarget, isMove) {
        shellDestinationSheet.openFor(pcId, pcName, curTarget, isMove);
    }
    function openMultiStreamJoin(pcId, pcName, appId) {
        shellMultiStreamJoin.openFor(pcId, pcName, appId);
    }
    function openSatellitePairing(serverId, serverName) {
        shellPairDialog.openFor(serverId, serverName);
    }
    function openMoonlightPairing(hostId, hostName) {
        if (shellMoonlightPairDialog.visible && shellMoonlightPairDialog.hostId === hostId)
            return;
        shellMoonlightPairDialog.openFor(hostId, hostName);
    }
    function openStreamQuickSettings() { shellQuickSettingsDrawer.openLive(); }
    function openPcStreamSettings(connectionId, pcName) {
        shellQuickSettingsDrawer.openForPc(connectionId, pcName);
    }
    function openCustomPrefilled(address, transport, name, udpPort) {
        deepLinkCustomDialog.openPrefilled(address, transport, name, udpPort);
    }
    function toast(message, severity, actionLabel, actionCallback) {
        toastHost.show(message, severity, actionLabel, actionCallback);
    }

    function closeTopPopup() {
        if (shellDestinationSheet.opened) { shellDestinationSheet.close(); return true; }
        if (shellMultiStreamJoin.opened) { shellMultiStreamJoin.close(); return true; }
        if (shellPairDialog.opened) { shellPairDialog.close(); return true; }
        if (shellMoonlightPairDialog.opened) { shellMoonlightPairDialog.close(); return true; }
        if (deepLinkCustomDialog.opened) { deepLinkCustomDialog.close(); return true; }
        if (shellQuickSettingsDrawer.drawerOpen) { shellQuickSettingsDrawer.dismissDrawer(); return true; }
        return false;
    }

    CustomConnectionDialog { id: deepLinkCustomDialog }
    PlayQuickSettingsDrawer {
        id: shellQuickSettingsDrawer
        onCloseRequested: shellQuickSettingsDrawer.dismissDrawer()
    }

    PairingDialog {
        id: shellPairDialog
        objectName: "shellPairingDialog"
        onClosed: dialogs.pairingDialogClosed(
            shellPairDialog.serverId,
            shellPairDialog.pairedApproved || App.connections.reversePairing.phase === "approved")
    }
    MoonlightPairingDialog {
        id: shellMoonlightPairDialog
        objectName: "shellMoonlightPairingDialog"
    }
    PlayDestinationSheet {
        id: shellDestinationSheet
        objectName: "shellDestinationSheet"
        onDestinationChosen: function (pcId, target, label) {
            dialogs.destinationChosen(pcId, target, label);
        }
    }
    MultiStreamJoinDialog {
        id: shellMultiStreamJoin
        objectName: "shellMultiStreamJoinDialog"
    }

    Kit.NotificationToastHost {
        id: toastHost
        anchors.fill: parent
        z: dialogs.modalDialogOpen ? 0 : 10
        extraBottomMargin: {
            const cur = dialogs.currentPage;
            const key = "footer";
            const f = cur && cur[key] ? cur[key] : null;
            const pageFooter = (f && f.visible) ? f.height : 0;
            const handheldInset = dialogs.handheldMode ? (Tokens.handheldPromptBar + Tokens.s3) : 0;
            return Math.max(pageFooter, handheldInset);
        }
    }

    Connections {
        target: App
        function onErrorMessage(message) { toastHost.show(message); }
        function onToastRequested(message, severity, actionLabel, actionToken) {
            if (actionLabel && actionLabel.length > 0 && actionToken && actionToken.length > 0) {
                toastHost.show(message, severity, actionLabel, function () {
                    App.triggerToastAction(actionToken);
                });
            } else {
                toastHost.show(message, severity);
            }
        }
    }

    Connections {
        target: App.updates
        function onUpdateNotice(token, version) {
            if (App.settings.runningInFlatpak)
                return;
            if (token === "available")
                toastHost.show(qsTranslate("AppShell", "Update available: Dish %1. See Settings for the release.")
                               .arg(version), "success");
            else if (token === "unsupported")
                toastHost.show(qsTranslate("AppShell", "This version of Dish is no longer supported. Please update."),
                               "warning");
        }
    }
}
