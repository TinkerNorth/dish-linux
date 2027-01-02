// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlaySideDrawer — in-scene modal dark-cinema drawer built on Qt Quick Controls
// Popup (modal, dim, focus, Popup.NoAutoClose) so PlayOverlayStack stays the
// sole owner of Z-order and opener focus return while Qt supplies native modal
// focus scoping, dimming scrim, and event blocking.
//
// Deliberately omits Qt 6.8's `popupType: Popup.Item` so Qt 6.7 parses cleanly.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import Dish.Chrome

Popup {
    id: drawer

    property bool drawerOpen: false
    property bool dockBottom: false
    property int preferredWidth: Tokens.desktopInspectorWidth
    property int preferredBottomHeight: 0
    property string panelObjectName: ""
    property Item initialFocusItem: null
    default property alias bodyData: bodyContainer.data

    signal closeRequested(string trigger)

    modal: true
    dim: true
    focus: true
    closePolicy: Popup.NoAutoClose
    padding: Tokens.s0

    readonly property real hostWidth: drawer.parent && drawer.parent.width > 0
        ? drawer.parent.width
        : (Overlay.overlay && Overlay.overlay.width > 0 ? Overlay.overlay.width : 1100)
    readonly property real hostHeight: drawer.parent && drawer.parent.height > 0
        ? drawer.parent.height
        : (Overlay.overlay && Overlay.overlay.height > 0 ? Overlay.overlay.height : 760)

    width: drawer.dockBottom
           ? Math.min(Tokens.floatingBarMaxWidth,
                      Math.max(Tokens.cardMinWidth, drawer.hostWidth - Tokens.s8))
           : Math.min(drawer.preferredWidth,
                      Math.max(Tokens.cardMinWidth, drawer.hostWidth - Tokens.s8))
    height: drawer.dockBottom
            ? (drawer.preferredBottomHeight > 0
               ? drawer.preferredBottomHeight
               : Math.max(Tokens.minTouch * 4 + Tokens.s8, bodyContainer.implicitHeight))
            : drawer.hostHeight
    x: drawer.dockBottom
       ? Math.round((drawer.hostWidth - drawer.width) / 2)
       : Math.max(0, drawer.hostWidth - drawer.width)
    y: drawer.dockBottom
       ? Math.max(Tokens.s4, drawer.hostHeight - drawer.height - Tokens.s6)
       : 0

    onDrawerOpenChanged: {
        if (drawer.drawerOpen) {
            if (!drawer.opened)
                drawer.open();
        } else if (drawer.visible) {
            drawer.close();
        }
    }

    Component.onCompleted: {
        if (drawer.drawerOpen && !drawer.opened)
            drawer.open();
    }

    onOpened: {
        if (drawer.initialFocusItem)
            drawer.initialFocusItem.forceActiveFocus(Qt.PopupFocusReason);
        else
            bodyContainer.forceActiveFocus(Qt.PopupFocusReason);
    }

    // Use released (not pressed) so a click on the modal scrim completes its
    // press/release cycle on the scrim rather than letting the release land
    // underneath on the Play surface.
    Overlay.onReleased: {
        if (drawer.visible)
            drawer.closeRequested("scrim");
    }

    Overlay.modal: Rectangle {
        objectName: "playSubDrawerScrim"
        color: Theme.playOverlayScrim
    }

    background: Rectangle {
        objectName: drawer.panelObjectName
        radius: drawer.dockBottom ? Tokens.radiusFloating : 0
        color: Theme.playPillSurface
        border.width: Theme.highContrast ? 2 : 1
        border.color: Theme.playPillBorder
    }

    contentItem: FocusScope {
        id: bodyContainer
        focus: true
        Keys.onEscapePressed: function (event) {
            event.accepted = true;
            drawer.closeRequested("escape");
        }
    }
}
