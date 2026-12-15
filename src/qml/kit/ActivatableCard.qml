// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop activatable card (D-21, D-23, D-26, D-47): whole card is a keyboard-
// focusable AbstractButton inside a FocusScope so Return/Space opens the object
// page while inner action buttons remain separate later Tab stops.

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: scope

    property string accessibleName: ""
    property string accessibleDescription: ""
    property bool cardEnabled: true
    property int cardPadding: Tokens.cardInset
    default property alias content: bodySlot.data

    signal activated()
    signal contextMenuRequested()

    implicitWidth: Tokens.cardWidth
    implicitHeight: bodySlot.implicitHeight + 2 * scope.cardPadding + 2

    AbstractButton {
        id: surfaceButton
        anchors.fill: parent
        enabled: scope.cardEnabled
        focus: true
        focusPolicy: Qt.StrongFocus
        hoverEnabled: true

        Accessible.role: Accessible.ListItem
        Accessible.name: scope.accessibleName
        Accessible.description: scope.accessibleDescription

        onClicked: scope.activated()
        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: scope.contextMenuRequested()
        }
        Keys.onReturnPressed: scope.activated()
        Keys.onEnterPressed: scope.activated()
        Keys.onMenuPressed: scope.contextMenuRequested()
        Keys.onPressed: function (event) {
            if (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier)) {
                event.accepted = true;
                scope.contextMenuRequested();
            }
        }

        background: Face.ControlFace {
            cornerRadius: Tokens.radiusCard
            filled: true
            interactive: true
            hovered: surfaceButton.hovered
            pressed: surfaceButton.down
            controlEnabled: surfaceButton.enabled
            visualFocus: surfaceButton.visualFocus
            reducedMotion: Tokens.reducedMotion
            transitionDuration: Tokens.durFast
            surfaceColor: Theme.surface
            borderColor: Theme.outlineSubtle
            disabledBorderColor: Theme.disabledFg
            hoverWashColor: Theme.hoverWash
            pressWashColor: Theme.pressWash
            focusRingColor: Theme.focusRing
        }

        contentItem: Item {}
    }

    Item {
        id: bodySlot
        anchors.fill: parent
        anchors.margins: scope.cardPadding + 1
    }
}
