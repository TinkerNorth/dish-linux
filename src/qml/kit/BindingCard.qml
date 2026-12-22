// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Desktop Binding Card (D-88, D-75, binding-card.json).
// Fixed deterministic box: 340 x 242 px at 1.00x, scaling via Tokens.cardWidth / bindingCardHeight.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: card

    // Empty-state variant (B0) in the exact same 340 x 242 box.
    property bool empty: false
    property string emptyTitle: qsTr("No active bindings")
    property string emptyHint: qsTr("Connect a controller to a PC to start playing.")
    property string emptyActionText: qsTr("Add a binding")

    // Populated binding facts (all primitives, zero domain singleton reads per C3).
    property string name: ""
    property string routeDetail: ""
    property string batteryText: ""
    property bool batteryLow: false
    property string statusText: ""
    // "success" | "primary" | "warning" | "error" | "muted"
    property string statusTone: "muted"
    property string fixText: ""
    property string emulateAsText: ""
    property string slotText: ""
    property bool slotMuted: false
    property string ratesText: ""
    property bool ratesPaused: false
    // Optional leading recovery CTA (e.g. "Bind elsewhere" / "Try again") paired with
    // the 32 px icon-only Edit binding button. When empty, the bar holds a full-width
    // words-only "Edit binding" button (Basic face K2).
    property string recoveryActionText: ""
    property bool recoveryActionFilled: false
    property bool cardEnabled: true

    signal cardActivated()
    signal fixClicked()
    signal primaryActionClicked()
    signal editClicked()
    signal contextMenuRequested(real menuX, real menuY, bool fromKeyboard)

    readonly property bool tintedBand: card.statusTone === "warning" || card.statusTone === "error"
    readonly property color bandFill: card.statusTone === "error" ? Theme.errorFill
                                    : card.statusTone === "warning" ? Theme.warningFill
                                    : "transparent"

    implicitWidth: Tokens.cardWidth
    implicitHeight: Tokens.bindingCardHeight

    Loader {
        anchors.fill: parent
        sourceComponent: card.empty ? emptyCardComponent : populatedCardComponent
    }

    // ── Empty B0 card in exact binding box ───────────────────────────────────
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
                        glyph: "link"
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
                        wrapMode: Text.WordWrap
                        maximumLineCount: 2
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

    // ── Populated binding card (B1-B12) ──────────────────────────────────────
    Component {
        id: populatedCardComponent

        ActivatableCard {
            cardEnabled: card.cardEnabled
            accessibleName: [card.name, card.routeDetail, card.batteryText, card.statusText]
                            .filter(function (part) { return part.length > 0; }).join(", ")
            accessibleDescription: qsTr("Emulate as %1. Slot %2. Rates %3.")
                                   .arg(card.emulateAsText)
                                   .arg(card.slotText)
                                   .arg(card.ratesText)
            onActivated: card.cardActivated()
            onContextMenuRequested: function (menuX, menuY, fromKeyboard) {
                card.contextMenuRequested(menuX, menuY, fromKeyboard);
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: Tokens.s0

                // Route-first header (40 px at 1.0x)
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
                                text: card.routeDetail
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

                // Worst-first status band (40 px at 1.0x), bleeding 8 px into card inset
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

                // 3 live fact rows (24 px each at 1.0x)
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
                        text: qsTr("Slot")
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
                        text: card.slotText
                        color: card.slotMuted ? Theme.muted : Theme.onSurface
                        font.pixelSize: Tokens.cardFontBody
                        font.features: ({ "tnum": 1 })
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
                        color: card.ratesPaused ? Theme.muted : Theme.onSurface
                        font.family: card.ratesPaused ? Tokens.sansFamily : Tokens.monoFamily
                        font.pixelSize: card.ratesPaused ? Tokens.cardFontBody : Tokens.cardFontDetail
                        font.features: ({ "tnum": 1 })
                        maximumLineCount: 1
                        elide: Text.ElideRight
                        lineHeightMode: Text.FixedHeight
                        lineHeight: card.ratesPaused ? Tokens.cardLineHeightBody : Tokens.cardLineHeightDetail
                        Accessible.ignored: true
                    }
                }

                Item { Layout.preferredHeight: Tokens.s6 }

                // Action bar (32 px at 1.0x): recovery CTA + 32 px Edit icon, OR full-width Edit binding
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Tokens.cardControlHeight
                    spacing: Tokens.s4

                    DishButton {
                        visible: card.recoveryActionText.length > 0
                        Layout.fillWidth: true
                        variant: card.recoveryActionFilled ? DishButton.Primary : DishButton.Outline
                        text: card.recoveryActionText
                        Accessible.description: card.name
                        onClicked: card.primaryActionClicked()
                    }

                    DishButton {
                        id: editIconBtn
                        visible: card.recoveryActionText.length > 0
                        variant: DishButton.Outline
                        iconOnly: true
                        iconGlyph: "tune"
                        text: qsTr("Edit binding")
                        Accessible.description: card.name
                        onClicked: card.editClicked()

                        DishToolTip {
                            visible: editIconBtn.hovered || editIconBtn.visualFocus
                            text: qsTr("Edit binding")
                        }
                    }

                    DishButton {
                        visible: card.recoveryActionText.length === 0
                        Layout.fillWidth: true
                        variant: DishButton.Outline
                        text: qsTr("Edit binding")
                        Accessible.description: card.name
                        onClicked: card.editClicked()
                    }
                }
            }
        }
    }
}
