// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared desktop context menu for PcCards (Satellite and Moonlight, saved and
// found) across Home and Connections. Honors D-49 ownership and D-71 Forget
// confirmation with carried-pad listing.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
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
    readonly property bool showGroup2: root.showPair || root.showCancel || root.showDisconnect
                                       || root.showConnect || root.showCopyAddress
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

    Kit.ContextMenu {
        id: menu

        MenuItem {
            id: openItem
            visible: root.showOpen
            enabled: openItem.visible
            height: openItem.visible ? openItem.implicitHeight : Tokens.s0
            text: qsTr("Open")
            contentItem: Label {
                text: openItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: openItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
                if (root.shellApi)
                    root.shellApi.pushDetail("pages/PcDetailPage.qml",
                                             root.menuPcLabel.length > 0 ? root.menuPcLabel : qsTr("PC"),
                                             { connectionId: root.menuPcId });
            }
        }

        MenuSeparator {
            id: actionSep
            visible: root.showOpen && root.showGroup2
            height: actionSep.visible ? actionSep.implicitHeight : Tokens.s0
            topPadding: actionSep.visible ? Tokens.s2 : Tokens.s0
            bottomPadding: actionSep.visible ? Tokens.s2 : Tokens.s0
            contentItem: Rectangle {
                implicitWidth: Tokens.menuMinWidth
                implicitHeight: actionSep.visible ? 1 : Tokens.s0
                color: Theme.outlineSubtle
            }
        }

        MenuItem {
            id: pairItem
            visible: root.showPair
            enabled: pairItem.visible
            height: pairItem.visible ? pairItem.implicitHeight : Tokens.s0
            text: qsTr("Pair")
            contentItem: Label {
                text: pairItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: pairItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
                if (root.menuPcKind === "moonlight")
                    root.pairMoonlightRequested(root.menuPcId, root.menuPcLabel);
                else
                    root.pairSatelliteRequested(root.menuPcId, root.menuPcLabel);
            }
        }

        MenuItem {
            id: cancelItem
            visible: root.showCancel
            enabled: cancelItem.visible
            height: cancelItem.visible ? cancelItem.implicitHeight : Tokens.s0
            text: qsTr("Cancel")
            contentItem: Label {
                text: cancelItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: cancelItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: App.connections.disconnectConnection(root.menuPcId)
        }

        MenuItem {
            id: disconnectItem
            visible: root.showDisconnect
            enabled: disconnectItem.visible
            height: disconnectItem.visible ? disconnectItem.implicitHeight : Tokens.s0
            text: qsTr("Disconnect")
            contentItem: Label {
                text: disconnectItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: disconnectItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: App.connections.disconnectConnection(root.menuPcId)
        }

        MenuItem {
            id: connectItem
            visible: root.showConnect
            enabled: connectItem.visible
            height: connectItem.visible ? connectItem.implicitHeight : Tokens.s0
            text: qsTr("Connect")
            contentItem: Label {
                text: connectItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: connectItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: App.connections.reconnectConnection(root.menuPcId)
        }

        MenuItem {
            id: copyAddressItem
            visible: root.showCopyAddress
            enabled: copyAddressItem.visible
            height: copyAddressItem.visible ? copyAddressItem.implicitHeight : Tokens.s0
            text: qsTr("Copy address")
            contentItem: Label {
                text: copyAddressItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: copyAddressItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
                App.copyToClipboard(root.menuPcAddress);
                if (root.shellApi)
                    root.shellApi.toast(qsTr("Address copied."), "success");
            }
        }

        MenuSeparator {
            id: forgetSep
            visible: root.showForget
            height: forgetSep.visible ? forgetSep.implicitHeight : Tokens.s0
            topPadding: forgetSep.visible ? Tokens.s2 : Tokens.s0
            bottomPadding: forgetSep.visible ? Tokens.s2 : Tokens.s0
            contentItem: Rectangle {
                implicitWidth: Tokens.menuMinWidth
                implicitHeight: forgetSep.visible ? 1 : Tokens.s0
                color: Theme.outlineSubtle
            }
        }

        MenuItem {
            id: forgetItem
            visible: root.showForget
            enabled: forgetItem.visible
            height: forgetItem.visible ? forgetItem.implicitHeight : Tokens.s0
            text: qsTr("Forget PC…")
            contentItem: Label {
                text: forgetItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.error
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: forgetItem.highlighted ? Theme.errorFill : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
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
