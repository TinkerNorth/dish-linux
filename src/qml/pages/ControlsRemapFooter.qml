// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

ColumnLayout {
    id: footer

    required property string slotId
    required property var remap
    required property bool compactRows

    signal changed()
    signal resetRequested()

    spacing: Tokens.s6

    Kit.Card {
        Layout.fillWidth: true
        dense: true

        contentItem: ColumnLayout {
            spacing: Tokens.s3

            Kit.LabeledSwitch {
                Layout.fillWidth: true
                label: qsTranslate("ControlsRemapPage", "Invert left stick Y")
                checked: footer.remap.invertLeftY === true
                onToggled: checked => {
                    App.controllers.setSlotInvert(footer.slotId, "leftY", checked);
                    footer.changed();
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.outline
            }
            Kit.LabeledSwitch {
                Layout.fillWidth: true
                label: qsTranslate("ControlsRemapPage", "Invert right stick Y")
                checked: footer.remap.invertRightY === true
                onToggled: checked => {
                    App.controllers.setSlotInvert(footer.slotId, "rightY", checked);
                    footer.changed();
                }
            }
        }
    }

    GridLayout {
        Layout.fillWidth: true
        columns: footer.compactRows ? 1 : 2
        columnSpacing: Tokens.s5
        rowSpacing: Tokens.s3

        Label {
            Layout.fillWidth: true
            text: qsTranslate("ControlsRemapPage",
                              "Stored for this controller model. Applies on the next report, no re-attach.")
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        }
        Kit.DishButton {
            variant: Kit.DishButton.Outline
            text: qsTranslate("ControlsRemapPage", "Reset to defaults")
            onClicked: footer.resetRequested()
        }
    }
}
