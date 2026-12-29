// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome
import "../kit" as Kit

Item {
    id: dialogs

    required property string hostName
    required property string hostId
    required property int slowHintAfterMs

    readonly property bool anyVisible: applyOverlay.visible || discardConfirm.visible
                                       || padBlocker.visible || hostBlocker.visible
    readonly property bool applyVisible: applyOverlay.visible

    signal discardAccepted()
    signal discardRejected()

    function openDiscard() { discardConfirm.open(); }
    function openApply() { applyOverlay.open(); }
    function closeApply() { applyOverlay.close(); }
    function setPadBlocked(blocked) {
        if (blocked)
            padBlocker.open();
        else
            padBlocker.close();
    }
    function setHostBlocked(blocked) {
        if (blocked)
            hostBlocker.open();
        else
            hostBlocker.close();
    }

    Kit.ConfirmDialog {
        id: discardConfirm
        eyebrow: qsTranslate("SetupWizardPage", "Setup")
        heading: qsTranslate("SetupWizardPage", "Leave setup?")
        bodyText: qsTranslate("SetupWizardPage",
                              "Nothing has been sent yet. Your answers will be discarded.")
        acceptText: qsTranslate("SetupWizardPage", "Discard")
        rejectText: qsTranslate("SetupWizardPage", "Keep setting up")
        destructiveAccept: true

        onAccepted: {
            discardConfirm.close();
            dialogs.discardAccepted();
        }
        onRejected: dialogs.discardRejected()
    }

    Kit.ApplyOverlay {
        id: applyOverlay
        steps: [
            {
                "label": qsTranslate("SetupWizardPage", "Connection"),
                "meta": App.apply.applyConnectionState === "skipped"
                        ? qsTranslate("SetupWizardPage", "standard · kept")
                        : qsTranslate("SetupWizardPage", "switching path"),
                "state": App.apply.applyConnectionState === "skipped"
                         ? "done" : App.apply.applyConnectionState
            },
            {
                "label": qsTranslate("SetupWizardPage", "Destination"),
                "meta": qsTranslate("SetupWizardPage", "sending descriptor"),
                "state": App.apply.applyDestinationState
            }
        ]
        cancellable: App.apply.applyCancellable
        slowHint: (App.apply.applyConnectionState === "active"
                   && App.apply.applyElapsedMs >= dialogs.slowHintAfterMs)
                  ? qsTranslate("SetupWizardPage",
                                "Handing the device over can take a few seconds.") : ""

        onCancelRequested: App.apply.cancelApply()
    }

    Kit.BlockerDialog { id: padBlocker; kind: Kit.BlockerDialog.ControllerUnplugged }

    Kit.BlockerDialog {
        id: hostBlocker
        kind: Kit.BlockerDialog.ConnectionLost
        hostName: dialogs.hostName
        onReconnectRequested: {
            App.connections.reconnectConnection(dialogs.hostId);
            hostBlocker.close();
        }
    }
}
