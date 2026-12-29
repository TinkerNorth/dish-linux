// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unified Custom connection dialog (D-98): single Address field with parallel
// < 800 ms auto-detection across Satellite, Sunshine, Apollo, Vibepollo, Wolf,
// and Punktfunk. Explicit protocol and custom port overrides live quietly inside
// the collapsed Advanced disclosure.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: dialog

    readonly property var protocolOptions: [
        { token: "auto",      label: qsTr("Auto") },
        { token: "satellite", label: qsTr("Satellite") },
        { token: "moonlight", label: qsTr("Sunshine / Apollo") },
        { token: "punktfunk", label: qsTr("Punktfunk") }
    ]
    property string selectedTransport: "auto"
    property bool advancedExpanded: false
    readonly property bool satelliteApplicable: dialog.selectedTransport === "auto"
                                                || dialog.selectedTransport === "satellite"
    readonly property bool udpPortActive: dialog.satelliteApplicable && dialog.advancedExpanded
    readonly property bool probing: App.connections.customConnectionBusy
    readonly property string errorText: App.connections.customConnectionError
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
    heading: qsTr("Connect by address")
    rejectText: qsTr("Cancel")
    acceptText: dialog.probing ? qsTr("Connecting…") : qsTr("Connect")
    acceptEnabled: !dialog.probing && addressField.text.trim().length > 0
                   && dialog.udpPortError.length === 0

    focus: true

    function protocolLabels() {
        const out = [];
        for (let i = 0; i < dialog.protocolOptions.length; ++i)
            out.push(dialog.protocolOptions[i].label);
        return out;
    }

    function protocolLabelFor(token) {
        for (let i = 0; i < dialog.protocolOptions.length; ++i) {
            if (dialog.protocolOptions[i].token === token)
                return dialog.protocolOptions[i].label;
        }
        return qsTr("Auto");
    }

    function protocolTokenFor(label) {
        for (let i = 0; i < dialog.protocolOptions.length; ++i) {
            if (dialog.protocolOptions[i].label === label)
                return dialog.protocolOptions[i].token;
        }
        return "auto";
    }

    function openPrefilled(address, transport, name, udpPort) {
        if (App.connections.customConnectionBusy)
            App.connections.cancelCustomConnection();
        else
            App.connections.clearCustomConnectionState();
        const t = String(transport || "auto").toLowerCase();
        dialog.selectedTransport = (t === "satellite" || t === "moonlight" || t === "punktfunk")
                                   ? t : "auto";
        const portNum = (udpPort !== undefined && udpPort !== null) ? Number(udpPort) : 0;
        const hasCustomUdp = isFinite(portNum) && Math.floor(portNum) === portNum
                             && portNum >= 1 && portNum <= 65535;
        dialog.advancedExpanded = dialog.selectedTransport !== "auto"
                                  || (hasCustomUdp && portNum !== 9876);
        if (!dialog.opened)
            dialog.open();
        addressField.text = String(address || "");
        nameField.text = String(name || "");
        udpPortField.text = (hasCustomUdp && portNum !== 9876) ? String(portNum) : "";
        addressField.forceActiveFocus();
    }

    function submitConnection() {
        if (dialog.probing)
            return;
        const raw = addressField.text.trim();
        if (raw.length === 0 || dialog.udpPortError.length > 0)
            return;
        const udp = dialog.udpPortActive ? dialog.parsedUdpPort : 0;
        if (dialog.selectedTransport === "auto" && udp === 0)
            App.connections.probeAndConnectAddress(raw, "auto", 0, nameField.text.trim());
        else if (dialog.selectedTransport === "punktfunk")
            App.connections.probeAndConnectAddress(raw, "punktfunk", 0, nameField.text.trim());
        else
            App.connections.addCustomConnection(raw, dialog.selectedTransport, nameField.text.trim(), udp);
    }

    onOpened: {
        App.connections.clearCustomConnectionState();
        addressField.forceActiveFocus();
    }

    onAccepted: dialog.submitConnection()

    onRejected: {
        if (App.connections.customConnectionBusy)
            App.connections.cancelCustomConnection();
    }

    onClosed: {
        if (App.connections.customConnectionBusy)
            App.connections.cancelCustomConnection();
        else
            App.connections.clearCustomConnectionState();
        addressField.clear();
        nameField.clear();
        udpPortField.clear();
        dialog.advancedExpanded = false;
        dialog.selectedTransport = "auto";
    }

    Connections {
        target: App.connections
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
            text: qsTr("Enter an IP address or hostname. Dish checks Satellite, Sunshine, Apollo, and compatible hosts automatically.")
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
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
                    App.connections.clearCustomConnectionState();
            }
            onAccepted: dialog.submitConnection()
        },

        Kit.KitTextField {
            id: nameField
            enabled: !dialog.probing
            Layout.fillWidth: true
            placeholderText: qsTr("Name (optional)")
            Accessible.name: qsTr("PC name")
            onAccepted: dialog.submitConnection()
        },

        Kit.DishButton {
            enabled: !dialog.probing
            variant: Kit.DishButton.Outline
            size: Kit.DishButton.Small
            text: dialog.advancedExpanded
                  ? qsTr("Hide advanced")
                  : qsTr("Advanced")
            onClicked: {
                dialog.advancedExpanded = !dialog.advancedExpanded;
                if (!dialog.advancedExpanded) {
                    dialog.selectedTransport = "auto";
                    udpPortField.clear();
                }
            }
        },

        ColumnLayout {
            visible: dialog.advancedExpanded
            spacing: Tokens.s3
            Layout.fillWidth: true

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Label {
                    text: qsTr("Protocol")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                }

                Kit.SegmentedControl {
                    id: protocolSegment
                    options: dialog.protocolLabels()
                    value: dialog.protocolLabelFor(dialog.selectedTransport)
                    busy: dialog.probing
                    onPicked: function (option) {
                        if (dialog.probing)
                            return;
                        App.connections.clearCustomConnectionState();
                        dialog.selectedTransport = dialog.protocolTokenFor(option);
                        if (!dialog.satelliteApplicable)
                            udpPortField.clear();
                    }
                }
            }

            ColumnLayout {
                visible: dialog.udpPortActive
                spacing: Tokens.s2
                Layout.fillWidth: true

                Label {
                    text: qsTr("Custom UDP streaming port (default 9876)")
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
                            App.connections.clearCustomConnectionState();
                    }
                    onAccepted: dialog.submitConnection()
                }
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
        }
    ]
}
