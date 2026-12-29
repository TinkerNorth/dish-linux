// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Rectangle {
    id: rail

    required property var destinations
    required property int currentIndex
    required property bool handheldMode
    required property bool autoCollapsed
    required property bool collapsed
    required property bool updateBadgeVisible

    readonly property bool railFocused: railToggle.activeFocus || railHome.activeFocus
                                        || railControllers.activeFocus
                                        || railConnections.activeFocus || railAdd.activeFocus
                                        || railSettings.activeFocus

    signal destinationRequested(int index)
    signal addControllerRequested()

    function firstFocusTarget() {
        return railToggle.enabled ? railToggle : railHome;
    }

    visible: !rail.handheldMode
    Layout.fillHeight: true
    Layout.preferredWidth: rail.handheldMode ? 0
                         : (rail.collapsed ? Tokens.railCompact : Tokens.railExpanded)
    color: Theme.surface
    clip: true

    Behavior on Layout.preferredWidth {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Rectangle {
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: Theme.outline
    }

    component RailItem: ItemDelegate {
        id: railItem
        required property int destIndex
        readonly property var dest: rail.destinations[destIndex]
        readonly property bool active: destIndex === rail.currentIndex

        implicitHeight: Math.max(Tokens.navItemHeight, Tokens.cardControlHeight)
        padding: Tokens.s0
        focusPolicy: Qt.StrongFocus

        Accessible.role: Accessible.Button
        Accessible.name: railItem.dest.label

        onClicked: rail.destinationRequested(railItem.destIndex)

        Kit.DishToolTip {
            id: railTip
            visible: (railItem.hovered || railItem.visualFocus) && rail.collapsed
            delay: 500
            text: railItem.dest.label
            x: railItem.width + Tokens.s3
            y: (railItem.height - railTip.implicitHeight) / 2
        }

        background: Rectangle {
            radius: Tokens.radiusChip
            color: railItem.active ? Theme.primaryFill
                 : railItem.hovered ? Theme.primaryHover
                 : "transparent"
            border.width: railItem.visualFocus ? 1 : 0
            border.color: Theme.primary

            Rectangle {
                visible: railItem.active
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: 3
                height: Tokens.glyphSm
                radius: Tokens.radiusBar
                color: Theme.primary
            }

            Rectangle {
                visible: railItem.visualFocus
                anchors.fill: parent
                anchors.margins: -Tokens.s1
                radius: Tokens.radiusChip + Tokens.s1
                color: "transparent"
                border.width: 2
                border.color: Theme.focusRing
            }
        }

        contentItem: Item {
            Kit.BrandGlyph {
                glyph: railItem.dest.glyph
                width: Tokens.glyphSm
                height: Tokens.glyphSm
                anchors.verticalCenter: parent.verticalCenter
                x: (Tokens.railCompact - Tokens.s4) / 2 - width / 2
            }
            Label {
                text: railItem.dest.label
                color: railItem.active ? Theme.onSurface : Theme.muted
                font.pixelSize: Tokens.textBase
                font.weight: railItem.active ? Font.DemiBold : Font.Normal
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.leftMargin: Tokens.railCompact - Tokens.s4
                anchors.right: parent.right
                anchors.rightMargin: Tokens.s3
                elide: Text.ElideRight
                opacity: rail.collapsed ? 0 : 1
                visible: opacity > 0
                Behavior on opacity {
                    NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                }
            }
            Rectangle {
                visible: railItem.destIndex === 3 && rail.updateBadgeVisible
                width: Tokens.s3
                height: Tokens.s3
                radius: width / 2
                color: App.updates.updateRequired ? Theme.warning : Theme.primary
                Accessible.ignored: true
                x: (Tokens.railCompact - Tokens.s4) / 2 + Tokens.glyphSm / 2 - width / 2
                y: (parent.height - Tokens.glyphSm) / 2 - height / 2
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.topMargin: Tokens.s2
        anchors.bottomMargin: Tokens.s4
        anchors.leftMargin: Tokens.s2
        anchors.rightMargin: Tokens.s2
        spacing: Tokens.s0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.s1
            Layout.rightMargin: Tokens.s1
            Layout.bottomMargin: Tokens.s2
            spacing: Tokens.s2

            Kit.AppMark {
                visible: !rail.collapsed
                Layout.preferredWidth: Tokens.glyphSm
                Layout.preferredHeight: Tokens.glyphSm
                Layout.leftMargin: (Tokens.railCompact - Tokens.s4) / 2 - Tokens.glyphSm / 2
            }
            Label {
                Layout.fillWidth: true
                visible: !rail.collapsed
                text: qsTranslate("AppShell", "Dish")
                color: Theme.onSurface
                font.pixelSize: Tokens.textSummary
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            AbstractButton {
                id: railToggle
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: Tokens.minTouch
                implicitHeight: Tokens.minTouch
                enabled: !rail.autoCollapsed
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus
                opacity: railToggle.enabled ? 1.0 : Tokens.disabledOpacity

                Accessible.role: Accessible.Button
                Accessible.name: rail.autoCollapsed
                                 ? qsTranslate("AppShell", "Navigation collapsed to fit window width")
                                 : rail.collapsed
                                   ? qsTranslate("AppShell", "Expand navigation")
                                   : qsTranslate("AppShell", "Collapse navigation")

                onClicked: App.setRailCollapsed(!App.railCollapsed)

                background: Rectangle {
                    radius: Tokens.radiusChip
                    color: railToggle.hovered && railToggle.enabled ? Theme.primaryHover : "transparent"
                    border.width: railToggle.visualFocus ? 1 : 0
                    border.color: Theme.primary

                    Rectangle {
                        visible: railToggle.visualFocus
                        anchors.fill: parent
                        anchors.margins: -Tokens.s1
                        radius: Tokens.radiusChip + Tokens.s1
                        color: "transparent"
                        border.width: 2
                        border.color: Theme.focusRing
                    }
                }
                contentItem: Item {
                    Kit.BrandGlyph {
                        glyph: "rail"
                        width: Tokens.glyphSm
                        height: Tokens.glyphSm
                        anchors.verticalCenter: parent.verticalCenter
                        x: rail.collapsed
                           ? (Tokens.railCompact - Tokens.s4) / 2 - width / 2 - Tokens.s1
                           : (parent.width - width) / 2
                    }
                }

                Kit.DishToolTip {
                    visible: railToggle.hovered || railToggle.visualFocus
                    delay: 500
                    text: railToggle.Accessible.name
                    y: railToggle.height + Tokens.s2
                }
            }
        }

        RailItem { id: railHome;        destIndex: 0; Layout.fillWidth: true; Layout.margins: Tokens.s1 }
        RailItem { id: railControllers; destIndex: 1; Layout.fillWidth: true; Layout.margins: Tokens.s1 }
        RailItem { id: railConnections; destIndex: 2; Layout.fillWidth: true; Layout.margins: Tokens.s1 }

        Item { Layout.fillHeight: true }

        AbstractButton {
            id: railAdd
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.s3
            Layout.rightMargin: Tokens.s3
            Layout.topMargin: Tokens.s1
            Layout.bottomMargin: Tokens.s4
            implicitHeight: Math.max(36, Tokens.cardControlHeight)
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus

            Accessible.role: Accessible.Button
            Accessible.name: qsTranslate("AppShell", "Add a controller")

            onClicked: rail.addControllerRequested()

            background: Rectangle {
                radius: Tokens.radiusButton
                color: railAdd.down ? Theme.accentWash24
                     : railAdd.hovered ? Theme.primaryPress
                     : Theme.primaryFill
                border.width: 1
                border.color: Theme.primary

                Rectangle {
                    visible: railAdd.visualFocus
                    anchors.fill: parent
                    anchors.margins: -Tokens.s1
                    radius: Tokens.radiusButton + Tokens.s1
                    color: "transparent"
                    border.width: 2
                    border.color: Theme.focusRing
                }
            }
            contentItem: Item {
                Text {
                    text: "+"
                    color: Theme.primary
                    font.pixelSize: Tokens.textHeading
                    anchors.verticalCenter: parent.verticalCenter
                    x: (Tokens.railCompact - Tokens.s6) / 2 - width / 2
                }
                Label {
                    text: qsTranslate("AppShell", "Add a controller")
                    color: Theme.primary
                    font.pixelSize: Tokens.textBase
                    font.weight: Font.DemiBold
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: Tokens.railCompact - Tokens.s6
                    anchors.right: parent.right
                    anchors.rightMargin: Tokens.s3
                    elide: Text.ElideRight
                    opacity: rail.collapsed ? 0 : 1
                    visible: opacity > 0
                    Behavior on opacity {
                        NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
                    }
                }
            }

            Kit.DishToolTip {
                id: railAddTip
                visible: (railAdd.hovered || railAdd.visualFocus) && rail.collapsed
                delay: 500
                text: qsTranslate("AppShell", "Add a controller")
                x: railAdd.width + Tokens.s3
                y: (railAdd.height - railAddTip.implicitHeight) / 2
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.s2
            Layout.rightMargin: Tokens.s2
            Layout.topMargin: Tokens.s2
            Layout.bottomMargin: Tokens.s2
            implicitHeight: 1
            color: Theme.outline
        }

        RailItem { id: railSettings; destIndex: 3; Layout.fillWidth: true; Layout.margins: Tokens.s1 }

        Label {
            text: qsTranslate("AppShell", "Dish %1").arg(App.appVersion)
            font.family: Tokens.monoFamily
            font.pixelSize: Tokens.textCaption
            color: Theme.muted
            elide: Text.ElideRight
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.s4
            Layout.rightMargin: Tokens.s3
            Layout.topMargin: Tokens.s3
            Layout.bottomMargin: Tokens.s1
            opacity: rail.collapsed ? 0 : 1
            visible: opacity > 0
            Behavior on opacity {
                NumberAnimation { duration: Tokens.reducedMotion ? 0 : Tokens.durFast }
            }
        }
    }
}
