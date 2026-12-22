// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Desktop Controller Card (D-88, D-15, D-17, D-75, controller-card.json).
// Hardware-focused fixed deterministic box: 340 x 218 px at 1.00x, scaling via
// Tokens.cardWidth / controllerCardHeight.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: card

    // Empty-state variant (C0) in the exact same 340 x 218 box.
    property bool empty: false
    property string emptyTitle: qsTr("No controllers yet")
    property string emptyHint: qsTr("Wired or Bluetooth.")
    property string emptyActionText: qsTr("Add a controller")

    // Populated hardware facts (all primitives, zero domain singleton reads per C3).
    property string name: ""
    property string connectionDetail: ""
    property string batteryText: ""
    property int batteryLevel: 255
    property bool batteryLow: false
    property bool batteryCharging: false
    property string statusText: ""
    // "success" | "primary" | "warning" | "error" | "muted"
    property string statusTone: "muted"
    property string fixText: ""
    // [{ glyph: "cap-motion", label: "Motion" }, ...] in canonical FEATURES order.
    property var capabilityGlyphs: []
    property string supportsFallbackText: qsTr("Sticks & buttons")
    property string supportsSummaryText: ""
    // V-14 finite-first binding state: "Not bound", "Streaming · <Dest>",
    // "Waiting · <Dest>", or "Checking… · <Dest>".
    property string bindingText: qsTr("Not bound")
    // "" (no dot, muted text) | "success" | "muted" | "warning" | "error"
    property string bindingTone: ""
    property bool bindingActive: false
    // Action bar (hardware/navigation ONLY): filled "Bind", standard "Open binding",
    // or empty (reserving the bar slot) on offline/non-bindable pads.
    property string primaryActionText: ""
    property bool primaryActionFilled: false
    property bool cardEnabled: true

    signal cardActivated()
    signal fixClicked()
    signal primaryActionClicked()
    signal contextMenuRequested(real menuX, real menuY, bool fromKeyboard)

    readonly property bool tintedBand: card.statusTone === "warning" || card.statusTone === "error"
    readonly property color bandFill: card.statusTone === "error" ? Theme.errorFill
                                    : card.statusTone === "warning" ? Theme.warningFill
                                    : "transparent"

    implicitWidth: Tokens.cardWidth
    implicitHeight: Tokens.controllerCardHeight

    Loader {
        anchors.fill: parent
        sourceComponent: card.empty ? emptyCardComponent : populatedCardComponent
    }

    // ── Empty C0 card in exact controller box ───────────────────────────────
    Component {
        id: emptyCardComponent

        Card {
            contentItem: ColumnLayout {
                spacing: Tokens.s8

                Item { Layout.fillHeight: true }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    BrandGlyph {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: Tokens.glyphLg
                        Layout.preferredHeight: Tokens.glyphLg
                        glyph: "pad"
                    }

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: card.emptyTitle
                        color: Theme.onSurface
                        font.pixelSize: Tokens.cardFontName
                        font.weight: Font.DemiBold
                        maximumLineCount: 1
                        elide: Text.ElideRight
                        lineHeightMode: Text.FixedHeight
                        lineHeight: Tokens.cardLineHeightName
                    }

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: card.emptyHint
                        color: Theme.muted
                        font.pixelSize: Tokens.cardFontDetail
                        maximumLineCount: 1
                        elide: Text.ElideRight
                        lineHeightMode: Text.FixedHeight
                        lineHeight: Tokens.cardLineHeightDetail
                    }
                }

                Item { Layout.fillHeight: true }

                DishButton {
                    Layout.fillWidth: true
                    variant: DishButton.Primary
                    text: card.emptyActionText
                    onClicked: card.primaryActionClicked()
                }
            }
        }
    }

    // ── Populated hardware controller card (C1-C15) ─────────────────────────
    Component {
        id: populatedCardComponent

        ActivatableCard {
            cardEnabled: card.cardEnabled
            accessibleName: [card.name, card.batteryText, card.connectionDetail, card.statusText]
                            .filter(function (part) { return part.length > 0; }).join(", ")
            accessibleDescription: qsTr("Supports %1. Binding %2.")
                                   .arg(card.supportsSummaryText.length > 0
                                        ? card.supportsSummaryText
                                        : card.supportsFallbackText)
                                   .arg(card.bindingText)
            onActivated: card.cardActivated()
            onContextMenuRequested: function (menuX, menuY, fromKeyboard) {
                card.contextMenuRequested(menuX, menuY, fromKeyboard);
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: Tokens.s0

                // Header (40 px at 1.0x)
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Tokens.cardHeaderHeight
                    spacing: Tokens.s6

                    BrandGlyph {
                        Layout.preferredWidth: Tokens.glyphLg
                        Layout.preferredHeight: Tokens.glyphLg
                        Layout.alignment: Qt.AlignVCenter
                        glyph: "pad"
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: Tokens.s1

                        Label {
                            Layout.fillWidth: true
                            text: card.name
                            color: Theme.onSurface
                            font.pixelSize: Tokens.cardFontName
                            font.weight: Font.DemiBold
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightName
                            Accessible.ignored: true
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Label {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: card.connectionDetail
                                color: Theme.muted
                                font.pixelSize: Tokens.cardFontDetail
                                maximumLineCount: 1
                                elide: Text.ElideRight
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Tokens.cardLineHeightDetail
                                Accessible.ignored: true
                            }

                            // Fixed 64 px battery column reserved even when empty (D-15, D-28)
                            Label {
                                Layout.preferredWidth: Tokens.cardBatteryWidth
                                horizontalAlignment: Text.AlignRight
                                text: card.batteryText
                                color: card.batteryLow ? Theme.warning : Theme.muted
                                font.pixelSize: Tokens.cardFontDetail
                                font.features: ({ "tnum": 1 })
                                maximumLineCount: 1
                                elide: Text.ElideRight
                                lineHeightMode: Text.FixedHeight
                                lineHeight: Tokens.cardLineHeightDetail
                                Accessible.ignored: true
                            }
                        }
                    }

                    Label {
                        Layout.preferredWidth: Tokens.glyphSm
                        horizontalAlignment: Text.AlignRight
                        verticalAlignment: Text.AlignVCenter
                        text: "›"
                        font.family: Tokens.sansFamily
                        font.pixelSize: Tokens.textHeading
                        color: Theme.muted
                        Accessible.ignored: true
                    }
                }

                Item { Layout.preferredHeight: Tokens.s4 }

                // Hardware status band (40 px at 1.0x), bleeding 8 px into card inset
                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: -Tokens.cardInsetDense
                    Layout.rightMargin: -Tokens.cardInsetDense
                    Layout.preferredHeight: Tokens.cardBandHeight
                    radius: Tokens.radiusButton
                    color: card.bandFill

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Tokens.cardInsetDense
                        anchors.rightMargin: Tokens.cardInsetDense
                        spacing: Tokens.s4

                        StatusDot {
                            Layout.alignment: Qt.AlignVCenter
                            token: card.statusTone
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: card.statusText
                            color: Theme.onSurface
                            font.pixelSize: Tokens.cardFontBody
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightBody
                            Accessible.ignored: true
                        }

                        DishButton {
                            visible: card.fixText.length > 0
                            variant: DishButton.Outline
                            onTint: card.tintedBand
                            text: card.fixText
                            Accessible.description: card.statusText
                            onClicked: card.fixClicked()
                        }
                    }
                }

                Item { Layout.preferredHeight: Tokens.s2 }

                // 2 crisp hardware fact rows (24 px each at 1.0x)
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Tokens.cardRowHeight
                    spacing: Tokens.s6

                    Label {
                        Layout.preferredWidth: Tokens.cardLabelWidth
                        text: qsTr("Supports")
                        color: Theme.muted
                        font.pixelSize: Tokens.cardFontDetail
                        maximumLineCount: 1
                        elide: Text.ElideRight
                        lineHeightMode: Text.FixedHeight
                        lineHeight: Tokens.cardLineHeightDetail
                        Accessible.ignored: true
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredHeight: Tokens.cardRowHeight
                        clip: true

                        Row {
                            visible: card.capabilityGlyphs.length > 0
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Tokens.s3

                            Repeater {
                                model: card.capabilityGlyphs

                                delegate: BrandGlyph {
                                    id: capIcon
                                    required property var modelData
                                    width: Tokens.glyphSm
                                    height: Tokens.glyphSm
                                    glyph: capIcon.modelData.glyph !== undefined
                                           ? capIcon.modelData.glyph : ""
                                    tintColor: Theme.muted
                                    Accessible.ignored: true
                                }
                            }
                        }

                        Label {
                            visible: card.capabilityGlyphs.length === 0
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: card.supportsFallbackText
                            color: Theme.muted
                            font.pixelSize: Tokens.cardFontBody
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightBody
                            Accessible.ignored: true
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Tokens.cardRowHeight
                    spacing: Tokens.s6

                    Label {
                        Layout.preferredWidth: Tokens.cardLabelWidth
                        text: qsTr("Binding")
                        color: Theme.muted
                        font.pixelSize: Tokens.cardFontDetail
                        maximumLineCount: 1
                        elide: Text.ElideRight
                        lineHeightMode: Text.FixedHeight
                        lineHeight: Tokens.cardLineHeightDetail
                        Accessible.ignored: true
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: Tokens.s3

                        StatusDot {
                            visible: card.bindingTone.length > 0
                            Layout.alignment: Qt.AlignVCenter
                            token: card.bindingTone.length > 0 ? card.bindingTone : "muted"
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: card.bindingText
                            color: card.bindingActive ? Theme.onSurface : Theme.muted
                            font.pixelSize: Tokens.cardFontBody
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightBody
                            Accessible.ignored: true
                        }
                    }
                }

                Item { Layout.preferredHeight: Tokens.s6 }

                // Action bar (32 px at 1.0x), reserved even when empty on offline pads (C15)
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Tokens.cardControlHeight
                    spacing: Tokens.s4

                    DishButton {
                        visible: card.primaryActionText.length > 0
                        Layout.fillWidth: true
                        variant: card.primaryActionFilled ? DishButton.Primary : DishButton.Outline
                        text: card.primaryActionText
                        Accessible.description: card.name
                        onClicked: card.primaryActionClicked()
                    }
                }
            }
        }
    }
}
