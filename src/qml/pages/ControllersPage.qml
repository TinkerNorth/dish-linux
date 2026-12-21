// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Place 2: Controllers (D-88 Final 4-Object IA) — Hardware & Capabilities Focused.
// Fixed-box Kit.ControllerCards (340 x 218 px at 1.00x) showing hardware status,
// monochrome capability glyph strip (Supports), and finite-first Binding row,
// plus a quiet DirectOfferCard for USB upgrade or hidraw udev recovery (D-67, D-79).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: qsTr("Controllers")

    readonly property string headerTitle: qsTr("Controllers")
    readonly property string headerSub: qsTr("%n connected", "", App.slotCount)
                                        + " · " + qsTr("%n bound", "", App.boundSlotCount)
    readonly property string headerDot: App.slotCount > 0 ? "success" : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: page.shellStack ? page.shellStack.shellApi : null

    // Track whether any attached USB pad can be upgraded to Direct or hit a failure.
    property string directOfferSlotId: ""
    property string directOfferName: ""
    property string directOfferFailure: ""

    function refreshDirectOffer() {
        const offer = App.directOffer();
        page.directOfferSlotId = offer.slotId || "";
        page.directOfferName = offer.name || "";
        page.directOfferFailure = offer.failure || "";
    }

    Component.onCompleted: page.refreshDirectOffer()

    Connections {
        target: App
        function onStateChanged() { page.refreshDirectOffer(); }
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(parent ? parent.width : 0, Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap
        readonly property bool compactHeader: bodyColumn.width < Tokens.windowMedium
                                              || Tokens.textScale >= 1.5

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.compactHeader ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "pad"
                    label: qsTr("Attached controllers")
                    Layout.fillWidth: true
                }
                Kit.LiveStat {
                    text: qsTr("%n connected", "", App.slotCount)
                    Layout.alignment: bodyColumn.compactHeader ? Qt.AlignLeft : Qt.AlignRight
                }
            }

            Kit.CardGrid {
                id: ctrlFlow
                Layout.fillWidth: true

                Kit.ControllerCard {
                    visible: App.slotCount === 0
                    empty: true
                    width: ctrlFlow.width > 0
                           ? Math.min(Tokens.cardWidth, ctrlFlow.width) : Tokens.cardWidth
                    onPrimaryActionClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
                }

                Repeater {
                    model: App.slotModel
                    delegate: Item {
                        id: ctrlCell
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

                        width: ctrlFlow.width > 0
                               ? Math.min(Tokens.cardWidth, ctrlFlow.width) : Tokens.cardWidth
                        height: ctrlCard.height

                        Kit.ControllerCard {
                            id: ctrlCard
                            width: parent.width
                            name: ctrlCell.name
                            connectionDetail: (ctrlCell.bluetooth ? qsTr("Bluetooth") : qsTr("USB"))
                                              + " · "
                                              + (ctrlCell.pathPhase === "direct" ? qsTr("Direct")
                                                                                 : qsTr("Standard"))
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
                                               : ctrlCell.bound ? qsTr("Open binding") : qsTr("Bind")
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
        }

        // Quiet Direct-mode offer / udev recovery card beneath attached controllers (D-67, D-79).
        Kit.DirectOfferCard {
            Layout.fillWidth: true
            visible: page.directOfferSlotId.length > 0
            warningTone: page.directOfferFailure.length > 0
            heading: page.directOfferFailure === "permissionDenied"
                     ? qsTr("Direct USB access needs a udev rule")
                     : page.directOfferFailure.length > 0
                       ? qsTr("Direct mode couldn’t claim %1").arg(page.directOfferName)
                       : qsTr("Unlock full Direct USB mode for %1").arg(page.directOfferName)
            body: page.directOfferFailure === "permissionDenied"
                  ? (App.runningInFlatpak
                     ? qsTr("This Flatpak carries the hidraw rule at /app/share/dish/70-dish-hidraw.rules. Copy it to /etc/udev/rules.d on the host, run udevadm control --reload-rules && udevadm trigger, then replug the controller.")
                     : qsTr("Install packaging/udev/70-dish-hidraw.rules into /etc/udev/rules.d, run udevadm control --reload-rules && udevadm trigger, then replug the controller."))
                  : page.directOfferFailure === "busy"
                    ? qsTr("Another application or driver is holding the USB interface. Close it, then retry Direct mode.")
                    : page.directOfferFailure.length > 0
                      ? qsTr("Dish fell back to Standard input for this controller. Replug it or inspect details on the controller page.")
                      : qsTr("Direct raw-HID access unlocks native polling rates, full touchpad, gyro, lightbar, and adaptive features over USB.")
            actionText: page.directOfferFailure === "permissionDenied"
                        ? qsTr("Open controller")
                        : page.directOfferFailure.length > 0
                          ? qsTr("Retry Direct")
                          : qsTr("Use Direct")
            secondaryActionText: page.directOfferFailure.length > 0 ? qsTr("Controller details") : ""
            onActionClicked: {
                if (page.directOfferFailure === "permissionDenied")
                    page.openController(page.directOfferSlotId, page.directOfferName);
                else
                    App.setSlotPath(page.directOfferSlotId, "direct");
            }
            onSecondaryActionClicked: page.openController(page.directOfferSlotId, page.directOfferName)
        }
    }

    ControllerContextMenu {
        id: ctrlContextMenu
        shellApi: page.shellApi
    }

    footer: Item {
        implicitHeight: telemetryRow.implicitHeight + Tokens.s8

        Flow {
            id: telemetryRow
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.leftMargin: Tokens.pagePadding
            width: Math.min(Math.max(0, parent.width - 2 * Tokens.pagePadding),
                            Tokens.contentMaxGrid)
            spacing: Tokens.s6

            Kit.LiveStat {
                text: qsTr("%n connected", "", App.slotCount)
                      + " · " + qsTr("%n bound", "", App.boundSlotCount)
            }
            Kit.LiveStat {
                text: qsTr("events/s %1   sends/s %2")
                          .arg(App.eventsPerSec).arg(App.sendsPerSec)
            }
            Kit.LiveStat {
                text: qsTr("total %1").arg(App.totalSent)
            }
        }
    }

    function openController(slotId, name) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("ControllerPage.qml"),
                                 name.length > 0 ? name : qsTr("Controller"),
                                 { slotId: slotId, slotName: name });
    }

    function openEditBinding(slotId, name, bound) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("EditBindingPage.qml"),
                                 bound ? qsTr("Edit binding") : qsTr("Add a binding"),
                                 { slotId: slotId, slotName: name });
    }

    function shortBatteryText(level, status) {
        if (status === 4)
            return qsTr("Wired");
        if (status === 2)
            return qsTr("%1% ↑").arg(level);
        if (status === 3)
            return qsTr("Full");
        return qsTr("%1%").arg(level);
    }

    // Canonical FEATURES order (controller-card.json / model/common.py).
    function capabilityGlyphsFor(row) {
        const glyphs = [];
        const labels = [];
        if (row.hasMotion) {
            glyphs.push({ glyph: "cap-motion", label: qsTr("Motion") });
            labels.push(qsTr("Motion"));
        }
        if (row.hasTouchpad) {
            glyphs.push({ glyph: "cap-touchpad", label: qsTr("Touchpad") });
            labels.push(qsTr("Touchpad"));
        }
        if (row.hasRumble || row.hasTriggerRumble) {
            glyphs.push({ glyph: "cap-rumble", label: qsTr("Rumble") });
            labels.push(qsTr("Rumble"));
        }
        if (row.hasTriggerEffects) {
            glyphs.push({ glyph: "cap-trigger-effects", label: qsTr("Adaptive triggers") });
            labels.push(qsTr("Adaptive triggers"));
        }
        if (row.hasLightbar) {
            glyphs.push({ glyph: "cap-lightbar", label: qsTr("Light bar") });
            labels.push(qsTr("Light bar"));
        }
        if (row.hasMicRoute) {
            glyphs.push({ glyph: "cap-mic", label: qsTr("Microphone") });
            labels.push(qsTr("Microphone"));
        }
        if (row.hasSpeakerRoute || row.hasHapticRoute) {
            glyphs.push({ glyph: "cap-speaker", label: qsTr("Speaker") });
            labels.push(qsTr("Speaker"));
        }
        return { glyphs: glyphs, summary: labels.join(", ") };
    }

    // V-14 finite-first Binding row.
    function bindingRowFor(row) {
        if (!row.bound)
            return { text: qsTr("Not bound"), tone: "", active: false };
        if (row.live)
            return { text: qsTr("Streaming · %1").arg(row.boundLabel), tone: "success", active: true };
        if (row.satLinkState === "connecting" || row.registering)
            return { text: qsTr("Checking… · %1").arg(row.boundLabel), tone: "muted", active: false };
        return { text: qsTr("Waiting · %1").arg(row.boundLabel), tone: "muted", active: false };
    }

    // Hardware status ONLY (D-88: never duplicates binding/session faults here).
    function hardwareStatus(row) {
        if (row.registering)
            return { tone: "primary", text: qsTr("Checking…"), fix: "", action: "" };
        if (row.claimInProgress)
            return { tone: "primary", text: qsTr("Switching to Direct…"), fix: "", action: "" };
        if (row.waitingForController)
            return { tone: "muted", text: qsTr("Not connected"), fix: "", action: "" };
        if (row.directFailure === "permissionDenied")
            return { tone: "error", text: qsTr("Needs permission"), fix: qsTr("Allow"), action: "openController" };
        if (row.directFailure.length > 0)
            return { tone: "warning", text: qsTr("Needs Direct"), fix: qsTr("Switch"), action: "switchDirect" };
        if (row.pathPhase === "needsReplug")
            return { tone: "warning", text: qsTr("Replug controller"), fix: "", action: "" };
        if (row.pathPhase === "restoreStuck")
            return { tone: "warning", text: qsTr("Standard mode stuck"), fix: qsTr("Switch"), action: "switchDirect" };
        if (row.pathPhase === "direct" && !row.verifiedModel)
            return { tone: "warning", text: qsTr("Layout guessed"), fix: "", action: "" };
        if (row.pathSupported && !row.bluetooth && row.pathPhase !== "direct")
            return { tone: "primary", text: qsTr("Direct available"), fix: qsTr("Switch"), action: "switchDirect" };
        return { tone: "success", text: qsTr("Connected"), fix: "", action: "" };
    }

    function runHardwareFix(row) {
        if (row.statusInfo.action === "switchDirect") {
            App.setSlotPath(row.slotId, "direct");
            return;
        }
        page.openController(row.slotId, row.name);
    }
}
