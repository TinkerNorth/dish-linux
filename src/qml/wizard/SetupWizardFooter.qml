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

    required property bool compactFooter
    required property string hintText
    required property int step
    required property bool applying
    required property string primaryLabel
    required property bool primaryEnabled
    required property real maxFlowWidth

    signal backRequested()
    signal cancelRequested()
    signal primaryRequested()

    spacing: Tokens.s2

    Rectangle {
        implicitHeight: 1
        color: Theme.outline
        Layout.fillWidth: true
    }

    Label {
        visible: footer.compactFooter && footer.hintText.length > 0
        text: footer.hintText
        color: Theme.muted
        font.pixelSize: Tokens.textDetail
        elide: Text.ElideRight
        Layout.fillWidth: true
    }

    GridLayout {
        Layout.fillWidth: true
        columns: footer.compactFooter ? 1 : 3
        columnSpacing: Tokens.s4
        rowSpacing: Tokens.s3

        Flow {
            Layout.maximumWidth: footer.maxFlowWidth
            spacing: Tokens.s3

            Kit.DishButton {
                text: qsTranslate("SetupWizardPage", "‹ Back")
                variant: Kit.DishButton.Outline
                enabled: footer.step > 0 && !footer.applying
                onClicked: footer.backRequested()
            }
            Kit.DishButton {
                text: qsTranslate("SetupWizardPage", "Cancel")
                variant: Kit.DishButton.Outline
                enabled: !footer.applying
                onClicked: footer.cancelRequested()
            }
        }

        Label {
            visible: !footer.compactFooter
            text: footer.hintText
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            elide: Text.ElideRight
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.leftMargin: Tokens.s2
        }

        Kit.DishButton {
            text: footer.primaryLabel
            variant: Kit.DishButton.Primary
            enabled: footer.primaryEnabled
            Layout.alignment: Qt.AlignRight
            onClicked: footer.primaryRequested()
        }
    }
}
