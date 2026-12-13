// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Field-level validation is drawn HERE, never in a toast: a rejection that
// leaves the sheet open must say so on the sheet. The message reserves its own
// height so the layout does not jump when the error appears.

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import Dish.Kit.Face as Face

TextField {
    id: field

    property bool hasError: false
    property string errorText: ""

    readonly property int errorExtra: (field.hasError && field.errorText.length > 0)
                                      ? errorLabel.implicitHeight + Tokens.s1 : 0

    // TextField is a TextInput, not a Control, so it has no `visualFocus`;
    // derive the same rule so a click into the field does not draw the ring.
    readonly property bool keyboardFocus: field.activeFocus
                                          && (field.focusReason === Qt.TabFocusReason
                                              || field.focusReason === Qt.BacktabFocusReason
                                              || field.focusReason === Qt.ShortcutFocusReason)

    implicitHeight: Tokens.cardControlHeight + field.errorExtra
    topPadding: Tokens.s3
    bottomPadding: Tokens.s3 + field.errorExtra
    leftPadding: Tokens.s4
    rightPadding: Tokens.s4
    color: Theme.onSurface
    placeholderTextColor: Theme.muted
    selectionColor: Theme.primary
    selectedTextColor: Theme.onPrimary
    font.pixelSize: Tokens.textBase

    Accessible.description: field.hasError ? field.errorText : ""

    background: Item {
        Face.ControlFace {
            id: frame
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: parent.height - field.errorExtra
            cornerRadius: Tokens.radiusButton
            hasError: field.hasError
            controlEnabled: field.enabled
            activeFocusBorder: field.activeFocus
            visualFocus: field.keyboardFocus
            reducedMotion: Tokens.reducedMotion
            transitionDuration: Tokens.durFast
            surfaceColor: Theme.surface
            borderColor: Theme.outlineStrong
            selectedBorderColor: Theme.primary
            errorBorderColor: Theme.error
            disabledBorderColor: Theme.disabledFg
            focusRingColor: Theme.focusRing
        }

        Text {
            id: errorLabel
            anchors.top: frame.bottom
            anchors.topMargin: Tokens.s1
            anchors.left: frame.left
            anchors.right: frame.right
            visible: field.hasError && field.errorText.length > 0
            text: field.errorText
            color: Theme.error
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        }
    }
}
