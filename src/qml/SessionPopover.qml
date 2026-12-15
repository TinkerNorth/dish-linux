// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Multi-PC session popover (S0-S9, D-69, D-75): lists live and reconnecting PCs
// worst-first, offers grouped reconnect when >= 2 PCs are down, and links to
// PcDetailPage and Settings > Power and screen.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Popup {
    id: popover

    property var entries: []
    readonly property int disconnectedCount: {
        let count = 0;
        for (let i = 0; i < popover.entries.length; ++i) {
            const e = popover.entries[i];
            if (e.kind === "satellite" && !e.live && e.linkState !== "connecting")
                count += 1;
        }
        return count;
    }

    signal openPc(string connectionId, string label)
    signal openPowerSettings()

    function refresh() {
        popover.entries = App.liveSessionEntries();
    }

    function stateWord(entry) {
        if (entry.sessionFailure === "busy")
            return qsTr("PC is busy");
        if (entry.sessionFailure === "identityChanged")
            return qsTr("Host identity changed");
        if (entry.sessionFailure === "authRejected")
            return qsTr("Pairing required");
        if (entry.sessionFailure === "versionMismatch")
            return qsTr("Update needed");
        if (entry.linkState === "connecting")
            return qsTr("Connecting");
        if (entry.linkState === "unstable")
            return qsTr("Unstable");
        if (entry.linkState === "stale" || entry.sessionFailure === "unreachable")
            return qsTr("Disconnected");
        if (entry.live)
            return entry.latencyText && entry.latencyText.length > 0
                   ? qsTr("Connected · %1").arg(entry.latencyText)
                   : qsTr("Connected");
        return qsTr("Offline");
    }

    function dotTone(entry) {
        if (entry.sessionFailure && entry.sessionFailure.length > 0)
            return entry.sessionFailure === "busy" ? "warning" : "error";
        if (entry.linkState === "stale")
            return "error";
        if (entry.linkState === "unstable" || entry.linkState === "connecting")
            return "warning";
        return entry.live ? "success" : "muted";
    }

    readonly property real maxPopoverWidth:
        Overlay.overlay
        ? Math.max(240, Math.min(Tokens.sheetMaxWidth, Overlay.overlay.width - 2 * Tokens.s4))
        : Tokens.sheetMaxWidth
    readonly property real maxPopoverHeight:
        Overlay.overlay && Overlay.overlay.height > 64 ? Overlay.overlay.height - 64 : 0
    readonly property bool compactRows: popover.width < 360 || Tokens.textScale >= 1.5

    width: Math.min(Tokens.cardWidth, popover.maxPopoverWidth)
    implicitHeight: popover.maxPopoverHeight > 0
                    ? Math.min(popoverCol.implicitHeight + popover.topPadding + popover.bottomPadding,
                               popover.maxPopoverHeight)
                    : popoverCol.implicitHeight + popover.topPadding + popover.bottomPadding
    margins: Tokens.s4
    padding: Tokens.s7
    modal: false
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onOpened: popover.refresh()

    Connections {
        target: App
        function onStateChanged() {
            if (popover.opened)
                popover.refresh();
        }
        function onMoonlightChanged() {
            if (popover.opened)
                popover.refresh();
        }
    }

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.surface
        border.width: 1
        border.color: Theme.highContrast ? Theme.outlineStrong : Theme.outline
        layer.enabled: true
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Math.min(1.0, Math.max(0.0, Theme.shadowOverlayBlur / 32.0))
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }
    }

    contentItem: ColumnLayout {
        id: popoverCol
        spacing: Tokens.s4

        GridLayout {
            Layout.fillWidth: true
            columns: popover.compactRows ? 1 : 2
            columnSpacing: Tokens.s4
            rowSpacing: Tokens.s3

            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: qsTr("Active sessions")
                color: Theme.onSurface
                font.pixelSize: Tokens.textHeading
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            Kit.OutlineButton {
                visible: popover.disconnectedCount >= 2
                size: Kit.DishButton.Small
                text: qsTr("Reconnect %n PC(s)", "", popover.disconnectedCount)
                onClicked: App.reconnectAllDisconnected()
            }
        }

        Label {
            visible: popover.entries.length === 0
            Layout.fillWidth: true
            text: qsTr("No active PC sessions.")
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        }

        ScrollView {
            id: entriesScroll
            visible: popover.entries.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: entriesCol.implicitHeight
            Layout.maximumHeight: entriesCol.implicitHeight
            contentWidth: availableWidth
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
                id: entriesCol
                width: entriesScroll.availableWidth
                spacing: Tokens.s3

                Repeater {
                    model: popover.entries
                    delegate: Rectangle {
                        id: row
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: rowLayout.implicitHeight + Tokens.s6
                        radius: Tokens.radiusButton
                        color: Theme.surfaceDim
                        border.width: 1
                        border.color: Theme.outlineSubtle

                        ColumnLayout {
                            id: rowLayout
                            anchors.fill: parent
                            anchors.margins: Tokens.s3
                            spacing: Tokens.s3

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s4

                                Kit.StatusDot {
                                    token: popover.dotTone(row.modelData)
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    spacing: Tokens.s1

                                    Label {
                                        Layout.fillWidth: true
                                        text: row.modelData.label
                                        color: Theme.onSurface
                                        font.pixelSize: Tokens.textBase
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: {
                                            const st = popover.stateWord(row.modelData);
                                            const yours = row.modelData.yourSlots || 0;
                                            return yours > 0
                                                   ? qsTr("%1 · %n controller(s)", "", yours).arg(st)
                                                   : st;
                                        }
                                        color: Theme.muted
                                        font.pixelSize: Tokens.textDetail
                                        wrapMode: Text.WordWrap
                                    }
                                }
                            }

                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s3

                                Kit.OutlineButton {
                                    visible: row.modelData.kind === "satellite" && !row.modelData.live
                                             && row.modelData.linkState !== "connecting"
                                    size: Kit.DishButton.Small
                                    text: qsTr("Reconnect")
                                    onClicked: App.reconnectConnection(row.modelData.connectionId)
                                }

                                Kit.OutlineButton {
                                    visible: row.modelData.linkState === "connecting"
                                    size: Kit.DishButton.Small
                                    text: qsTr("Cancel")
                                    onClicked: App.disconnectConnection(row.modelData.connectionId)
                                }

                                Kit.OutlineButton {
                                    visible: row.modelData.kind === "satellite" && row.modelData.live
                                    size: Kit.DishButton.Small
                                    text: qsTr("Disconnect")
                                    onClicked: App.disconnectConnection(row.modelData.connectionId)
                                }

                                Kit.OutlineButton {
                                    size: Kit.DishButton.Small
                                    text: qsTr("Open")
                                    onClicked: {
                                        popover.close();
                                        popover.openPc(row.modelData.connectionId, row.modelData.label);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Theme.outlineSubtle
        }

        GridLayout {
            Layout.fillWidth: true
            columns: popover.compactRows ? 1 : 2
            columnSpacing: Tokens.s4
            rowSpacing: Tokens.s3

            Label {
                Layout.fillWidth: true
                text: App.keepAwakeLid
                      ? qsTr("Kept awake, even with the lid closed")
                      : App.keepAwakeReach === "display"
                        ? qsTr("Display and computer kept awake")
                        : App.keepAwakeReach === "system"
                          ? qsTr("Computer kept awake")
                          : qsTr("Keep-awake is off")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
            }

            Kit.OutlineButton {
                size: Kit.DishButton.Small
                text: qsTr("Power settings")
                onClicked: {
                    popover.close();
                    popover.openPowerSettings();
                }
            }
        }
    }
}
