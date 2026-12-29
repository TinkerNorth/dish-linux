// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Themed desktop context menu with overlay elevation shadow and high-contrast
// border stepping. Positioned via popupAt(cardItem, menuX, menuY).

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import Dish.Chrome

Menu {
    id: menu

    padding: Tokens.s2
    topPadding: Tokens.s2
    bottomPadding: Tokens.s2

    function popupAt(cardItem, menuX, menuY) {
        if (cardItem)
            menu.popup(cardItem, menuX, menuY);
        else
            menu.popup();
    }

    background: Rectangle {
        implicitWidth: Tokens.menuMinWidth
        color: Theme.surfaceFloating
        border.width: 1
        border.color: Theme.highContrast ? Theme.outlineStrong : Theme.outline
        radius: Tokens.radiusButton

        layer.enabled: menu.opened && !Theme.highContrast
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Math.min(1.0, Math.max(0.0, Theme.shadowOverlayBlur / 32.0))
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }
    }
}
