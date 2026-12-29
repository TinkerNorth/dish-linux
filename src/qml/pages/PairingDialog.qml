// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The single shell-owned pairing dialog (D-68 + D-96 pairing continuity):
// mounted once on AppShell so navigating between Home, Connections, and
// PcDetailPage never destroys, hides, or cancels an active 4-digit pairing key.
//
// Both pairing paths run at once and no tap gates either:
// - Path A: 4 discrete PIN cells over one hidden capture field. A wrong PIN
//   clears the cells and marks the field inline WITHOUT affecting Path B's
//   live 1 Hz m:ss countdown or approval poll.
// - Path B: 4-digit clientPin displayed immediately with a live 1 Hz m:ss
//   countdown, inline "Rename this PC" control, and "Try again" that always
//   mints a distinct fresh 4-digit code.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: pairDialog

    property string serverId: ""
    property string serverName: ""
    property bool submitting: false   // forward submit in flight
    property bool pairedApproved: false
    property bool renameOpen: false
    property bool _clearingOnReject: false

    readonly property bool reverseLive:
        pairDialog.serverId.length > 0
        && App.connections.reversePairing.phase !== "idle"
        && (App.connections.reversePairing.serverId.length === 0
            || App.connections.reversePairing.serverId === pairDialog.serverId)
    // A changed identity or another protocol version ends the request as surely as a decline, and
    // unlike a decline, timeout, closed window, or rate limit, no new code can rescue it.
    readonly property bool reverseEndedInError:
        App.connections.reversePairing.phase === "declined"
        || App.connections.reversePairing.phase === "windowclosed"
        || App.connections.reversePairing.phase === "ratelimited"
        || App.connections.reversePairing.phase === "identitychanged"
        || App.connections.reversePairing.phase === "versionmismatch"
    // Hide the displayed 4-digit code when the PC rejected Path B (window closed
    // or rate-limited) so the user isn't prompted to type an unstaged PIN.
    readonly property bool reversePinVisible:
        pairDialog.reverseLive
        && App.connections.reversePairing.phase !== "windowclosed"
        && App.connections.reversePairing.phase !== "ratelimited"

    property bool pinRejected: false
    property string pinReason: ""
    // The third rejection earns an extra line: by then the likeliest cause is
    // that the satellite re-drew its screen and minted a new code.
    property int rejections: 0

    readonly property int pinLength: App.connections.satellitePinDigits

    readonly property string countdownText: {
        const total = Math.max(0, Number(App.connections.reversePairing.remainingSec || 0));
        const mins = Math.floor(total / 60);
        const secs = total % 60;
        return mins + ":" + (secs < 10 ? "0" : "") + secs;
    }

    readonly property string pinErrorText: {
        if (!pairDialog.pinRejected)
            return "";
        let message;
        if (pairDialog.pinReason === "versionMismatch") {
            message = qsTr("%1 is running a different Satellite version. Update both, then pair again.")
                        .arg(pairDialog.serverName);
        } else if (pairDialog.pinReason === "unreachable") {
            message = qsTr("Couldn’t reach %1. Make sure it’s on and on your network.")
                        .arg(pairDialog.serverName);
        } else if (pairDialog.pinReason === "pending") {
            message = qsTr("%1 hasn’t approved the pairing yet.").arg(pairDialog.serverName);
        } else if (pairDialog.pinReason === "pairingWindowClosed") {
            message = qsTr("Open Pair a device on %1 first, then enter the PIN.")
                        .arg(pairDialog.serverName);
        } else if (pairDialog.pinReason === "pinBurned") {
            message = qsTr("Too many wrong PINs. Wait for a fresh PIN on %1 and try again.")
                        .arg(pairDialog.serverName);
        } else {
            message = qsTr("That PIN wasn’t accepted. Check the code on %1 and try again.")
                        .arg(pairDialog.serverName);
        }
        if (pairDialog.rejections >= 3) {
            message += " " + qsTr("The code changes if the Satellite screen was refreshed.");
        }
        return message;
    }

    eyebrow: qsTr("Pairing")
    heading: qsTr("Pair with %1").arg(pairDialog.serverName)
    preferredWidth: 430
    rejectText: qsTr("Cancel")
    acceptText: pairDialog.submitting ? qsTr("Pairing…") : qsTr("Pair")
    acceptEnabled: pinInput.text.length === pairDialog.pinLength && !pairDialog.submitting

    // The sheet owns the keyboard while it is up; Popup hands focus back on close.
    focus: true

    function openFor(id, name) {
        const sameActiveAttempt = id.length > 0
            && App.connections.reversePairing.phase === "awaiting"
            && App.connections.reversePairing.serverId === id
            && App.connections.reversePairing.pin.length === pairDialog.pinLength;
        pairDialog.serverId = id;
        pairDialog.serverName = name;
        if (!sameActiveAttempt) {
            pairDialog.submitting = false;
            pairDialog.pairedApproved = false;
            pairDialog.pinRejected = false;
            pairDialog.pinReason = "";
            pairDialog.rejections = 0;
            pairDialog.renameOpen = false;
            pinInput.clear();
            // Cancel first: a stale phase from an earlier sheet must not leak in
            // when this id doesn't resolve.
            App.connections.cancelReversePairing();
            if (id.length > 0)
                App.connections.requestReversePairing(id);
        }
        if (!pairDialog.visible)
            pairDialog.open();
    }

    onOpened: pinInput.forceActiveFocus()

    body: [
        Label {
            text: qsTr("Enter the 4-digit PIN shown on the Satellite’s screen.")
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },

        Item {
            id: pinBlock
            implicitHeight: cellRow.implicitHeight
            Layout.fillWidth: true

            Row {
                id: cellRow
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Tokens.s4

                Repeater {
                    model: pairDialog.pinLength

                    delegate: Rectangle {
                        id: cell
                        required property int index

                        // The cell the next digit lands in carries the caret.
                        readonly property bool armed: pinInput.activeFocus
                                                      && cell.index === Math.min(
                                                          pinInput.text.length,
                                                          pairDialog.pinLength - 1)

                        implicitWidth: Math.max(40, Math.round(Tokens.textHero * 1.6))
                        implicitHeight: Math.max(48, Math.round(Tokens.textHero * 1.9))
                        radius: Tokens.radiusButton
                        color: Theme.surfaceDim
                        border.width: 1
                        border.color: pairDialog.pinRejected ? Theme.error
                                    : cell.armed ? Theme.primary
                                    : Theme.outline

                        Label {
                            anchors.centerIn: parent
                            text: cell.index < pinInput.text.length
                                  ? pinInput.text.charAt(cell.index) : ""
                            color: Theme.onSurface
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textHero
                        }
                    }
                }
            }

            // Invisible, but live: it owns the clicks, focus, paste and input
            // hints for the whole block; the cells only render its text.
            TextInput {
                id: pinInput
                objectName: "pairingPinInput"
                anchors.fill: cellRow
                opacity: 0
                enabled: !pairDialog.submitting
                inputMethodHints: Qt.ImhDigitsOnly
                // Deliberately longer than the PIN: maximumLength truncates a
                // pasted "408 192" BEFORE the separators are stripped.
                maximumLength: 24
                activeFocusOnTab: true

                Accessible.role: Accessible.EditableText
                Accessible.name: qsTr("Pairing PIN, 4 digits")
                Accessible.description: pairDialog.pinErrorText

                onTextChanged: {
                    const cleaned = pinInput.text.replace(/[^0-9]/g, "")
                                                 .substring(0, pairDialog.pinLength);
                    if (cleaned !== pinInput.text)
                        pinInput.text = cleaned;
                    // Typing is the user answering the error; programmatic clear
                    // on wrong PIN must keep the inline error visible.
                    if (pairDialog.pinRejected && !pairDialog._clearingOnReject)
                        pairDialog.pinRejected = false;
                }

                onAccepted: {
                    if (pairDialog.acceptEnabled)
                        pairDialog.accepted();
                }
            }
        },

        Label {
            objectName: "pairingPinErrorLabel"
            visible: pairDialog.pinErrorText.length > 0
            text: pairDialog.pinErrorText
            color: Theme.error
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
            Layout.fillWidth: true

            Accessible.role: Accessible.AlertMessage
            Accessible.name: text
        },

        RowLayout {
            visible: pairDialog.reverseLive
            spacing: Tokens.s4
            Layout.fillWidth: true
            Layout.topMargin: Tokens.s2

            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.outline }
            Label {
                text: qsTr("or")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.outline }
        },

        Label {
            visible: pairDialog.reversePinVisible
            textFormat: Text.StyledText
            text: qsTr("Type this PIN on <b>%1</b> to approve the pairing.")
                      .arg(pairDialog.serverName)
            color: Theme.muted
            font.pixelSize: Tokens.textSummary
            lineHeight: 1.5
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        },
        RowLayout {
            visible: pairDialog.reversePinVisible
            spacing: Tokens.s4
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: Tokens.s3
            Layout.bottomMargin: Tokens.s3

            Repeater {
                model: pairDialog.pinLength
                delegate: Rectangle {
                    id: reverseCell
                    required property int index

                    implicitWidth: Math.max(40, Math.round(Tokens.textHero * 1.6))
                    implicitHeight: Math.max(48, Math.round(Tokens.textHero * 1.9))
                    radius: Tokens.radiusButton
                    color: Theme.surfaceDim
                    border.width: 1
                    border.color: Theme.outline

                    Label {
                        anchors.centerIn: parent
                        text: {
                            const pin = App.connections.reversePairing.pin || "";
                            return reverseCell.index < pin.length ? pin.charAt(reverseCell.index)
                                                                  : "";
                        }
                        color: Theme.primary
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textHero
                    }
                }
            }
        },
        GridLayout {
            visible: pairDialog.reverseLive
            columns: Tokens.textScale >= 1.5 ? 1 : 4
            columnSpacing: Tokens.s5
            rowSpacing: Tokens.s3
            Layout.fillWidth: true

            Kit.DishProgressBar {
                visible: App.connections.reversePairing.phase === "awaiting"
                indeterminate: true
                Layout.preferredWidth: 60
            }
            Label {
                objectName: "pairingReverseStatusLabel"
                text: App.connections.reversePairing.phase === "awaiting"
                          ? qsTr("Waiting for approval on the satellite…")
                      : App.connections.reversePairing.phase === "approved"
                          ? qsTr("Approved. Connecting…")
                      : App.connections.reversePairing.phase === "declined"
                          ? qsTr("The operator declined the pairing.")
                      : App.connections.reversePairing.phase === "timedout"
                          ? qsTr("No approval. The code expired.")
                      : App.connections.reversePairing.phase === "windowclosed"
                          ? qsTr("Click Open pairing window in Satellite on %1 first, or enter its PIN above.")
                                .arg(pairDialog.serverName)
                      : App.connections.reversePairing.phase === "ratelimited"
                          ? (App.connections.reversePairing.retryAfterSec > 0
                                 ? qsTr("Too many pairing attempts. Wait %1 s, then try again.")
                                       .arg(App.connections.reversePairing.retryAfterSec)
                                 : qsTr("Too many pairing attempts. Wait a moment, then try again."))
                      : App.connections.reversePairing.phase === "identitychanged"
                          ? qsTr("This satellite's security identity changed. If it was reinstalled, forget it here and pair again.")
                      : App.connections.reversePairing.phase === "versionmismatch"
                          ? qsTr("%1 is running a different Satellite version. Update both, then pair again.")
                                .arg(pairDialog.serverName)
                      : ""
                color: pairDialog.reverseEndedInError ? Theme.error
                     : App.connections.reversePairing.phase === "approved" ? Theme.success
                     : Theme.muted
                font.pixelSize: Tokens.textSummary
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Kit.DishButton {
                id: tryAgainBtn
                objectName: "pairingTryAgainButton"
                text: qsTr("Try again")
                variant: Kit.DishButton.Outline
                size: Kit.DishButton.Small
                visible: App.connections.reversePairing.phase === "declined"
                         || App.connections.reversePairing.phase === "timedout"
                         || App.connections.reversePairing.phase === "windowclosed"
                         || App.connections.reversePairing.phase === "ratelimited"
                onClicked: App.connections.requestReversePairing(pairDialog.serverId)
            }
            Label {
                id: countdownLabel
                objectName: "pairingCountdownLabel"
                visible: App.connections.reversePairing.phase === "awaiting"
                text: pairDialog.countdownText
                color: Theme.muted
                font: Tokens.monoTabularFont
            }
        },

        // Inline "Rename this PC" so the user can recognize this machine on
        // Satellite's approval screen without leaving pairing.
        ColumnLayout {
            visible: pairDialog.reverseLive
            Layout.fillWidth: true
            Layout.topMargin: Tokens.s2
            spacing: Tokens.s2

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Label {
                    text: qsTr("Device name: %1").arg(App.settings.deviceName)
                    color: Theme.mutedStrong
                    font.pixelSize: Tokens.textDetail
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Kit.DishButton {
                    objectName: "pairingRenameToggle"
                    text: pairDialog.renameOpen ? qsTr("Cancel") : qsTr("Rename this PC")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    onClicked: {
                        pairDialog.renameOpen = !pairDialog.renameOpen;
                        if (pairDialog.renameOpen) {
                            renameInput.text = App.settings.deviceName;
                            renameInput.forceActiveFocus();
                            renameInput.selectAll();
                        } else {
                            pinInput.forceActiveFocus();
                        }
                    }
                }
            }

            RowLayout {
                visible: pairDialog.renameOpen
                Layout.fillWidth: true
                spacing: Tokens.s3

                Kit.KitTextField {
                    id: renameInput
                    objectName: "pairingRenameField"
                    Layout.fillWidth: true
                    placeholderText: App.settings.defaultDeviceName
                    onAccepted: {
                        const trimmed = renameInput.text.trim();
                        if (trimmed.length > 0) {
                            App.settings.setDeviceName(trimmed);
                            pairDialog.renameOpen = false;
                            pinInput.forceActiveFocus();
                        }
                    }
                }

                Kit.DishButton {
                    objectName: "pairingRenameSaveButton"
                    text: qsTr("Save")
                    variant: Kit.DishButton.Outline
                    size: Kit.DishButton.Small
                    enabled: renameInput.text.trim().length > 0
                    onClicked: {
                        App.settings.setDeviceName(renameInput.text.trim());
                        pairDialog.renameOpen = false;
                        pinInput.forceActiveFocus();
                    }
                }
            }
        }
    ]

    onAccepted: {
        pairDialog.submitting = true;
        pairDialog.pinRejected = false;
        App.connections.pairByServerId(pairDialog.serverId, pinInput.text);
    }
    onRejected: {
        App.connections.cancelReversePairing();
        if (pairDialog.serverId.length > 0)
            App.connections.abandonPairing(pairDialog.serverId);
    }

    Connections {
        target: App
        enabled: pairDialog.visible

        function onErrorMessage(message) { pairDialog.submitting = false; }
    }
    Connections {
        target: App.connections
        function onPairingSucceeded() {
            pairDialog.pairedApproved = true;
            pairDialog.close();
        }
        function onReversePairingChanged() {
            if (App.connections.reversePairing.phase === "approved") {
                pairDialog.pairedApproved = true;
                pairDialog.close();
            }
        }
        // Keyed by the STABLE server id: clears PinCells and marks the inline
        // error WITHOUT disturbing Path B's live m:ss countdown or poll.
        function onPairingFailed(failedServerId, reasonToken) {
            if (failedServerId !== pairDialog.serverId)
                return;
            pairDialog.submitting = false;
            pairDialog.rejections += 1;
            pairDialog.pinReason = reasonToken;
            pairDialog._clearingOnReject = true;
            pinInput.clear();
            pairDialog._clearingOnReject = false;
            pairDialog.pinRejected = true;
            pinInput.forceActiveFocus();
        }
    }

    onClosed: {
        if (!pairDialog.pairedApproved && App.connections.reversePairing.phase !== "approved") {
            App.connections.cancelReversePairing();
            if (pairDialog.serverId.length > 0)
                App.connections.abandonPairing(pairDialog.serverId);
        }
        pairDialog._clearingOnReject = true;
        pinInput.clear();
        pairDialog._clearingOnReject = false;
        pairDialog.submitting = false;
        pairDialog.pinRejected = false;
        pairDialog.rejections = 0;
        pairDialog.renameOpen = false;
    }
}
