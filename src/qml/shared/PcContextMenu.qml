// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared desktop context menu for PcCards (Satellite and Moonlight, saved and
// found) across Home and Connections. Honors D-49 ownership and D-71 Forget
// confirmation with carried-pad listing.

pragma ComponentBehavior: Bound

import QtQuick
import "../kit" as Kit
import Dish.Chrome

Item {
    id: root
    width: Tokens.s0
    height: Tokens.s0

    property var shellApi: null

    signal pairSatelliteRequested(string serverId, string label)
    signal pairMoonlightRequested(string uuid, string label)

    property string menuPcId: ""
    property string menuPcLabel: ""
    property string menuPcAddress: ""
    property string menuPcKind: "satellite"
    property bool menuPcSaved: false
    property bool menuPcPaired: false
    property bool menuPcLive: false
    property bool menuPcConnecting: false
    property bool menuPcNeedsPairing: false

    property string pendingForgetId: ""
    property string pendingForgetLabel: ""
    property bool pendingForgetMoonlight: false
    property var pendingForgetPads: []

    readonly property bool showOpen: root.menuPcSaved
    readonly property bool showPair: !root.menuPcSaved
                                     || root.menuPcNeedsPairing
                                     || (root.menuPcKind === "moonlight" && !root.menuPcPaired)
    readonly property bool showCancel: root.menuPcSaved && root.menuPcConnecting
    readonly property bool showDisconnect: root.menuPcSaved && !root.menuPcConnecting && root.menuPcLive
    readonly property bool showConnect: root.menuPcSaved && root.menuPcKind === "satellite"
                                        && !root.menuPcConnecting && !root.menuPcLive
                                        && !root.menuPcNeedsPairing
    readonly property bool showCopyAddress: root.menuPcAddress.length > 0
    readonly property bool showForget: root.menuPcSaved

    function openFor(cardItem, menuX, menuY, pcData) {
        if (!pcData)
            return;
        root.menuPcId = String(pcData.id || "");
        root.menuPcLabel = String(pcData.label || "");
        root.menuPcAddress = String(pcData.address || "");
        root.menuPcKind = String(pcData.kind || "satellite");
        root.menuPcSaved = Boolean(pcData.saved);
        root.menuPcPaired = Boolean(pcData.paired);
        root.menuPcLive = Boolean(pcData.live);
        root.menuPcConnecting = Boolean(pcData.connecting);
        root.menuPcNeedsPairing = Boolean(pcData.needsPairing);
        menu.popupAt(cardItem, menuX, menuY);
    }

    function buildMenuItems() {
        const list = [];
        if (root.showOpen)
            list.push({ id: "open", label: qsTr("Open"), group: 0, destructive: false });
        if (root.showPair)
            list.push({ id: "pair", label: qsTr("Pair"), group: 1, destructive: false });
        if (root.showCancel)
            list.push({ id: "cancel", label: qsTr("Cancel"), group: 1, destructive: false });
        if (root.showDisconnect)
            list.push({ id: "disconnect", label: qsTr("Disconnect"), group: 1, destructive: false });
        if (root.showConnect)
            list.push({ id: "connect", label: qsTr("Connect"), group: 1, destructive: false });
        if (root.showCopyAddress)
            list.push({ id: "copyAddress", label: qsTr("Copy address"), group: 1, destructive: false });
        if (root.showForget)
            list.push({ id: "forget", label: qsTr("Forget PC…"), group: 2, destructive: true });
        return list;
    }

    Kit.DishContextMenu {
        id: menu
        itemsProvider: root.buildMenuItems

        onActionTriggered: function (actionId) {
            if (actionId === "open") {
                if (root.shellApi) {
                    root.shellApi.pushDetail("pages/PcDetailPage.qml",
                                             root.menuPcLabel.length > 0 ? root.menuPcLabel : qsTr("PC"),
                                             { connectionId: root.menuPcId });
                }
            } else if (actionId === "pair") {
                if (root.menuPcKind === "moonlight")
                    root.pairMoonlightRequested(root.menuPcId, root.menuPcLabel);
                else
                    root.pairSatelliteRequested(root.menuPcId, root.menuPcLabel);
            } else if (actionId === "cancel" || actionId === "disconnect") {
                App.connections.disconnectConnection(root.menuPcId);
            } else if (actionId === "connect") {
                App.connections.reconnectConnection(root.menuPcId);
            } else if (actionId === "copyAddress") {
                App.copyToClipboard(root.menuPcAddress);
                if (root.shellApi)
                    root.shellApi.toast(qsTr("Address copied."), "success");
            } else if (actionId === "forget") {
                const carried = App.controllers.carriedPads(root.menuPcId);
                const names = [];
                for (let i = 0; i < carried.length; ++i)
                    names.push(carried[i].name);
                root.pendingForgetId = root.menuPcId;
                root.pendingForgetLabel = root.menuPcLabel;
                root.pendingForgetMoonlight = (root.menuPcKind === "moonlight");
                root.pendingForgetPads = names;
                forgetConfirm.open();
            }
        }
    }

    Kit.ConfirmDialog {
        id: forgetConfirm
        eyebrow: qsTr("Forget PC")
        heading: qsTr("Forget %1?").arg(root.pendingForgetLabel)
        bodyText: qsTr("Its pairing key will be deleted, and you’ll need to pair again.")
                  + (!root.pendingForgetMoonlight
                     && App.play.screenCastSentBySelf(root.pendingForgetId)
                     && App.play.screenCastTvName(root.pendingForgetId).length > 0
                     ? "\n" + qsTr("Also stops the screen on %1.")
                              .arg(App.play.screenCastTvName(root.pendingForgetId))
                     : "")
                  + (root.pendingForgetPads.length > 0
                     ? "\n" + qsTr("%n binding(s) ride on this PC and will be removed:", "", root.pendingForgetPads.length)
                     : "")
        bulletLines: root.pendingForgetPads
        acceptText: qsTr("Forget")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forgetConfirm.close();
            if (root.pendingForgetMoonlight)
                App.connections.forgetMoonlight(root.pendingForgetId);
            else
                App.connections.forgetConnection(root.pendingForgetId);
            root.pendingForgetId = "";
        }
    }
}
