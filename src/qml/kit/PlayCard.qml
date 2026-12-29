// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish D-91 Desktop Play Card (play-card.md, D-94 A34): 340 x 206 px at 1.00x
// (Tokens.playCardHeight). Header identical to PcCard, status band with glyph
// actions (Sound here / Stop) or connection fix at the end, and a 3-slot app
// tile row where each tile keeps a fixed one-third width regardless of count.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: card

    property string name: ""
    property string kindLabel: ""
    property string address: ""
    property string glyphName: "satellite"
    property string statusText: ""
    property string statusTone: "muted"
    property bool statusSpinner: false
    property bool tilesEnabled: true
    property var tiles: []
    property bool showSoundHere: false
    property bool soundHereOn: false
    property bool soundHereDisabled: false
    property bool soundOffEverywhere: false
    property bool showStop: false
    property bool actionsEnabled: true
    property bool showDestinationPill: false
    property string destinationLabel: qsTr("This device")
    property string fixText: ""
    property bool fixFilled: false

    signal cardActivated()
    signal appActivated(string appId)
    signal allAppsActivated()
    signal soundHereClicked()
    signal stopClicked()
    signal destinationClicked()
    signal fixClicked()
    signal contextMenuRequested(real menuX, real menuY, bool fromKeyboard)

    readonly property bool tintedBand: card.statusTone === "warning" || card.statusTone === "error"
    readonly property color bandFill: card.statusTone === "error" ? Theme.errorFill
                                    : card.statusTone === "warning" ? Theme.warningFill
                                    : "transparent"

    implicitWidth: Tokens.cardWidth
    implicitHeight: Tokens.playCardHeight

    ActivatableCard {
        anchors.fill: parent
        accessibleName: [qsTr("Play"), card.name, card.kindLabel, card.address, card.statusText]
                        .filter(function (part) { return part.length > 0; }).join(", ")
        onActivated: card.cardActivated()
        onContextMenuRequested: function (menuX, menuY, fromKeyboard) {
            card.contextMenuRequested(menuX, menuY, fromKeyboard);
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: Tokens.s0

            // 1. Header (40 px at 1.0x — identical to PcCard)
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

            // 2. Status band (40 px at 1.0x) with desktop glyph actions or fix at end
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
                    spacing: Tokens.s3

                    LoadingSpinner {
                        visible: card.statusSpinner
                        running: visible
                        Layout.preferredWidth: Tokens.glyphSm
                        Layout.preferredHeight: Tokens.glyphSm
                        Layout.alignment: Qt.AlignVCenter
                    }

                    StatusMark {
                        visible: !card.statusSpinner
                        Layout.alignment: Qt.AlignVCenter
                        token: card.statusTone
                    }

                    Label {
                        Layout.fillWidth: true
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

                    // "Play on: …" unified Cast destination pill
                    AbstractButton {
                        id: destPill
                        objectName: "playCardDestinationPill"
                        visible: card.showDestinationPill && card.fixText.length === 0
                        enabled: card.actionsEnabled
                        implicitHeight: Tokens.cardControlHeight
                        leftPadding: Tokens.s3
                        rightPadding: Tokens.s3
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Play on: %1").arg(card.destinationLabel)
                        onClicked: card.destinationClicked()

                        background: Rectangle {
                            radius: Tokens.radiusPill
                            color: destPill.hovered ? Theme.primaryFill : Theme.surfaceDim
                            border.width: destPill.visualFocus ? 2 : 1
                            border.color: destPill.visualFocus ? Theme.focusRing : Theme.outlineStrong
                        }

                        contentItem: Label {
                            text: qsTr("Play on: %1").arg(card.destinationLabel)
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textCaption
                            font.weight: Font.DemiBold
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                    }

                    // Glyph-only Sound here toggle (D-91 desktop spec)
                    AbstractButton {
                        id: soundBtn
                        visible: card.showSoundHere && card.fixText.length === 0
                        enabled: card.actionsEnabled && !card.soundHereDisabled
                        implicitWidth: Tokens.cardControlHeight
                        implicitHeight: Tokens.cardControlHeight
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus

                        readonly property string tipText:
                            card.soundHereDisabled
                            ? qsTr("Sound not supported")
                            : card.soundHereOn
                              ? qsTr("Sound here · On")
                              : card.soundOffEverywhere
                                ? qsTr("Sound here · Sound off")
                                : qsTr("Sound here")

                        Accessible.role: Accessible.Button
                        Accessible.name: soundBtn.tipText
                        Accessible.checkable: true
                        Accessible.checked: card.soundHereOn
                        Accessible.description: card.statusText

                        onClicked: card.soundHereClicked()

                        DishToolTip {
                            visible: soundBtn.hovered || soundBtn.visualFocus
                            delay: 400
                            text: soundBtn.tipText
                        }

                        background: Rectangle {
                            radius: Tokens.radiusButton
                            color: !soundBtn.enabled ? Theme.disabledFill
                                 : card.soundHereOn ? Theme.primaryFill
                                 : soundBtn.down ? Theme.pressWash
                                 : soundBtn.hovered ? Theme.hoverWash
                                 : Theme.surfaceDim
                            border.width: card.soundHereOn ? 2 : 1
                            border.color: !soundBtn.enabled ? Theme.disabledFg
                                        : card.soundHereOn ? Theme.primary
                                        : Theme.outlineStrong

                            Rectangle {
                                visible: soundBtn.visualFocus
                                anchors.fill: parent
                                anchors.margins: -Tokens.s1
                                radius: Tokens.radiusButton + Tokens.s1
                                color: "transparent"
                                border.width: 2
                                border.color: Theme.focusRing
                            }
                        }

                        contentItem: Item {
                            BrandGlyph {
                                anchors.centerIn: parent
                                width: Tokens.glyphSm
                                height: Tokens.glyphSm
                                glyph: card.soundHereOn ? "sound-here"
                                     : (card.soundOffEverywhere && !card.soundHereDisabled) ? "sound-off"
                                     : "sound"
                                tintColor: !soundBtn.enabled ? Theme.disabledFg
                                         : card.soundHereOn ? Theme.onPrimaryFill
                                         : Theme.onSurface
                            }
                        }
                    }

                    // Glyph-only Stop button (D-91 desktop spec)
                    AbstractButton {
                        id: stopBtn
                        visible: card.showStop && card.fixText.length === 0
                        enabled: card.actionsEnabled
                        implicitWidth: Tokens.cardControlHeight
                        implicitHeight: Tokens.cardControlHeight
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus

                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Stop")
                        Accessible.description: card.statusText

                        onClicked: card.stopClicked()

                        DishToolTip {
                            visible: stopBtn.hovered || stopBtn.visualFocus
                            delay: 400
                            text: qsTr("Stop")
                        }

                        background: Rectangle {
                            radius: Tokens.radiusButton
                            color: !stopBtn.enabled ? Theme.disabledFill
                                 : stopBtn.down ? Theme.pressWash
                                 : stopBtn.hovered ? Theme.hoverWash
                                 : Theme.surfaceDim
                            border.width: 1
                            border.color: stopBtn.enabled ? Theme.outlineStrong : Theme.disabledFg

                            Rectangle {
                                visible: stopBtn.visualFocus
                                anchors.fill: parent
                                anchors.margins: -Tokens.s1
                                radius: Tokens.radiusButton + Tokens.s1
                                color: "transparent"
                                border.width: 2
                                border.color: Theme.focusRing
                            }
                        }

                        contentItem: Item {
                            BrandGlyph {
                                anchors.centerIn: parent
                                width: Tokens.glyphSm
                                height: Tokens.glyphSm
                                glyph: "stop"
                                tintColor: stopBtn.enabled ? Theme.onSurface : Theme.disabledFg
                            }
                        }
                    }

                    // Connection fix button (never beside Sound here / Stop)
                    DishButton {
                        visible: card.fixText.length > 0
                        variant: card.fixFilled ? DishButton.Primary : DishButton.Outline
                        onTint: card.tintedBand
                        text: card.fixText
                        Accessible.description: card.statusText
                        onClicked: card.fixClicked()
                    }
                }
            }

            Item { Layout.preferredHeight: Tokens.s3 }

            // 3. App tile row: fixed 3-column grid so a tile never shifts width
            //    as the PC adds or removes apps (D-91 / app-tile.md).
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: -Tokens.cardInsetDense
                Layout.rightMargin: -Tokens.cardInsetDense
                Layout.preferredHeight: Tokens.appTileHeight
                spacing: Tokens.s3

                Repeater {
                    model: 3
                    delegate: Item {
                        id: slotItem
                        required property int index
                        readonly property var tileData: (card.tiles && slotItem.index < card.tiles.length)
                                                        ? card.tiles[slotItem.index] : null
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        Layout.preferredHeight: Tokens.appTileHeight

                        AppTile {
                            anchors.fill: parent
                            visible: slotItem.tileData !== null
                            enabled: slotItem.tileData !== null
                                     && (card.tilesEnabled || Boolean(slotItem.tileData.allApps))
                            appName: slotItem.tileData ? String(slotItem.tileData.name || "") : ""
                            glyphName: slotItem.tileData ? String(slotItem.tileData.glyph || "app") : "app"
                            artUrl: slotItem.tileData ? String(slotItem.tileData.artUrl || "") : ""
                            artAspect: slotItem.tileData ? String(slotItem.tileData.artAspect || "") : ""
                            fallbackPaletteIdx: slotItem.tileData ? Number(slotItem.tileData.fallbackPaletteIdx || 0) : 0
                            monogram: slotItem.tileData ? String(slotItem.tileData.monogram || "") : ""
                            running: slotItem.tileData ? Boolean(slotItem.tileData.running) : false
                            closing: slotItem.tileData ? Boolean(slotItem.tileData.closing) : false
                            selected: slotItem.tileData ? Boolean(slotItem.tileData.selected) : false
                            allApps: slotItem.tileData ? Boolean(slotItem.tileData.allApps) : false
                            pcName: card.name
                            statusHint: card.statusText
                            onClicked: {
                                if (!slotItem.tileData)
                                    return;
                                if (slotItem.tileData.allApps)
                                    card.allAppsActivated();
                                else
                                    card.appActivated(String(slotItem.tileData.appId || ""));
                            }
                        }
                    }
                }
            }
        }
    }
}
