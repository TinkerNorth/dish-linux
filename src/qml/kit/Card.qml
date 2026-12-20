// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The rounded, outlined panel. Routed through Dish.Kit.Face.ControlFace.

import QtQuick
import QtQuick.Controls
import Dish.Chrome
import Dish.Kit.Face as Face

Control {
    id: card

    property bool filled: true
    property bool dense: false

    topPadding: card.dense ? Tokens.cardInsetDense : Tokens.cardInset
    bottomPadding: card.dense ? Tokens.cardInsetDense : Tokens.cardInset
    leftPadding: card.dense ? Tokens.s6 : Tokens.cardInset
    rightPadding: card.dense ? Tokens.s6 : Tokens.cardInset

    background: Face.ControlFace {
        cornerRadius: Tokens.radiusCard
        filled: card.filled
        surfaceColor: Theme.surface
        borderColor: Theme.outlineSubtle
        reducedMotion: Tokens.reducedMotion
        transitionDuration: Tokens.durFast
    }
}
