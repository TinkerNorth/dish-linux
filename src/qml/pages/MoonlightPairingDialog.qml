// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared Moonlight pairing PIN dialog (Sunshine / Apollo / Wolf). Displays the
// C++-minted 4-digit PIN for the user to enter on the host PC and tracks
// approval or refusal inline.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: pairSheet

    property string hostId: ""
    property string hostName: ""
    property bool rejected: false
    property string reason: ""

    readonly property string pin: App.moonlightPairingPin

    eyebrow: qsTr("Pairing")
    heading: qsTr("Pair with %1").arg(pairSheet.hostName)
    rejectText: qsTr("Cancel")
    acceptText: qsTr("Done")
    acceptEnabled: false

    function openFor(id, name) {
        pairSheet.hostId = id;
        pairSheet.hostName = name;
        pairSheet.rejected = false;
        pairSheet.reason = "";
        pairSheet.open();
        App.pairMoonlight(id);
    }

    function pairFailedText(reasonToken) {
        switch (reasonToken) {
        case "unreachable":
            return qsTr("%1 did not answer. Check that it is switched on and on this network.")
                     .arg(pairSheet.hostName);
        case "declined":
            return qsTr("%1 turned the request down. Check that pairing is allowed on the host.")
                     .arg(pairSheet.hostName);
        case "crypto":
            return qsTr("Dish could not prepare its own identity for pairing. Try again.");
        default:
            return qsTr("Check that the code went into the right host, then try again.");
        }
    }

    onRejected: App.cancelMoonlightPairing()

    onClosed: {
        if (App.moonlightPairingActive && App.moonlightPairingHost === pairSheet.hostId)
            App.cancelMoonlightPairing();
    }

    Connections {
        target: App
        enabled: pairSheet.visible

        function onMoonlightChanged() {
            if (!pairSheet.visible || pairSheet.hostId.length === 0)
                return;
            const session = App.moonlightSession(pairSheet.hostId, "");
            if (session.trust === "paired") {
                pairSheet.rejected = false;
                pairSheet.close();
                App.refreshMoonlightApps(pairSheet.hostId);
                return;
            }
            pairSheet.rejected = session.state === "pairingRefused";
            pairSheet.reason = session.pairingReason !== undefined ? session.pairingReason : "";
        }
    }

    body: [
        Label {
            text: qsTr("Type %1 into the Moonlight or Sunshine page on %2.")
                      .arg(pairSheet.pin).arg(pairSheet.hostName)
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },
        RowLayout {
            spacing: Tokens.s4
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Tokens.s3
            Layout.bottomMargin: Tokens.s3

            Repeater {
                model: 4
                delegate: Rectangle {
                    id: pinCell
                    required property int index

                    implicitWidth: Math.max(Tokens.s11, Math.round(Tokens.textHero * 1.6))
                    implicitHeight: Math.max(Tokens.hitRow, Math.round(Tokens.textHero * 1.9))
                    radius: Tokens.radiusButton
                    color: Theme.surfaceDim
                    border.width: 1
                    border.color: pairSheet.rejected ? Theme.error : Theme.outline

                    Label {
                        anchors.centerIn: parent
                        text: pinCell.index < pairSheet.pin.length
                              ? pairSheet.pin.charAt(pinCell.index) : ""
                        color: Theme.primary
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textHero
                    }
                }
            }
        },
        RowLayout {
            spacing: Tokens.s5
            Layout.fillWidth: true

            Kit.DishProgressBar {
                visible: !pairSheet.rejected
                indeterminate: true
                Layout.preferredWidth: Tokens.s11 * 2
            }
            Label {
                text: pairSheet.rejected ? pairSheet.pairFailedText(pairSheet.reason)
                                         : qsTr("Waiting for the host to accept the PIN…")
                color: pairSheet.rejected ? Theme.error : Theme.muted
                font.pixelSize: Tokens.textSummary
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.DishButton {
                visible: pairSheet.rejected
                text: qsTr("New code")
                variant: Kit.DishButton.Outline
                size: Kit.DishButton.Small
                onClicked: pairSheet.openFor(pairSheet.hostId, pairSheet.hostName)
            }
        }
    ]
}
