// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DarkCinemaButton — unified dark-cinema action/chip/key button for the Play
// surface overlays, drawers, status banner, and on-screen keyboard. Pure kit
// component using playPill* tokens and FocusFace.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

AbstractButton {
    id: btn

    property bool active: false
    property bool destructive: false
    // "chip" (bordered transparent) | "filled" (playPillKeySurface) | "key" (filled mono OSK key) | "ghost" (borderless until active/destructive/highContrast)
    property string surface: "chip"
    property string shortcutHint: ""
    property int cornerRadius: Tokens.radiusButton
    property int labelPixelSize: Tokens.textDetail
    property bool boldLabel: btn.active || btn.destructive || btn.surface === "ghost" || btn.surface === "key"
    property bool monoLabel: btn.surface === "key"
    property bool radioRole: false
    property bool mutedLabel: false

    readonly property bool filledBg: btn.surface === "filled" || btn.surface === "key"

    leftPadding: btn.surface === "ghost" ? Tokens.s5 : (btn.surface === "key" ? Tokens.s3 : Tokens.s4)
    rightPadding: btn.surface === "ghost" ? Tokens.s5 : (btn.surface === "key" ? Tokens.s3 : Tokens.s4)
    topPadding: Tokens.s2
    bottomPadding: Tokens.s2
    implicitHeight: Math.max(Tokens.minTouch,
                             btnRow.implicitHeight + btn.topPadding + btn.bottomPadding)
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    opacity: (btn.enabled || btn.surface === "ghost") ? 1.0 : Tokens.disabledOpacity

    Accessible.role: btn.radioRole ? Accessible.RadioButton : Accessible.Button
    Accessible.checkable: btn.radioRole
    Accessible.checked: btn.radioRole ? btn.active : btn.checked
    Accessible.name: btn.text

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: btn.cornerRadius
            color: !btn.enabled ? "transparent"
                 : btn.destructive
                   ? (btn.hovered ? Theme.playPillErrorFill
                      : (btn.filledBg ? Theme.playPillKeySurface : "transparent"))
                 : btn.active ? Theme.playPillActiveFill
                 : btn.hovered ? Theme.playPillHover
                 : (btn.filledBg ? Theme.playPillKeySurface : "transparent")
            border.width: btn.surface === "ghost"
                          ? ((btn.active || btn.destructive || Theme.highContrast) ? 1 : 0)
                          : 1
            border.color: !btn.enabled ? Theme.playPillBorder
                        : btn.destructive ? Theme.playPillError
                        : btn.active ? Theme.playPillPrimary
                        : Theme.playPillBorder
        }
        Face.FocusFace {
            active: btn.visualFocus
            cornerRadius: btn.cornerRadius
            ringColor: btn.destructive ? Theme.playPillError : Theme.playPillPrimary
        }
    }

    contentItem: RowLayout {
        id: btnRow
        spacing: Tokens.s2

        Text {
            Layout.fillWidth: true
            text: btn.text
            font.family: btn.monoLabel ? Tokens.monoFamily : Tokens.sansFamily
            font.pixelSize: btn.labelPixelSize
            font.weight: btn.boldLabel ? Font.DemiBold : Font.Normal
            color: !btn.enabled ? Theme.playPillDisabled
                 : btn.destructive ? Theme.playPillError
                 : btn.active ? Theme.playPillPrimary
                 : btn.mutedLabel ? Theme.playPillMuted
                 : Theme.playPillText
            elide: Text.ElideRight
            horizontalAlignment: btn.shortcutHint.length > 0 ? Text.AlignLeft : Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }

        Text {
            visible: btn.shortcutHint.length > 0
            text: btn.shortcutHint
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textMonoDetail
            color: Theme.playPillMuted
            verticalAlignment: Text.AlignVCenter
            Accessible.ignored: true
        }
    }
}
