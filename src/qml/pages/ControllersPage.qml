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
    readonly property string headerSub: qsTr("%n connected", "", App.controllers.slotCount)
                                        + " · " + qsTr("%n bound", "", App.controllers.boundSlotCount)
    readonly property string headerDot: App.controllers.slotCount > 0 ? "success" : "muted"

    readonly property var shellStack: StackView.view
    readonly property var shellApi: page.shellStack ? page.shellStack.shellApi : null

    // Track whether any attached USB pad can be upgraded to Direct or hit a failure.
    property string directOfferSlotId: ""
    property string directOfferName: ""
    property string directOfferFailure: ""

    function refreshDirectOffer() {
        const offer = App.controllers.directOffer();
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
                    text: qsTr("%n connected", "", App.controllers.slotCount)
                    Layout.alignment: bodyColumn.compactHeader ? Qt.AlignLeft : Qt.AlignRight
                }
            }

            ControllerGrid {
                id: controllers
                Layout.fillWidth: true
                shellApi: page.shellApi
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
                  ? (App.settings.runningInFlatpak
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
                    controllers.openController(page.directOfferSlotId, page.directOfferName);
                else
                    App.controllers.setSlotPath(page.directOfferSlotId, "direct");
            }
            onSecondaryActionClicked: controllers.openController(page.directOfferSlotId, page.directOfferName)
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
                text: qsTr("%n connected", "", App.controllers.slotCount)
                      + " · " + qsTr("%n bound", "", App.controllers.boundSlotCount)
            }
            Kit.LiveStat {
                text: qsTr("events/s %1   sends/s %2")
                          .arg(App.diagnostics.eventsPerSec).arg(App.diagnostics.sendsPerSec)
            }
            Kit.LiveStat {
                text: qsTr("total %1").arg(App.diagnostics.totalSent)
            }
        }
    }

}
