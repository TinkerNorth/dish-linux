// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
pragma ComponentBehavior: Bound

import QtQuick
import "../kit" as Kit
import Dish.Chrome

Kit.CardGrid {
    id: page
    required property var shellApi
    property bool availableOnly: false

    function openController(slotId, name) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("ControllerPage.qml"),
                                 name.length > 0 ? name : qsTranslate("ControllersPage", "Controller"),
                                 { slotId: slotId, slotName: name });
    }

    function openEditBinding(slotId, name, bound) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("EditBindingPage.qml"),
                                 bound ? qsTranslate("ControllersPage", "Edit binding") : qsTranslate("ControllersPage", "Add a binding"),
                                 { slotId: slotId, slotName: name });
    }

    function shortBatteryText(level, status) {
        if (status === 4)
            return qsTranslate("ControllersPage", "Wired");
        if (status === 2)
            return qsTranslate("ControllersPage", "%1% ↑").arg(level);
        if (status === 3)
            return qsTranslate("ControllersPage", "Full");
        return qsTranslate("ControllersPage", "%1%").arg(level);
    }

    // Canonical FEATURES order (controller-card.json / model/common.py).
    function capabilityGlyphsFor(row) {
        const glyphs = [];
        const labels = [];
        if (row.hasMotion) {
            glyphs.push({ glyph: "cap-motion", label: qsTranslate("ControllersPage", "Motion") });
            labels.push(qsTranslate("ControllersPage", "Motion"));
        }
        if (row.hasTouchpad) {
            glyphs.push({ glyph: "cap-touchpad", label: qsTranslate("ControllersPage", "Touchpad") });
            labels.push(qsTranslate("ControllersPage", "Touchpad"));
        }
        if (row.hasRumble || row.hasTriggerRumble) {
            glyphs.push({ glyph: "cap-rumble", label: qsTranslate("ControllersPage", "Rumble") });
            labels.push(qsTranslate("ControllersPage", "Rumble"));
        }
        if (row.hasTriggerEffects) {
            glyphs.push({ glyph: "cap-trigger-effects", label: qsTranslate("ControllersPage", "Adaptive triggers") });
            labels.push(qsTranslate("ControllersPage", "Adaptive triggers"));
        }
        if (row.hasLightbar) {
            glyphs.push({ glyph: "cap-lightbar", label: qsTranslate("ControllersPage", "Light bar") });
            labels.push(qsTranslate("ControllersPage", "Light bar"));
        }
        if (row.hasMicRoute) {
            glyphs.push({ glyph: "cap-mic", label: qsTranslate("ControllersPage", "Microphone") });
            labels.push(qsTranslate("ControllersPage", "Microphone"));
        }
        if (row.hasSpeakerRoute || row.hasHapticRoute) {
            glyphs.push({ glyph: "cap-speaker", label: qsTranslate("ControllersPage", "Speaker") });
            labels.push(qsTranslate("ControllersPage", "Speaker"));
        }
        return { glyphs: glyphs, summary: labels.join(", ") };
    }

    // V-14 finite-first Binding row.
    function bindingRowFor(row) {
        if (!row.bound)
            return { text: qsTranslate("ControllersPage", "Not bound"), tone: "", active: false };
        if (row.live)
            return { text: qsTranslate("ControllersPage", "Streaming · %1").arg(row.boundLabel), tone: "success", active: true };
        if (row.satLinkState === "connecting" || row.registering)
            return { text: qsTranslate("ControllersPage", "Checking… · %1").arg(row.boundLabel), tone: "muted", active: false };
        return { text: qsTranslate("ControllersPage", "Waiting · %1").arg(row.boundLabel), tone: "muted", active: false };
    }

    // Hardware status ONLY (D-88: never duplicates binding/session faults here).
    function hardwareStatus(row) {
        if (row.claimInProgress)
            return { tone: "primary", text: qsTranslate("ControllersPage", "Switching to Direct…"), fix: "", action: "" };
        if (row.waitingForController)
            return { tone: "muted", text: qsTranslate("ControllersPage", "Not connected"), fix: "", action: "" };
        if (row.directFailure === "permissionDenied")
            return { tone: "error", text: qsTranslate("ControllersPage", "Needs permission"), fix: qsTranslate("ControllersPage", "Allow"), action: "openController" };
        if (row.directFailure.length > 0)
            return { tone: "warning", text: qsTranslate("ControllersPage", "Needs Direct"), fix: qsTranslate("ControllersPage", "Switch"), action: "switchDirect" };
        if (row.pathPhase === "needsReplug")
            return { tone: "warning", text: qsTranslate("ControllersPage", "Replug controller"), fix: "", action: "" };
        if (row.pathPhase === "restoreStuck")
            return { tone: "warning", text: qsTranslate("ControllersPage", "Standard mode stuck"), fix: qsTranslate("ControllersPage", "Switch"), action: "switchDirect" };
        if (row.pathPhase === "direct" && !row.verifiedModel)
            return { tone: "warning", text: qsTranslate("ControllersPage", "Layout guessed"), fix: "", action: "" };
        if (row.pathSupported && !row.bluetooth && row.pathPhase !== "direct")
            return { tone: "primary", text: qsTranslate("ControllersPage", "Direct available"), fix: qsTranslate("ControllersPage", "Switch"), action: "switchDirect" };
        return { tone: "success", text: qsTranslate("ControllersPage", "Connected"), fix: "", action: "" };
    }

    function runHardwareFix(row) {
        if (row.statusInfo.action === "switchDirect") {
            App.controllers.setSlotPath(row.slotId, "direct");
            return;
        }
        page.openController(row.slotId, row.name);
    }
    ControllerContextMenu {
        id: ctrlContextMenu
        shellApi: page.shellApi
    }


    Kit.ControllerCard {
        visible: !page.availableOnly && App.controllers.slotCount === 0
        empty: true
        width: page.width > 0
               ? Math.min(Tokens.cardWidth, page.width) : Tokens.cardWidth
        onPrimaryActionClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
    }

    Repeater {
        model: App.controllers.slotModel
        delegate: Item {
            id: ctrlCell
            visible: !page.availableOnly || (!ctrlCell.bound && ctrlCell.bindable && !ctrlCell.waitingForController)
            required property string slotId
            required property string name
            required property bool bound
            required property string boundLabel
            required property bool live
            required property bool registering
            required property bool bindable
            required property bool bluetooth
            required property bool remappable
            required property int batteryLevel
            required property int batteryStatus
            required property bool batteryKnown
            required property bool batteryLow
            required property string pathPhase
            required property bool pathSupported
            required property bool claimInProgress
            required property string directFailure
            required property bool waitingForController
            required property string satLinkState
            required property bool verifiedModel
            required property bool hasMotion
            required property bool hasTouchpad
            required property bool hasRumble
            required property bool hasTriggerRumble
            required property bool hasTriggerEffects
            required property bool hasLightbar
            required property bool hasMicRoute
            required property bool hasSpeakerRoute
            required property bool hasHapticRoute

            readonly property var statusInfo: page.hardwareStatus(ctrlCell)
            readonly property var capStrip: page.capabilityGlyphsFor(ctrlCell)
            readonly property var bindingInfo: page.bindingRowFor(ctrlCell)
            readonly property bool canSwitchDirect:
                ctrlCell.pathSupported && !ctrlCell.bluetooth
                && ctrlCell.pathPhase !== "direct" && !ctrlCell.claimInProgress
                && ctrlCell.directFailure !== "permissionDenied"

            width: page.width > 0
                   ? Math.min(Tokens.cardWidth, page.width) : Tokens.cardWidth
            height: ctrlCard.height

            Kit.ControllerCard {
                id: ctrlCard
                width: parent.width
                name: ctrlCell.name
                connectionDetail: (ctrlCell.bluetooth ? qsTranslate("ControllersPage", "Bluetooth") : qsTranslate("ControllersPage", "USB"))
                                  + " · "
                                  + (ctrlCell.pathPhase === "direct" ? qsTranslate("ControllersPage", "Direct")
                                                                     : qsTranslate("ControllersPage", "Standard"))
                batteryText: ctrlCell.batteryKnown
                             && !(ctrlCell.bluetooth && ctrlCell.batteryStatus === 4)
                             ? page.shortBatteryText(ctrlCell.batteryLevel, ctrlCell.batteryStatus)
                             : ""
                batteryLevel: ctrlCell.batteryLevel
                batteryLow: ctrlCell.batteryLow
                batteryCharging: ctrlCell.batteryStatus === 2
                statusTone: ctrlCell.statusInfo.tone
                statusText: ctrlCell.statusInfo.text
                fixText: ctrlCell.statusInfo.fix
                capabilityGlyphs: ctrlCell.capStrip.glyphs
                supportsSummaryText: ctrlCell.capStrip.summary
                bindingText: ctrlCell.bindingInfo.text
                bindingTone: ctrlCell.bindingInfo.tone
                bindingActive: ctrlCell.bindingInfo.active
                primaryActionText: !ctrlCell.bindable || ctrlCell.waitingForController
                                   ? ""
                                   : ctrlCell.bound ? qsTranslate("ControllersPage", "Open binding") : qsTranslate("ControllersPage", "Bind")
                primaryActionFilled: !ctrlCell.bound && ctrlCell.bindable
                                     && !ctrlCell.waitingForController

                onCardActivated: page.openController(ctrlCell.slotId, ctrlCell.name)
                onPrimaryActionClicked: page.openEditBinding(ctrlCell.slotId, ctrlCell.name, ctrlCell.bound)
                onFixClicked: page.runHardwareFix(ctrlCell)
                onContextMenuRequested: function (menuX, menuY) {
                    ctrlContextMenu.openFor(ctrlCard, menuX, menuY, {
                        slotId: ctrlCell.slotId,
                        name: ctrlCell.name,
                        bound: ctrlCell.bound,
                        remappable: ctrlCell.remappable,
                        bindable: ctrlCell.bindable && !ctrlCell.waitingForController,
                        canSwitchDirect: ctrlCell.canSwitchDirect
                    });
                }
            }
        }
    }
}
