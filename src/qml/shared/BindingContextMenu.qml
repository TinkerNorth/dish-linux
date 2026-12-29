// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop context menu for BindingCards on Home (D-88, binding-card.json).
// Structure: Open | [Fix, Primary], Edit binding | Unbind (with D-71 confirm).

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

    Kit.ContextMenu {
        id: menu

        MenuItem {
            id: openItem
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
            onTriggered: root.openEditBindingPage(root.menuSlotId, root.menuSlotName)
        }

        MenuSeparator {
            id: actionSep
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            contentItem: Rectangle {
                implicitWidth: Tokens.menuMinWidth
                implicitHeight: 1
                color: Theme.outlineSubtle
            }
        }

        MenuItem {
            id: fixItem
            visible: root.menuFixText.length > 0
            enabled: fixItem.visible
            height: fixItem.visible ? fixItem.implicitHeight : Tokens.s0
            text: root.menuFixText
            contentItem: Label {
                text: fixItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: fixItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: root.fixRequested(root.currentActionData())
        }

        MenuItem {
            id: primaryItem
            visible: root.menuPrimaryText.length > 0
            enabled: primaryItem.visible
            height: primaryItem.visible ? primaryItem.implicitHeight : Tokens.s0
            text: root.menuPrimaryText
            contentItem: Label {
                text: primaryItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: primaryItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: root.primaryRequested(root.currentActionData())
        }

        MenuItem {
            id: editItem
            text: qsTr("Edit binding")
            contentItem: Label {
                text: editItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: editItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: root.openEditBindingPage(root.menuSlotId, root.menuSlotName)
        }

        MenuSeparator {
            id: unbindSep
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            contentItem: Rectangle {
                implicitWidth: Tokens.menuMinWidth
                implicitHeight: 1
                color: Theme.outlineSubtle
            }
        }

        MenuItem {
            id: unbindItem
            text: qsTr("Unbind")
            contentItem: Label {
                text: unbindItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.error
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: unbindItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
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
