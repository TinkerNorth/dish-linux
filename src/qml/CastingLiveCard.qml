// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// CastingLiveCard — Home card rendered for each active Cast session
// (App.play.activeCastSessions) with Pull here, Sound here, Stop, and expandable
// Companion Remote including Protocol v8 TV HUD overlay control
// (POST /api/screen/overlay: Off | Intro | Always).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Kit.Card {
    id: card

    required property var session
    property bool remoteExpanded: false

    signal openDestinationPicker(string pcId, string pcName)

    readonly property string pcId: String(card.session.connectionId || card.session.pcId || "")
    readonly property string pcName: String(card.session.pcName || "")
    readonly property string tvName: String(card.session.tvName || qsTr("TV"))
    readonly property string appName: String(card.session.appName || "")
    readonly property bool soundHere: Boolean(card.session.soundHereOn !== undefined
                                              ? card.session.soundHereOn
                                              : card.session.soundHere)
    readonly property string overlayMode: {
        const raw = String(card.session.overlayMode || "intro");
        return raw === "always" ? "pinned" : raw;
    }

    readonly property var overlayOptions: [
        { label: qsTr("Off"),    value: "off" },
        { label: qsTr("Intro"),  value: "intro" },
        { label: qsTr("Always"), value: "pinned" }
    ]

    contentItem: ColumnLayout {
        spacing: Tokens.s4

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            Kit.StatusMark {
                token: "primary"
                Layout.alignment: Qt.AlignVCenter
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                Label {
                    text: qsTr("%1 on %2").arg(card.pcName).arg(card.tvName)
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textHeading
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                Label {
                    visible: card.appName.length > 0
                    text: qsTr("Playing %1").arg(card.appName)
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s2

            Kit.KitButton {
                objectName: "castingPullHereButton"
                size: Kit.DishButton.Small
                text: qsTr("Pull here")
                onClicked: App.play.showScreenHere(card.pcId)
            }

            Kit.OutlineButton {
                objectName: "castingSoundHereButton"
                size: Kit.DishButton.Small
                text: card.soundHere ? qsTr("Sound here: On") : qsTr("Sound here")
                onClicked: App.play.toggleSoundHere(card.pcId)
            }

            Kit.OutlineButton {
                objectName: "castingSwitchTvButton"
                size: Kit.DishButton.Small
                text: qsTr("Switch TV")
                onClicked: card.openDestinationPicker(card.pcId, card.pcName)
            }

            Kit.OutlineButton {
                objectName: "castingRemoteToggleButton"
                size: Kit.DishButton.Small
                text: card.remoteExpanded ? qsTr("Hide remote") : qsTr("Remote")
                onClicked: card.remoteExpanded = !card.remoteExpanded
            }

            Kit.DishButton {
                objectName: "castingStopButton"
                size: Kit.DishButton.Small
                variant: Kit.DishButton.Destructive
                text: qsTr("Stop")
                onClicked: App.play.stopScreen(card.pcId)
            }
        }

        ColumnLayout {
            visible: card.remoteExpanded
            Layout.fillWidth: true
            spacing: Tokens.s3

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.outlineSubtle
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Label {
                    text: qsTr("TV telemetry")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    Repeater {
                        model: card.overlayOptions
                        delegate: Kit.DishButton {
                            required property var modelData
                            size: Kit.DishButton.Small
                            variant: card.overlayMode === modelData.value
                                     ? Kit.DishButton.Primary
                                     : Kit.DishButton.Outline
                            text: modelData.label
                            onClicked: App.play.setCastOverlay(card.pcId, modelData.value)
                        }
                    }
                }
            }

            Flow {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTr("Guide")
                    onClicked: App.play.input.sendPlayGuideButton(card.pcId)
                }
            }
        }
    }
}
