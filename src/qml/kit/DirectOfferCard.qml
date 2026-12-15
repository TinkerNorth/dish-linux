// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Quiet Direct-mode offer and USB udev/Flatpak recovery card beneath attached
// controllers on ControllersPage (D-67, D-79).

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Card {
    id: offer

    property string heading: ""
    property string body: ""
    property string actionText: ""
    property string secondaryActionText: ""
    property bool warningTone: false

    signal actionClicked()
    signal secondaryActionClicked()

    contentItem: RowLayout {
        spacing: Tokens.s6

        StatusDot {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: Tokens.s2
            token: offer.warningTone ? "warning" : "primary"
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s2

            Label {
                Layout.fillWidth: true
                text: offer.heading
                color: Theme.onSurface
                font.pixelSize: Tokens.textBase
                font.weight: Font.DemiBold
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: offer.body
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
            }

            Flow {
                visible: offer.actionText.length > 0 || offer.secondaryActionText.length > 0
                Layout.fillWidth: true
                Layout.topMargin: Tokens.s2
                spacing: Tokens.s4

                DishButton {
                    visible: offer.actionText.length > 0
                    variant: DishButton.Outline
                    text: offer.actionText
                    onClicked: offer.actionClicked()
                }

                DishButton {
                    visible: offer.secondaryActionText.length > 0
                    variant: DishButton.Outline
                    text: offer.secondaryActionText
                    onClicked: offer.secondaryActionClicked()
                }
            }
        }
    }
}
