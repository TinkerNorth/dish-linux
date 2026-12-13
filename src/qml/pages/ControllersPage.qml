// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Controllers destination — attached controllers rendered in Dish 1.0
// desktop ControllerCards (D-15, D-17, D-67) plus a quiet DirectOfferCard for
// Standard USB pads or hidraw udev/Flatpak recovery (D-79).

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

    Kit.LiveStat { id: rateFormat; visible: false }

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

            Flow {
                id: ctrlFlow
                Layout.fillWidth: true
                spacing: Tokens.cardGap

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
                        required property string boundConnectionId
                        required property string boundLabel
                        required property bool live
                        required property bool registering
                        required property bool bindable
                        required property bool bluetooth
                        required property string emulateName
                        required property int batteryLevel
                        required property int batteryStatus
                        required property bool batteryKnown
                        required property bool batteryLow
                        required property int gamepadHz
                        required property bool gamepadHzLive
                        required property bool gamepadHzShown
                        required property int motionHz
                        required property bool motionHzShown
                        required property int pollHz
                        required property bool pollHzShown
                        required property string pathPhase
                        required property bool claimInProgress
                        required property string directFailure
                        required property bool waitingForController
                        required property string satLinkState
                        required property string satChip

                        readonly property var statusInfo: page.controllerStatus(ctrlCell)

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
                            sendsToText: ctrlCell.bound ? ctrlCell.boundLabel : qsTr("Not bound")
                            emulateAsText: ctrlCell.bound && ctrlCell.emulateName.length > 0
                                           ? ctrlCell.emulateName : qsTr("—")
                            ratesText: page.controllerRatesText(ctrlCell)
                            primaryActionText: ctrlCell.bound
                                               ? qsTr("Configure binding")
                                               : ctrlCell.bindable ? qsTr("Bind") : qsTr("Open")
                            primaryActionFilled: !ctrlCell.bound && ctrlCell.bindable
                            showConfigureIcon: false

                            onCardActivated: page.openController(ctrlCell.slotId, ctrlCell.name)
                            onPrimaryActionClicked: {
                                if (ctrlCell.bound)
                                    page.openBindingEditor(ctrlCell.slotId);
                                else if (ctrlCell.bindable && page.shellApi)
                                    page.shellApi.openSetupWizard(ctrlCell.slotId);
                                else
                                    page.openController(ctrlCell.slotId, ctrlCell.name);
                            }
                            onFixClicked: page.openController(ctrlCell.slotId, ctrlCell.name)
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
                                 { slotId: slotId });
    }

    function openBindingEditor(slotId) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("BindingEditorPage.qml"),
                                 qsTr("Configure binding"),
                                 { slotId: slotId });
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

    function controllerRatesText(row) {
        if (!row.live)
            return qsTr("Idle");
        let parts = [];
        if (row.gamepadHzShown) {
            const g = rateFormat.rateText(row.gamepadHz, row.gamepadHzLive);
            if (g.length > 0)
                parts.push(g);
        }
        if (row.motionHzShown && row.motionHz > 0)
            parts.push(qsTr("Gyro %1 Hz").arg(row.motionHz));
        if (row.pollHzShown && row.pollHz > 0 && row.pathPhase === "direct")
            parts.push(qsTr("Poll %1 Hz").arg(row.pollHz));
        return parts.length > 0 ? parts.join(" · ") : qsTr("Live");
    }

    function controllerStatus(row) {
        if (row.registering)
            return { tone: "primary", text: qsTr("Registering controller…"), fix: "" };
        if (row.claimInProgress)
            return { tone: "primary", text: qsTr("Switching to Direct…"), fix: "" };
        if (row.waitingForController)
            return { tone: "primary", text: qsTr("Turn on paired controller"), fix: "" };
        if (row.pathPhase === "needsReplug")
            return { tone: "warning", text: qsTr("Replug to finish switching"), fix: qsTr("Details") };
        if (row.pathPhase === "restoreStuck")
            return { tone: "warning", text: qsTr("Standard mode stuck"), fix: qsTr("Details") };
        if (row.directFailure.length > 0)
            return { tone: "warning", text: qsTr("Direct needs attention"), fix: qsTr("Details") };
        if (row.bound) {
            if (row.live)
                return { tone: "success", text: qsTr("Streaming"), fix: "" };
            if (row.satLinkState === "connecting")
                return { tone: "warning", text: qsTr("Connecting…"), fix: "" };
            if (row.satChip === "needsPairing")
                return { tone: "error", text: qsTr("Pairing required"), fix: qsTr("Details") };
            return { tone: "muted", text: qsTr("Bound · PC offline"), fix: "" };
        }
        return { tone: "muted", text: qsTr("Not bound"), fix: "" };
    }
}
