// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The base every nav destination extends. Transparent, so the window body
// shows through the content area and only the pages' own Cards are surfaces.

// Dish.Chrome is imported UNDER A NAMESPACE on purpose: the module exports its
// own `Page` (this file), so an unqualified import would make the root `Page`
// resolve to this component and qmllint would report an inheritance cycle.
import QtQuick
import QtQuick.Controls
import Dish.Chrome as Chrome

Page {
    id: page

    default property alias content: body.data

    // false -> the page owns its own layout and pins its own regions (the
    // wizard: banner and footer outside a scrolling body).
    property bool scrollable: true

    background: null

    padding: Chrome.Tokens.pagePadding

    // The one page-level scroller: the rail and breadcrumb stay fixed, only
    // this pane scrolls. contentWidth = availableWidth pins the width so only
    // the vertical axis ever moves.
    contentItem: ScrollView {
        id: scroller
        contentWidth: availableWidth
        clip: true
        ScrollBar.vertical.policy: page.scrollable ? ScrollBar.AsNeeded
                                                   : ScrollBar.AlwaysOff

        Flickable {
            id: view
            contentWidth: width
            contentHeight: page.scrollable ? body.implicitHeight : height
            boundsBehavior: Flickable.StopAtBounds
            boundsMovement: Flickable.StopAtBounds
            flickableDirection: Flickable.VerticalFlick
            flickDeceleration: 2400
            maximumFlickVelocity: 4000
            pixelAligned: true
            interactive: page.scrollable

            onDraggingChanged: {
                if (view.dragging && wheelAnim.running)
                    wheelAnim.stop();
            }

            Connections {
                target: scroller.ScrollBar.vertical
                function onActiveChanged() {
                    if (scroller.ScrollBar.vertical.active && wheelAnim.running)
                        wheelAnim.stop();
                }
            }

            NumberAnimation {
                id: wheelAnim
                target: view
                property: "contentY"
                duration: Chrome.Tokens.reducedMotion ? 0 : Chrome.Tokens.durFast
                easing.type: Easing.OutCubic
            }

            function nestedScrollableTakesWheel(posX, posY, deltaY) {
                const kContentY = "contentY";
                const kContentHeight = "contentHeight";
                const kInteractive = "interactive";
                let cur = body;
                let mapped = view.mapToItem(body, posX, posY);
                while (cur) {
                    if (cur !== view && cur !== body && cur.visible && cur.enabled) {
                        const contentY = cur[kContentY];
                        const contentHeight = cur[kContentHeight];
                        const interactive = cur[kInteractive];
                        if (contentY !== undefined && contentHeight !== undefined
                                && cur.height !== undefined && interactive !== false
                                && contentHeight > cur.height + 1) {
                            const atTop = contentY <= 0.5 && deltaY > 0;
                            const atBottom = contentY >= contentHeight - cur.height - 0.5
                                             && deltaY < 0;
                            if (!atTop && !atBottom)
                                return true;
                        }
                    }
                    const next = cur.childAt(mapped.x, mapped.y);
                    if (!next || next === cur)
                        break;
                    mapped = cur.mapToItem(next, mapped.x, mapped.y);
                    cur = next;
                }
                return false;
            }

            // Smooth wheel interpolation + 1:1 trackpad pixel scrolling under
            // Qt Quick Controls Basic (which otherwise jumps coarsely per wheel detent).
            WheelHandler {
                id: wheelHandler
                enabled: page.scrollable && view.contentHeight > view.height
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                property real targetY: 0
                onWheel: function(event) {
                    const maxY = Math.max(0, view.contentHeight - view.height);
                    const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y;
                    if (maxY <= 0 || dy === 0 || view.nestedScrollableTakesWheel(event.x, event.y, dy)) {
                        event.accepted = false;
                        return;
                    }
                    if (event.pixelDelta.y !== 0) {
                        wheelAnim.stop();
                        view.cancelFlick();
                        const nextPixelY = Math.max(0, Math.min(maxY, view.contentY - event.pixelDelta.y));
                        view.contentY = nextPixelY;
                        wheelHandler.targetY = nextPixelY;
                        event.accepted = true;
                        return;
                    }
                    if (event.angleDelta.y !== 0) {
                        const baseY = wheelAnim.running ? wheelHandler.targetY : view.contentY;
                        const step = (event.angleDelta.y / 120.0) * Math.round(72 * Chrome.Tokens.textScale);
                        const nextWheelY = Math.max(0, Math.min(maxY, baseY - step));
                        wheelHandler.targetY = nextWheelY;
                        if (Chrome.Tokens.reducedMotion) {
                            wheelAnim.stop();
                            view.contentY = nextWheelY;
                        } else {
                            wheelAnim.stop();
                            wheelAnim.from = view.contentY;
                            wheelAnim.to = nextWheelY;
                            wheelAnim.start();
                        }
                        event.accepted = true;
                        return;
                    }
                    event.accepted = false;
                }
            }

            Column {
                id: body
                width: view.width
                // Pinned to the viewport when not scrollable, so a child can bind
                // its own height to `parent.height` and own the whole page.
                height: page.scrollable ? implicitHeight : view.height
                spacing: page.scrollable ? Chrome.Tokens.s8 : 0
            }
        }
    }
}
