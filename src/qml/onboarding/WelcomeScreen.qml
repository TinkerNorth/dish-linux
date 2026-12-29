// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// D-102 fast-track welcome screen (<= 2 taps to playing): centered mark,
// goal-oriented entry ("Play on this device" / "Use as controller"), and a
// quiet helper link to install Satellite or Sunshine. Esc exits cleanly.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Item {
    id: screen

    // runSetup=false lands directly on Home (fast-track Play); runSetup=true
    // opens the controller setup wizard immediately.
    signal finished(bool runSetup)

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"

    focus: true
    Keys.onEscapePressed: function (event) {
        screen.finished(false);
        event.accepted = true;
    }

    Component.onCompleted: primaryButton.forceActiveFocus(Qt.TabFocusReason)

    ColumnLayout {
        anchors.fill: parent
        spacing: Tokens.s4

        ScrollView {
            id: bodyScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: 0
            contentWidth: availableWidth
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            Item {
                width: bodyScroll.availableWidth
                height: Math.max(bodyScroll.availableHeight,
                                 heroColumn.implicitHeight + 2 * Tokens.pagePadding)

                ColumnLayout {
                    id: heroColumn
                    anchors.centerIn: parent
                    width: Math.min(Math.round(460 * Tokens.textScale),
                                    Tokens.sheetMaxWidth,
                                    Math.max(240, parent.width - 2 * Tokens.pagePadding))
                    spacing: Tokens.s6

                    Kit.BrandGlyph {
                        glyph: "dish-master"
                        Layout.preferredWidth: Tokens.glyphHero
                        Layout.preferredHeight: Tokens.glyphHero
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Kit.Eyebrow {
                        text: qsTr("Welcome to Dish")
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Label {
                        text: qsTr("Play your PC anywhere on your network")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textHero
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Label {
                        text: qsTr("Stream games and desktop apps from your PC with Satellite, Sunshine, Apollo, Vibepollo, Wolf, or Punktfunk, or forward a controller plugged into this device with low latency.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textBase
                        lineHeight: 1.55
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    Flow {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: Tokens.s2
                        spacing: Tokens.s4

                        Kit.DishButton {
                            id: primaryButton
                            variant: Kit.DishButton.Primary
                            text: qsTr("Play on this device")
                            onClicked: screen.finished(false)
                        }

                        Kit.OutlineButton {
                            text: qsTr("Use as controller")
                            onClicked: screen.finished(true)
                        }
                    }

                    Kit.DishButton {
                        text: qsTr("Install Satellite on your PC")
                        variant: Kit.DishButton.Outline
                        size: Kit.DishButton.Small
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: Tokens.s2
                        onClicked: App.openExternalUrl(screen.satelliteUrl)
                    }
                }
            }
        }
    }
}
