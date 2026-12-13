// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// KitTextField's multi-line sibling, for prose a person writes in their own
// words (the support report). The same frame, focus ring and palette; the text
// wraps, and the field starts at three lines and grows with what is written.

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import Dish.Kit.Face as Face

TextArea {
    id: area

    // TextArea is a TextEdit, not a Control, so it has no `visualFocus`; the same rule as
    // KitTextField keeps a click into the field from drawing the ring.
    readonly property bool keyboardFocus: area.activeFocus
                                          && (area.focusReason === Qt.TabFocusReason
                                              || area.focusReason === Qt.BacktabFocusReason
                                              || area.focusReason === Qt.ShortcutFocusReason)

    implicitHeight: Math.max(88, Tokens.cardLineHeightBody * 3 + area.topPadding + area.bottomPadding,
                             area.contentHeight + area.topPadding + area.bottomPadding)
    topPadding: Tokens.s3
    bottomPadding: Tokens.s3
    leftPadding: Tokens.s4
    rightPadding: Tokens.s4
    wrapMode: TextEdit.Wrap
    color: Theme.onSurface
    placeholderTextColor: Theme.muted
    selectionColor: Theme.primary
    selectedTextColor: Theme.onPrimary
    font.pixelSize: Tokens.textBase

    Accessible.name: area.placeholderText

    background: Face.ControlFace {
        cornerRadius: Tokens.radiusButton
        controlEnabled: area.enabled
        activeFocusBorder: area.activeFocus
        visualFocus: area.keyboardFocus
        reducedMotion: Tokens.reducedMotion
        transitionDuration: Tokens.durFast
        surfaceColor: Theme.surface
        borderColor: Theme.outlineStrong
        selectedBorderColor: Theme.primary
        disabledBorderColor: Theme.disabledFg
        focusRingColor: Theme.focusRing
    }
}
