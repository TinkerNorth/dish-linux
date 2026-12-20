// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unified Custom connection dialog (D-68, D-83.4): connects to either a
// Satellite PC (IPv4/hostname) or a Moonlight host (IPv4/IPv6/hostname) by
// host[:port] with an explicit transport selector.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: dialog

    readonly property var transportLabels: [qsTr("Auto"), qsTr("Satellite"), qsTr("Moonlight")]
    property string selectedTransport: "auto"
    property bool advancedExpanded: false
    readonly property bool satelliteApplicable: dialog.selectedTransport !== "moonlight"
    readonly property bool udpPortActive: dialog.satelliteApplicable && dialog.advancedExpanded
    readonly property bool probing: App.customConnectionBusy
    readonly property string errorText: App.customConnectionError
    readonly property string udpPortText: udpPortField.text.trim()
    readonly property int parsedUdpPort: {
        if (!dialog.udpPortActive || dialog.udpPortText.length === 0)
            return 0;
        if (!/^[0-9]{1,5}$/.test(dialog.udpPortText))
            return -1;
        const parsed = parseInt(dialog.udpPortText, 10);
        return (parsed >= 1 && parsed <= 65535) ? parsed : -1;
    }
    readonly property string udpPortError:
        (dialog.udpPortActive && dialog.parsedUdpPort < 0)
        ? qsTr("UDP port must be between 1 and 65535.") : ""

    signal submitted(string transport, bool pairingStarted)

    eyebrow: qsTr("Connections")
    heading: qsTr("Custom connection")
    rejectText: qsTr("Cancel")
    acceptText: dialog.probing ? qsTr("Connecting…") : qsTr("Connect")
    acceptEnabled: !dialog.probing && addressField.text.trim().length > 0
                   && dialog.udpPortError.length === 0

    focus: true

    function transportLabelFor(token) {
        if (token === "satellite")
            return qsTr("Satellite");
        if (token === "moonlight")
            return qsTr("Moonlight");
        return qsTr("Auto");
    }

    function openPrefilled(address, transport, name, udpPort) {
        if (App.customConnectionBusy)
            App.cancelCustomConnection();
        else
            App.clearCustomConnectionState();
        const t = String(transport || "auto").toLowerCase();
        dialog.selectedTransport = (t === "satellite" || t === "moonlight") ? t : "auto";
        const portNum = (udpPort !== undefined && udpPort !== null) ? Number(udpPort) : 0;
        const hasCustomUdp = isFinite(portNum) && Math.floor(portNum) === portNum
                             && portNum >= 1 && portNum <= 65535;
        dialog.advancedExpanded = dialog.selectedTransport !== "moonlight"
                                  && hasCustomUdp && portNum !== 9876;
        if (!dialog.opened)
            dialog.open();
        addressField.text = String(address || "");
        nameField.text = String(name || "");
        udpPortField.text = dialog.advancedExpanded ? String(portNum) : "";
        addressField.forceActiveFocus();
    }

    function submitConnection() {
        if (dialog.probing)
            return;
        const raw = addressField.text.trim();
        if (raw.length === 0 || dialog.udpPortError.length > 0)
            return;
        const udp = dialog.udpPortActive ? dialog.parsedUdpPort : 0;
        App.addCustomConnection(raw, dialog.selectedTransport, nameField.text.trim(), udp);
    }

    onOpened: {
        App.clearCustomConnectionState();
        addressField.forceActiveFocus();
    }

    onAccepted: dialog.submitConnection()

    onRejected: {
        if (App.customConnectionBusy)
            App.cancelCustomConnection();
    }

    onClosed: {
        if (App.customConnectionBusy)
            App.cancelCustomConnection();
        else
            App.clearCustomConnectionState();
        addressField.clear();
        nameField.clear();
        udpPortField.clear();
        dialog.advancedExpanded = false;
        dialog.selectedTransport = "auto";
    }

    Connections {
        target: App
        enabled: dialog.visible

        function onCustomConnectionSucceeded(transport, pairingStarted) {
            addressField.clear();
            nameField.clear();
            udpPortField.clear();
            dialog.advancedExpanded = false;
            dialog.close();
            dialog.submitted(transport, pairingStarted);
        }
    }

    body: [
        Label {
            text: qsTr("Enter a PC address or hostname. Pick Satellite or Moonlight, or leave Auto to detect by port.")
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },

        Kit.SegmentedControl {
            id: transportSegment
            options: dialog.transportLabels
            value: dialog.transportLabelFor(dialog.selectedTransport)
            busy: dialog.probing
            onPicked: function (option) {
                if (dialog.probing)
                    return;
                App.clearCustomConnectionState();
                if (option === qsTr("Satellite")) {
                    dialog.selectedTransport = "satellite";
                } else if (option === qsTr("Moonlight")) {
                    dialog.selectedTransport = "moonlight";
                    dialog.advancedExpanded = false;
                    udpPortField.clear();
                } else {
                    dialog.selectedTransport = "auto";
                }
            }
        },

        Kit.KitTextField {
            id: addressField
            Layout.fillWidth: true
            enabled: !dialog.probing
            hasError: dialog.errorText.length > 0
            placeholderText: qsTr("192.168.1.50 or hostname[:port]")
            Accessible.name: qsTr("PC address")
            onTextChanged: {
                if (!dialog.probing && dialog.errorText.length > 0)
                    App.clearCustomConnectionState();
            }
            onAccepted: dialog.submitConnection()
        },

        Kit.KitTextField {
            id: nameField
            enabled: !dialog.probing
            Layout.fillWidth: true
            placeholderText: qsTr("Name (optional)")
            Accessible.name: qsTr("Host name")
            onAccepted: dialog.submitConnection()
        },

        Kit.DishButton {
            visible: dialog.satelliteApplicable
            enabled: !dialog.probing
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            text: dialog.advancedExpanded
                  ? qsTr("Hide UDP streaming port")
                  : qsTr("Custom UDP streaming port (default 9876)")
            onClicked: {
                dialog.advancedExpanded = !dialog.advancedExpanded;
                if (!dialog.advancedExpanded)
                    udpPortField.clear();
            }
        },

        ColumnLayout {
            visible: dialog.udpPortActive
            spacing: Tokens.s2
            Layout.fillWidth: true

            Label {
                text: qsTr("UDP streaming port (default 9876)")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Kit.KitTextField {
                id: udpPortField
                Layout.fillWidth: true
                enabled: !dialog.probing
                inputMethodHints: Qt.ImhDigitsOnly
                maximumLength: 5
                hasError: dialog.udpPortError.length > 0
                errorText: dialog.udpPortError
                placeholderText: "9876"
                Accessible.name: qsTr("UDP streaming port")
                onTextChanged: {
                    if (!dialog.probing && dialog.errorText.length > 0)
                        App.clearCustomConnectionState();
                }
                onAccepted: dialog.submitConnection()
            }
        },

        RowLayout {
            visible: dialog.probing
            spacing: Tokens.s4
            Layout.fillWidth: true

            Kit.DishProgressBar {
                indeterminate: true
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("Connecting…")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
            }
        },

        Label {
            visible: dialog.errorText.length > 0
            text: dialog.errorText
            color: Theme.error
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
            Layout.fillWidth: true

            Accessible.role: Accessible.AlertMessage
            Accessible.name: text
        },

        Label {
            text: qsTr("Satellite uses IPv4 over LAN or Tailscale (HTTPS control port 9443, UDP streaming port 9876). Use Moonlight or port 47989 for Sunshine, Apollo, or Wolf.")
            color: Theme.mutedStrong
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    ]
}
