// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DishContextMenu — themed desktop card context menu (D-49). Pure kit
// component: renders ordered grouped items with native MenuSeparator group
// dividers, overlay elevation shadow (disabled in High Contrast), destructive
// Theme.error styling, and arrow cursor.
//
// Instantiated lazily via Loader only when popup() / popupAt() is invoked, so
// idle cards allocate zero closed Menu, MultiEffect, TextMetrics, or MenuItem
// objects.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import Dish.Chrome

Item {
    id: root
    width: Tokens.s0
    height: Tokens.s0

    // Static fallback array of { id: string, label: string, group: int, destructive: bool }.
    property var items: []
    // Optional zero-arg provider called only inside popup()/popupAt() so closed menus do zero work.
    property var itemsProvider: null

    property var _activeItems: []
    property bool _openRequested: false
    property Item _anchorItem: null
    property real _popupX: 0
    property real _popupY: 0

    signal actionTriggered(string actionId)

    function _openWithAnchor(anchorItem, xPos, yPos) {
        const resolved = typeof root.itemsProvider === "function"
                         ? root.itemsProvider()
                         : root.items;
        if (!resolved || resolved.length === 0)
            return false;
        root._activeItems = resolved;
        root._anchorItem = anchorItem ? anchorItem : null;
        root._popupX = xPos !== undefined ? Number(xPos) : 0;
        root._popupY = yPos !== undefined ? Number(yPos) : 0;
        if (root._openRequested)
            root._openRequested = false;
        root._openRequested = true;
        return true;
    }

    function popup(xPos, yPos) {
        return root._openWithAnchor(null, xPos, yPos);
    }

    function popupAt(anchorItem, xPos, yPos) {
        return root._openWithAnchor(anchorItem, xPos, yPos);
    }

    function close() {
        root._openRequested = false;
        root._activeItems = [];
        root._anchorItem = null;
    }

    Loader {
        id: menuLoader
        active: root._openRequested
        sourceComponent: menuComponent
    }

    Component {
        id: menuSeparatorComponent

        MenuSeparator {
            padding: Tokens.s0
            topPadding: Tokens.s1
            bottomPadding: Tokens.s1
            leftPadding: Tokens.s2
            rightPadding: Tokens.s2

            contentItem: Rectangle {
                implicitHeight: 1
                color: Theme.highContrast ? Theme.outlineStrong : Theme.outlineSubtle
            }
        }
    }

    Component {
        id: menuItemComponent

        MenuItem {
            id: menuItem

            property string actionId: ""
            property string actionLabel: ""
            property bool isDestructive: false

            text: menuItem.actionLabel
            leftPadding: Tokens.s4
            rightPadding: Tokens.s4
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            implicitHeight: Math.max(Tokens.minTouch, labelText.implicitHeight + Tokens.s4)

            Accessible.role: Accessible.MenuItem
            Accessible.name: menuItem.actionLabel

            HoverHandler { cursorShape: Qt.ArrowCursor }

            background: Rectangle {
                radius: Tokens.radiusChip
                color: !menuItem.highlighted
                       ? "transparent"
                       : Theme.highContrast
                         ? Theme.primaryFill
                         : menuItem.isDestructive
                           ? Theme.errorFill
                           : Theme.primaryHover
            }

            contentItem: Text {
                id: labelText
                text: menuItem.actionLabel
                font.pixelSize: Tokens.textDetail
                color: Theme.highContrast
                       ? (menuItem.highlighted ? Theme.onPrimaryFill : Theme.onSurface)
                       : menuItem.isDestructive
                         ? Theme.error
                         : Theme.onSurface
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }

            onTriggered: root.actionTriggered(menuItem.actionId)
        }
    }

    Component {
        id: menuComponent

        Menu {
            id: menu
            objectName: "dishContextMenuPopup"

            padding: Tokens.s2
            topPadding: Tokens.s2
            bottomPadding: Tokens.s2
            leftPadding: Tokens.s2
            rightPadding: Tokens.s2
            margins: Tokens.s4

            readonly property real maxMenuWidth: Overlay.overlay && Overlay.overlay.width > 0
                ? Math.max(Tokens.menuMinWidth, Overlay.overlay.width - Tokens.s8)
                : Tokens.sheetMaxWidth

            Component.onCompleted: {
                const list = root._activeItems || [];
                const itemParent = menu.contentItem ? menu.contentItem : root;
                for (let i = 0; i < list.length; ++i) {
                    const entry = list[i];
                    if (i > 0 && Number(entry.group || 0) !== Number(list[i - 1].group || 0)) {
                        const sep = menuSeparatorComponent.createObject(itemParent) as MenuSeparator;
                        if (sep)
                            menu.addItem(sep);
                    }
                    const item = menuItemComponent.createObject(itemParent, {
                        actionId: String(entry.id || ""),
                        actionLabel: String(entry.label || ""),
                        isDestructive: Boolean(entry.destructive)
                    }) as MenuItem;
                    if (item)
                        menu.addItem(item);
                }
                const targetAnchor = root._anchorItem ? root._anchorItem : root.parent;
                if (targetAnchor)
                    menu.popup(targetAnchor, root._popupX, root._popupY);
                else
                    menu.popup(root._popupX, root._popupY);
            }

            onClosed: {
                root._openRequested = false;
                root._activeItems = [];
                root._anchorItem = null;
            }

            TextMetrics {
                id: widestLabelMetrics
                font.family: Tokens.sansFamily
                font.pixelSize: Tokens.textDetail
                text: {
                    let longest = "";
                    const list = root._activeItems || [];
                    for (let i = 0; i < list.length; ++i) {
                        const candidate = String(list[i].label || "");
                        if (candidate.length > longest.length)
                            longest = candidate;
                    }
                    return longest;
                }
            }

            background: Rectangle {
                implicitWidth: Math.min(
                    Math.max(Tokens.menuMinWidth,
                             Math.ceil(widestLabelMetrics.advanceWidth) + Tokens.s10
                             + menu.leftPadding + menu.rightPadding),
                    menu.maxMenuWidth)
                color: Theme.surfaceFloating
                border.width: Theme.highContrast ? 2 : 1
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
    }
}
