// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop context menu for ControllerCards on Controllers (D-88, controller-card.json).
// Structure: Open | [Switch], Bind / Open binding, [Configure controls] | [Unbind].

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
    property bool menuSlotBound: false
    property bool menuSlotRemappable: false
    property bool menuSlotBindable: true
    property bool menuCanSwitchDirect: false

    property string pendingUnbindSlotId: ""
    property string pendingUnbindName: ""
    property string pendingUnbindHostLabel: ""

    function openFor(cardItem, menuX, menuY, slotData) {
        if (!slotData)
            return;
        root.menuSlotId = String(slotData.slotId || "");
        root.menuSlotName = String(slotData.name || "");
        root.menuSlotBound = Boolean(slotData.bound);
        root.menuSlotRemappable = Boolean(slotData.remappable);
        root.menuSlotBindable = slotData.bindable !== undefined ? Boolean(slotData.bindable) : true;
        root.menuCanSwitchDirect = Boolean(slotData.canSwitchDirect);
        menu.popupAt(cardItem, menuX, menuY);
    }

    function buildMenuItems() {
        const list = [{ id: "open", label: qsTr("Open"), group: 0, destructive: false }];
        if (root.menuCanSwitchDirect)
            list.push({ id: "switchDirect", label: qsTr("Switch"), group: 1, destructive: false });
        if (root.menuSlotBound || root.menuSlotBindable) {
            list.push({
                id: "bind",
                label: root.menuSlotBound ? qsTr("Open binding") : qsTr("Bind"),
                group: 1,
                destructive: false
            });
        }
        if (root.menuSlotRemappable)
            list.push({ id: "remap", label: qsTr("Configure controls"), group: 1, destructive: false });
        if (root.menuSlotBound)
            list.push({ id: "unbind", label: qsTr("Unbind"), group: 2, destructive: true });
        return list;
    }

    function openControllerPage(slotId, name) {
        if (!root.shellApi)
            return;
        root.shellApi.pushDetail("pages/ControllerPage.qml",
                                 name.length > 0 ? name : qsTr("Controller"),
                                 { slotId: slotId, slotName: name });
    }

    function openBindingPage(slotId, name, bound) {
        if (!root.shellApi)
            return;
        root.shellApi.pushDetail("pages/EditBindingPage.qml",
                                 bound ? qsTr("Edit binding") : qsTr("Add a binding"),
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
            if (actionId === "open") {
                root.openControllerPage(root.menuSlotId, root.menuSlotName);
            } else if (actionId === "switchDirect") {
                App.controllers.setSlotPath(root.menuSlotId, "direct");
            } else if (actionId === "bind") {
                root.openBindingPage(root.menuSlotId, root.menuSlotName, root.menuSlotBound);
            } else if (actionId === "remap") {
                if (root.shellApi) {
                    root.shellApi.pushDetail("pages/ControlsRemapPage.qml",
                                             qsTr("Configure controls"),
                                             { slotId: root.menuSlotId,
                                               slotName: root.menuSlotName });
                }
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
