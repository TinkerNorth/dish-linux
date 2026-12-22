// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The one button type. Routed through Dish.Kit.Face.ButtonFace (D-26, D-76).

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import Dish.Kit.Face as Face

Button {
    id: control

    enum Variant { Primary, Outline, Destructive }
    enum Size { Normal, Small, Large }

    property int variant: DishButton.Outline
    property int size: DishButton.Normal
    property bool onTint: false
    property string iconGlyph: ""
    property bool iconOnly: false

    readonly property bool compact: control.size === DishButton.Small
    readonly property bool large: control.size === DishButton.Large

    readonly property color foreground: !control.enabled ? Theme.disabledFg
                                      : control.variant === DishButton.Primary ? Theme.onPrimary
                                      : control.variant === DishButton.Destructive ? Theme.error
                                      : Theme.onSurface

    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    font.pixelSize: control.large ? Tokens.textHeading
                  : control.compact ? Tokens.textDetail
                  : Tokens.textBase
    font.weight: control.large ? Font.DemiBold : buttonFace.labelWeight
    implicitHeight: control.large
                    ? Math.max(Tokens.cardControlHeight + Tokens.s7,
                               control.implicitContentHeight + Tokens.s8)
                    : Math.max(Tokens.cardControlHeight,
                               control.implicitContentHeight + Tokens.s4)
    implicitWidth: control.iconOnly
                   ? control.implicitHeight
                   : Math.max(control.implicitContentWidth + control.leftPadding + control.rightPadding,
                              control.implicitHeight)
    leftPadding: control.iconOnly
                 ? 0
                 : Math.round((control.compact ? Tokens.s5 : Tokens.s6)
                              * Math.min(Tokens.textScale, 1.5))
    rightPadding: control.iconOnly
                  ? 0
                  : Math.round((control.compact ? Tokens.s5 : Tokens.s6)
                               * Math.min(Tokens.textScale, 1.5))

    readonly property int cornerRadius: control.large ? Tokens.radiusCard : buttonFace.defaultRadius

    opacity: control.enabled ? 1.0 : Tokens.disabledOpacity

    Accessible.role: Accessible.Button
    Accessible.name: control.text

    Keys.onReturnPressed: control.clicked()
    Keys.onEnterPressed: control.clicked()

    contentItem: Item {
        id: contentRoot
        implicitWidth: control.iconOnly
                       ? Tokens.glyphSm
                       : (glyphIcon.visible ? glyphIcon.width + contentRow.spacing : 0)
                         + buttonLabel.implicitWidth
        implicitHeight: control.iconOnly
                        ? Tokens.glyphSm
                        : Math.max(glyphIcon.visible ? glyphIcon.height : 0,
                                   buttonLabel.implicitHeight)

        Row {
            id: contentRow
            anchors.centerIn: parent
            spacing: Tokens.s4

            BrandGlyph {
                id: glyphIcon
                visible: control.iconGlyph.length > 0
                         && (control.iconOnly || buttonFace.glyphWithWords)
                width: Tokens.glyphSm
                height: Tokens.glyphSm
                glyph: control.iconGlyph.length > 0 ? control.iconGlyph : "gear"
                tintColor: control.foreground
                anchors.verticalCenter: parent.verticalCenter
            }

            Text {
                id: buttonLabel
                visible: !control.iconOnly
                width: contentRoot.width > 0
                       ? Math.min(buttonLabel.implicitWidth,
                                  Math.max(0, contentRoot.width
                                              - (glyphIcon.visible
                                                 ? glyphIcon.width + contentRow.spacing : 0)))
                       : buttonLabel.implicitWidth
                text: control.text
                font: control.font
                color: control.foreground
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    background: Face.ButtonFace {
        id: buttonFace
        cornerRadius: control.cornerRadius
        filled: control.variant === DishButton.Primary
        destructive: control.variant === DishButton.Destructive
        onTint: control.onTint
        controlEnabled: control.enabled
        hovered: control.hovered
        pressed: control.down
        visualFocus: control.visualFocus
        reducedMotion: Tokens.reducedMotion
        transitionDuration: Tokens.durFast

        surfaceDimColor: Theme.surfaceDim
        primaryColor: Theme.primary
        primaryStrongColor: Theme.primaryStrong
        outlineStrongColor: Theme.outlineStrong
        mutedStrongColor: Theme.mutedStrong
        disabledColor: Theme.disabledFg
        errorColor: Theme.error
        errorFillColor: Theme.errorFill
        hoverWashColor: Theme.hoverWash
        pressWashColor: Theme.pressWash
        focusRingColor: Theme.focusRing
    }
}
