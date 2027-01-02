// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 Desktop PC Card (D-15, D-18, D-19, D-20, D-23, D-24, D-29, D-40, D-66, D-75).
// Unified card for Satellite and Moonlight hosts: 340 x 174 px at 1.00x.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: card

    // Empty-state variant (P0) in exact 340 x 174 box.
    property bool empty: false
    property string emptyTitle: qsTr("No PCs yet")
    property string emptyHint: qsTr("Install Satellite on a PC, or add a Moonlight host.")
    property string emptyActionText: qsTr("Add a connection")

    // Populated PC facts (all primitives, zero domain singleton reads per C3).
    property string name: ""
    property string kindLabel: ""
    property string address: ""
    property string glyphName: "satellite"
    property string statusText: ""
    // "success" | "primary" | "warning" | "error" | "muted"
    property string statusTone: "muted"
    property bool statusSpinner: false
    property string latencyText: ""
    property bool updateReady: false
    property string actionText: ""
    property bool actionFilled: false
    property int maxSlots: 16
    property int yourSlots: 0
    property int otherSlots: 0
    property bool slotsBlocked: false
    property string sessionText: ""
    property bool sessionMuted: false
    property string pointerText: ""
    property bool cardEnabled: true

    signal cardActivated()
    signal actionClicked()
    signal contextMenuRequested(real menuX, real menuY, bool fromKeyboard)

    readonly property bool tintedBand: card.statusTone === "warning" || card.statusTone === "error"
    readonly property color bandFill: card.statusTone === "error" ? Theme.errorFill
                                    : card.statusTone === "warning" ? Theme.warningFill
                                    : "transparent"

    implicitWidth: Tokens.cardWidth
    implicitHeight: Tokens.pcCardHeight

    // Instantiate ONLY the active variant (empty P0 vs populated) so cards never
    // carry a hidden duplicate QQuickItem subtree.
    Loader {
        anchors.fill: parent
        sourceComponent: card.empty ? emptyCardComponent : populatedCardComponent
    }

    // ── Empty P0 card in exact PC box ───────────────────────────────────────
    Component {
        id: emptyCardComponent

        Card {
            contentItem: ColumnLayout {
            spacing: Tokens.s6

            Item { Layout.fillHeight: true }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2

                BrandGlyph {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Tokens.glyphLg
                    Layout.preferredHeight: Tokens.glyphLg
                    glyph: "satellite"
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
                    objectName: "pcCardEmptyActionButton"
                    Layout.fillWidth: true
                    variant: DishButton.Primary
                    text: card.emptyActionText
                    onClicked: card.actionClicked()
                }
            }
        }
    }

    // ── Populated PC card ───────────────────────────────────────────────────
    Component {
        id: populatedCardComponent

        ActivatableCard {
            cardEnabled: card.cardEnabled
            accessibleName: [card.name, card.kindLabel, card.address, card.statusText, card.latencyText]
                            .filter(function (part) { return part.length > 0; }).join(", ")
            accessibleDescription: qsTr("Session %1. Pointer %2.")
                                   .arg(card.sessionText).arg(card.pointerText)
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
                    glyph: card.glyphName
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
                        spacing: Tokens.s2

                        Label {
                            visible: card.kindLabel.length > 0
                            text: card.kindLabel + " ·"
                            color: Theme.muted
                            font.pixelSize: Tokens.cardFontDetail
                            maximumLineCount: 1
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightDetail
                            Accessible.ignored: true
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: card.address
                            color: Theme.muted
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.cardFontDetail
                            maximumLineCount: 1
                            elide: Text.ElideMiddle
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

            // Status band (40 px at 1.0x) with PC action at end (D-18)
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

                    LoadingSpinner {
                        visible: card.statusSpinner
                        running: visible
                        Layout.preferredWidth: Tokens.glyphSm
                        Layout.preferredHeight: Tokens.glyphSm
                        Layout.alignment: Qt.AlignVCenter
                    }

                    StatusDot {
                        visible: !card.statusSpinner
                        Layout.alignment: Qt.AlignVCenter
                        token: card.statusTone
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: Tokens.s2

                        Label {
                            Layout.fillWidth: card.latencyText.length === 0 && !card.updateReady
                            Layout.minimumWidth: 0
                            text: card.statusText
                            color: card.statusTone === "muted" ? Theme.muted : Theme.onSurface
                            font.pixelSize: Tokens.cardFontBody
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightBody
                            Accessible.ignored: true
                        }

                        Label {
                            visible: card.latencyText.length > 0
                            text: "· " + card.latencyText
                            color: Theme.muted
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.cardFontDetail
                            font.features: ({ "tnum": 1 })
                            maximumLineCount: 1
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightDetail
                            Accessible.ignored: true
                        }

                        Label {
                            visible: card.updateReady
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: qsTr("· Update ready")
                            color: Theme.muted
                            font.pixelSize: Tokens.cardFontDetail
                            maximumLineCount: 1
                            elide: Text.ElideRight
                            lineHeightMode: Text.FixedHeight
                            lineHeight: Tokens.cardLineHeightDetail
                            Accessible.ignored: true
                        }
                    }

                    // Click-isolation container: catches pointer presses inside the
                    // action button bounds (even when disabled) so clicking the action
                    // control never bleeds into ActivatableCard's surfaceButton.
                    Item {
                        visible: card.actionText.length > 0
                        implicitWidth: actionBtn.implicitWidth
                        implicitHeight: actionBtn.implicitHeight

                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.LeftButton
                            preventStealing: true
                        }

                        DishButton {
                            id: actionBtn
                            objectName: "pcCardActionButton"
                            anchors.fill: parent
                            variant: card.actionFilled ? DishButton.Primary : DishButton.Outline
                            onTint: card.tintedBand
                            text: card.actionText
                            Accessible.description: card.statusText
                            onClicked: card.actionClicked()
                        }
                    }
                }
            }

            Item { Layout.preferredHeight: Tokens.s2 }

            // Session fact row (24 px at 1.0x) with adaptive SlotMeter
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: Tokens.cardRowHeight
                spacing: Tokens.s6

                Label {
                    Layout.preferredWidth: Tokens.cardLabelWidth
                    text: qsTr("Session")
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
                    spacing: Tokens.s4

                    SlotMeter {
                        visible: card.maxSlots > 0 && (card.yourSlots > 0 || card.otherSlots > 0)
                        Layout.preferredWidth: 44
                        Layout.alignment: Qt.AlignVCenter
                        maxSlots: card.maxSlots
                        yourSlots: card.yourSlots
                        otherSlots: card.otherSlots
                        blocked: card.slotsBlocked
                    }

                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: card.sessionText
                        color: card.sessionMuted ? Theme.muted : Theme.onSurface
                        font.pixelSize: Tokens.cardFontBody
                        font.features: ({ "tnum": 1 })
                        maximumLineCount: 1
                        elide: Text.ElideRight
                        lineHeightMode: Text.FixedHeight
                        lineHeight: Tokens.cardLineHeightBody
                        Accessible.ignored: true
                    }
                }
            }

            // Pointer fact row (24 px at 1.0x)
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: Tokens.cardRowHeight
                spacing: Tokens.s6

                Label {
                    Layout.preferredWidth: Tokens.cardLabelWidth
                    text: qsTr("Pointer")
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
                    text: card.pointerText
                    color: Theme.onSurface
                    font.pixelSize: Tokens.cardFontBody
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    lineHeightMode: Text.FixedHeight
                    lineHeight: Tokens.cardLineHeightBody
                    Accessible.ignored: true
                }
            }
        }
    }
    }
}
