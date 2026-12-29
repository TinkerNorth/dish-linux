// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import Dish.Chrome
import "../kit" as Kit

Item {
    id: dialogs

    required property string desiredPath
    required property string hostName
    required property string detailName
    required property string detailBoundLabel

    signal unbindConfirmed()
    signal leaveDiscardAccepted()
    signal leaveDiscardRejected()

    function openApply() { applyOverlay.open(); }
    function closeApply() { applyOverlay.close(); }
    function openUnbindConfirm() { unbindConfirm.open(); }
    function openLeaveConfirm() { leaveConfirm.open(); }
    function openCustomDialog() { customDialog.open(); }

    function failureMessage(reasonToken) {
        if (reasonToken === "cancelled")
            return "";
        if (reasonToken === "backendUnavailable")
            return qsTranslate("EditBindingPage",
                               "The host’s virtual controller driver isn’t ready. Check Satellite on the PC and try again.");
        if (reasonToken === "replugFailed")
            return qsTranslate("EditBindingPage",
                               "The PC couldn’t switch controller types. The previous type is still active.");
        if (reasonToken === "busy")
            return qsTranslate("EditBindingPage",
                               "The PC is busy right now (all slots or capacity are in use). Try again in a moment.");
        if (reasonToken === "hostUnreachable")
            return qsTranslate("EditBindingPage",
                               "Couldn’t reach %1. Make sure it’s online and try again.").arg(dialogs.hostName);
        if (reasonToken === "bindRejected")
            return qsTranslate("EditBindingPage",
                               "%1 rejected the binding request. Try again or pick another controller type.")
                .arg(dialogs.hostName);
        if (reasonToken === "slotGone")
            return qsTranslate("EditBindingPage",
                               "This controller was disconnected before the binding finished.");
        return qsTranslate("EditBindingPage", "Couldn’t apply the binding. Try again.");
    }

    Kit.ApplyOverlay {
        id: applyOverlay
        cancellable: App.apply.applyCancellable
        steps: [
            { label: qsTranslate("EditBindingPage", "Controller connection"),
              meta: dialogs.desiredPath,
              state: App.apply.applyConnectionState },
            { label: qsTranslate("EditBindingPage", "Destination PC"),
              meta: dialogs.hostName,
              state: App.apply.applyDestinationState }
        ]
        slowHint: App.apply.applyElapsedMs >= 4000
                  ? qsTranslate("EditBindingPage",
                                "Still waiting for the kernel to hand over the controller…")
                  : ""
        onCancelRequested: App.apply.cancelApply()
    }

    Kit.ConfirmDialog {
        id: unbindConfirm
        eyebrow: qsTranslate("EditBindingPage", "Unbind")
        heading: qsTranslate("EditBindingPage", "Unbind %1?").arg(dialogs.detailName)
        bodyText: qsTranslate("EditBindingPage",
                              "Streaming from this controller to %1 will stop immediately.")
                  .arg(dialogs.detailBoundLabel.length > 0
                       ? dialogs.detailBoundLabel : qsTranslate("EditBindingPage", "its PC"))
        acceptText: qsTranslate("EditBindingPage", "Unbind")
        rejectText: qsTranslate("EditBindingPage", "Cancel")
        destructiveAccept: true
        onAccepted: {
            unbindConfirm.close();
            dialogs.unbindConfirmed();
        }
    }

    Kit.ConfirmDialog {
        id: leaveConfirm
        eyebrow: qsTranslate("EditBindingPage", "Unsaved changes")
        heading: qsTranslate("EditBindingPage", "Discard binding edits?")
        bodyText: qsTranslate("EditBindingPage",
                              "Your changes to Destination or Emulate as haven’t been applied yet.")
        acceptText: qsTranslate("EditBindingPage", "Discard")
        rejectText: qsTranslate("EditBindingPage", "Keep editing")
        destructiveAccept: true
        onAccepted: {
            leaveConfirm.close();
            dialogs.leaveDiscardAccepted();
        }
        onRejected: {
            leaveConfirm.close();
            dialogs.leaveDiscardRejected();
        }
    }

    CustomConnectionDialog { id: customDialog }
}
