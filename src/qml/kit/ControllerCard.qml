// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Desktop Controller Card (D-15, D-17, D-19, D-20, D-23, D-24, D-28, D-40, D-75).
// Fixed deterministic box: 340 x 242 px at 1.00x, scaling via Tokens.cardWidth / controllerCardHeight.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: card

    // Empty-state variant (C0) in the exact same 340 x 242 box.
    property bool empty: false
    property string emptyTitle: qsTr("No controllers yet")
    property string emptyHint: qsTr("Wired or Bluetooth.")
    property string emptyActionText: qsTr("Add a controller")

    // Populated controller facts (all primitives, zero domain singleton reads per C3).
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
    property string sendsToText: ""
    property string emulateAsText: ""
    property string ratesText: ""
    property string primaryActionText: ""
    property bool primaryActionFilled: false
    property bool showConfigureIcon: false
    property bool cardEnabled: true

    signal cardActivated()
    signal fixClicked()
    signal primaryActionClicked()
    signal configureClicked()
    signal contextMenuRequested(real menuX, real menuY, bool fromKeyboard)

    readonly property bool tintedBand: card.statusTone === "warning" || card.statusTone === "error"
    readonly property color bandFill: card.statusTone === "error" ? Theme.errorFill
                                    : card.statusTone === "warning" ? Theme.warningFill
                                    : "transparent"

    implicitWidth: Tokens.cardWidth
    implicitHeight: Tokens.controllerCardHeight

    // Instantiate ONLY the active variant (empty C0 vs populated) so cards never
    // carry a hidden duplicate QQuickItem subtree.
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

    // ── Populated controller card ───────────────────────────────────────────
    Component {
        id: populatedCardComponent

        ActivatableCard {
            cardEnabled: card.cardEnabled
            accessibleName: [card.name, card.batteryText, card.connectionDetail, card.statusText]
                            .filter(function (part) { return part.length > 0; }).join(", ")
            accessibleDescription: qsTr("Sends to %1. Emulate as %2. Rates %3.")
                                   .arg(card.sendsToText).arg(card.emulateAsText).arg(card.ratesText)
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

            // Status band (40 px at 1.0x), bleeding 8 px into card inset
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
                        color: card.tintedBand ? Theme.onSurface : Theme.onSurface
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

            // 3 fact rows (24 px each at 1.0x)
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: Tokens.cardRowHeight
                spacing: Tokens.s6

                Label {
                    Layout.preferredWidth: Tokens.cardLabelWidth
                    text: qsTr("Sends to")
                    color: Theme.muted
                    font.pixelSize: Tokens.cardFontDetail
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Tokens.cardLineHeightDetail
                    Accessible.ignored: true
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: card.sendsToText
                    color: Theme.onSurface
                    font.pixelSize: Tokens.cardFontBody
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Tokens.cardLineHeightBody
                    Accessible.ignored: true
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: Tokens.cardRowHeight
                spacing: Tokens.s6

                Label {
                    Layout.preferredWidth: Tokens.cardLabelWidth
                    text: qsTr("Emulate as")
                    color: Theme.muted
                    font.pixelSize: Tokens.cardFontDetail
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Tokens.cardLineHeightDetail
                    Accessible.ignored: true
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: card.emulateAsText
                    color: Theme.onSurface
                    font.pixelSize: Tokens.cardFontBody
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Tokens.cardLineHeightBody
                    Accessible.ignored: true
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: Tokens.cardRowHeight
                spacing: Tokens.s6

                Label {
                    Layout.preferredWidth: Tokens.cardLabelWidth
                    text: qsTr("Rates")
                    color: Theme.muted
                    font.pixelSize: Tokens.cardFontDetail
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Tokens.cardLineHeightDetail
                    Accessible.ignored: true
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: card.ratesText
                    color: Theme.onSurface
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.cardFontDetail
                    font.features: ({ "tnum": 1 })
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Tokens.cardLineHeightDetail
                    Accessible.ignored: true
                }
            }

            Item { Layout.preferredHeight: Tokens.s6 }

            // Action bar (32 px at 1.0x)
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: Tokens.cardControlHeight
                spacing: Tokens.s4

                DishButton {
                    Layout.fillWidth: true
                    variant: card.primaryActionFilled ? DishButton.Primary : DishButton.Outline
                    text: card.primaryActionText
                    Accessible.description: card.name
                    onClicked: card.primaryActionClicked()
                }

                DishButton {
                    id: cfgBtn
                    visible: card.showConfigureIcon
                    variant: DishButton.Outline
                    iconOnly: true
                    iconGlyph: "gear"
                    text: qsTr("Configure binding")
                    Accessible.description: card.name
                    onClicked: card.configureClicked()

                    DishToolTip {
                        visible: cfgBtn.hovered || cfgBtn.visualFocus
                        text: qsTr("Configure binding")
                    }
                }
            }
        }
    }
    }
}
