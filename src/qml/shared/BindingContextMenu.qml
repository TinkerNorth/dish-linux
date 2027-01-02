// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop context menu for BindingCards on Home (D-88, binding-card.json).
// Structure: Open | [Fix, Primary], Edit binding | Unbind (with D-71 confirm).

pragma ComponentBehavior: Bound

import QtQuick
import "../kit" as Kit
import Dish.Chrome

Item {
    id: root
    width: Tokens.s0
    height: Tokens.s0

    property var shellApi: null

    property string menuSlotId: ""
    property string menuSlotName: ""
    property string menuFixText: ""
    property string menuFixKind: ""
    property string menuPrimaryText: ""
    property string menuRecoveryKind: ""
    property string menuBoundConnectionId: ""
    property string menuBoundLabel: ""
    property bool menuIsMoonlightBinding: false

    property string pendingUnbindSlotId: ""
    property string pendingUnbindName: ""
    property string pendingUnbindHostLabel: ""

    signal fixRequested(var bindingData)
    signal primaryRequested(var bindingData)

    function currentActionData() {
        return {
            slotId: root.menuSlotId,
            name: root.menuSlotName,
            fixKind: root.menuFixKind,
            recoveryKind: root.menuRecoveryKind,
            boundConnectionId: root.menuBoundConnectionId,
            boundLabel: root.menuBoundLabel,
            isMoonlightBinding: root.menuIsMoonlightBinding
        };
    }

    function openFor(cardItem, menuX, menuY, bindingData) {
        if (!bindingData)
            return;
        root.menuSlotId = String(bindingData.slotId || "");
        root.menuSlotName = String(bindingData.name || "");
        root.menuFixText = String(bindingData.fixText || "");
        root.menuFixKind = String(bindingData.fixKind || "");
        root.menuPrimaryText = String(bindingData.primaryText || "");
        root.menuRecoveryKind = String(bindingData.recoveryKind || "");
        root.menuBoundConnectionId = String(bindingData.boundConnectionId || "");
        root.menuBoundLabel = String(bindingData.boundLabel || "");
        root.menuIsMoonlightBinding = bindingData.isMoonlightBinding === true;
        menu.popupAt(cardItem, menuX, menuY);
    }

    function buildMenuItems() {
        const list = [{ id: "open", label: qsTr("Open"), group: 0, destructive: false }];
        if (root.menuFixText.length > 0)
            list.push({ id: "fix", label: root.menuFixText, group: 1, destructive: false });
        if (root.menuPrimaryText.length > 0)
            list.push({ id: "primary", label: root.menuPrimaryText, group: 1, destructive: false });
        list.push({ id: "edit", label: qsTr("Edit binding"), group: 1, destructive: false });
        list.push({ id: "unbind", label: qsTr("Unbind"), group: 2, destructive: true });
        return list;
    }

    function openEditBindingPage(slotId, name) {
        if (!root.shellApi)
            return;
        root.shellApi.pushDetail("pages/EditBindingPage.qml",
                                 qsTr("Edit binding"),
                                 { slotId: slotId, slotName: name });
    }

    function performUnbind(slotId, allowUndo) {
        const det = App.controllers.slotDetail(slotId);
        const diag = App.diagnostics.bindingDiagnostics(slotId);
        const wasHostId = App.setup.moonlightBoundHost(slotId) || (det.boundConnectionId || "");
        const wasHostLabel = det.boundLabel || diag.hostLabel || wasHostId;
        const snap = {
            slotId: det.slotId || slotId,
            hostId: wasHostId,
            type: diag.solvedType !== undefined ? diag.solvedType : -1,
            desiredPath: det.desiredPath || "standard",
            motionOn: App.controllers.motionEnabledFor(slotId),
            rumbleOn: App.controllers.rumbleEnabledFor(slotId),
            touchpadMode: diag.touchpadPick !== undefined ? diag.touchpadPick : -1,
            micOn: App.controllers.micEnabledFor(slotId),
            speakerOn: App.controllers.speakerEnabledFor(slotId)
        };
        App.controllers.unbindSlot(slotId);
        if (root.shellApi) {
            if (allowUndo && snap.hostId.length > 0) {
                root.shellApi.toast(qsTr("Unbound from %1").arg(wasHostLabel),
                                    "success",
                                    qsTr("Undo"),
                                    function () {
                                        App.apply.applyBinding(snap.slotId,
                                                         snap.hostId,
                                                         snap.type,
                                                         snap.desiredPath,
                                                         snap.motionOn,
                                                         snap.rumbleOn,
                                                         snap.touchpadMode,
                                                         snap.micOn,
                                                         snap.speakerOn);
                                    });
            } else {
                root.shellApi.toast(qsTr("Binding removed"), "success");
            }
        }
    }

    Kit.DishContextMenu {
        id: menu
        itemsProvider: root.buildMenuItems

        onActionTriggered: function (actionId) {
            if (actionId === "open" || actionId === "edit") {
                root.openEditBindingPage(root.menuSlotId, root.menuSlotName);
            } else if (actionId === "fix") {
                root.fixRequested(root.currentActionData());
            } else if (actionId === "primary") {
                root.primaryRequested(root.currentActionData());
            } else if (actionId === "unbind") {
                const det = App.controllers.slotDetail(root.menuSlotId);
                if (det.streaming === true) {
                    root.pendingUnbindSlotId = root.menuSlotId;
                    root.pendingUnbindName = det.name || root.menuSlotName;
                    root.pendingUnbindHostLabel = det.boundLabel || qsTr("its PC");
                    unbindConfirm.open();
                } else {
                    root.performUnbind(root.menuSlotId, true);
                }
            }
        }
    }

    Kit.ConfirmDialog {
        id: unbindConfirm
        eyebrow: qsTr("Unbind")
        heading: qsTr("Unbind %1?").arg(root.pendingUnbindName)
        bodyText: qsTr("Streaming from this controller to %1 will stop immediately.")
                  .arg(root.pendingUnbindHostLabel)
        acceptText: qsTr("Unbind")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            unbindConfirm.close();
            root.performUnbind(root.pendingUnbindSlotId, false);
            root.pendingUnbindSlotId = "";
        }
    }
}
