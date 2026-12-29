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

    ListModel { id: entriesModel }
    property int disconnectedCount: 0

    signal openPc(string connectionId, string label)
    signal openPowerSettings()

    function refresh() {
        const raw = App.connections.liveSessionEntries();
        const want = {};
        let disconnected = 0;
        const rows = [];
        for (let i = 0; i < raw.length; ++i) {
            const e = raw[i];
            const id = String(e.connectionId || "");
            if (id.length === 0)
                continue;
            want[id] = true;
            const kind = String(e.kind || "");
            const live = e.live === true;
            const linkState = String(e.linkState || "");
            if (kind === "satellite" && !live && linkState !== "connecting")
                disconnected += 1;
            rows.push({
                connectionId: id,
                kind: kind,
                label: String(e.label || ""),
                linkState: linkState,
                live: live,
                latencyText: String(e.latencyText || ""),
                sessionFailure: String(e.sessionFailure || ""),
                yourSlots: Number(e.yourSlots || 0)
            });
        }
        for (let i = entriesModel.count - 1; i >= 0; --i) {
            if (!want[entriesModel.get(i).connectionId])
                entriesModel.remove(i);
        }
        for (let i = 0; i < rows.length; ++i) {
            const r = rows[i];
            let idx = -1;
            for (let j = 0; j < entriesModel.count; ++j) {
                if (entriesModel.get(j).connectionId === r.connectionId) {
                    idx = j;
                    break;
                }
            }
            if (idx < 0) {
                entriesModel.insert(i, r);
                continue;
            }
            if (idx !== i)
                entriesModel.move(idx, i, 1);
            const cur = entriesModel.get(i);
            for (const k in r) {
                if (cur[k] !== r[k])
                    entriesModel.setProperty(i, k, r[k]);
            }
        }
        if (popover.disconnectedCount !== disconnected)
            popover.disconnectedCount = disconnected;
    }

    function stateWord(sessionFailure, linkState, live, latencyText) {
        if (sessionFailure === "busy")
            return qsTr("PC is busy");
        if (sessionFailure === "identityChanged")
            return qsTr("Host identity changed");
        if (sessionFailure === "authRejected")
            return qsTr("Pairing required");
        if (sessionFailure === "versionMismatch")
            return qsTr("Update needed");
        if (linkState === "connecting")
            return qsTr("Connecting");
        if (linkState === "unstable")
            return qsTr("Unstable");
        if (linkState === "stale" || sessionFailure === "unreachable")
            return qsTr("Disconnected");
        if (live)
            return latencyText.length > 0
                   ? qsTr("Connected · %1").arg(latencyText)
                   : qsTr("Connected");
        return qsTr("Offline");
    }

    function dotTone(sessionFailure, linkState, live) {
        if (sessionFailure.length > 0)
            return sessionFailure === "busy" ? "warning" : "error";
        if (linkState === "stale")
            return "error";
        if (linkState === "connecting")
            return "primary";
        if (linkState === "unstable")
            return "warning";
        return live ? "success" : "muted";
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
    }
    Connections {
        target: App.connections
        function onMoonlightChanged() {
            if (popover.opened)
                popover.refresh();
        }
    }
    Connections {
        target: App.diagnostics
        function onDiagnosticsHostsChanged() {
            if (popover.opened)
                popover.refresh();
        }
    }

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.surface
        border.width: 1
        border.color: Theme.highContrast ? Theme.outlineStrong : Theme.outline
        layer.enabled: popover.opened && !Theme.highContrast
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
                onClicked: App.connections.reconnectAllDisconnected()
            }
        }

        Label {
            visible: entriesModel.count === 0
            Layout.fillWidth: true
            text: qsTr("No active PC sessions.")
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        }

        ScrollView {
            id: entriesScroll
            visible: entriesModel.count > 0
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
                    model: entriesModel
                    delegate: Rectangle {
                        id: row
                        required property string connectionId
                        required property string kind
                        required property string label
                        required property string linkState
                        required property bool live
                        required property string latencyText
                        required property string sessionFailure
                        required property int yourSlots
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

                                Kit.StatusMark {
                                    token: popover.dotTone(row.sessionFailure, row.linkState,
                                                           row.live)
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    spacing: Tokens.s1

                                    Label {
                                        Layout.fillWidth: true
                                        text: row.label
                                        color: Theme.onSurface
                                        font.pixelSize: Tokens.textBase
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: {
                                            const st = popover.stateWord(row.sessionFailure,
                                                                         row.linkState,
                                                                         row.live,
                                                                         row.latencyText);
                                            return row.yourSlots > 0
                                                   ? qsTr("%1 · %n controller(s)", "", row.yourSlots).arg(st)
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
                                    visible: row.kind === "satellite" && !row.live
                                             && row.linkState !== "connecting"
                                    size: Kit.DishButton.Small
                                    Accessible.description: row.label
                                    text: qsTr("Reconnect")
                                    onClicked: App.connections.reconnectConnection(row.connectionId)
                                }

                                Kit.OutlineButton {
                                    visible: row.linkState === "connecting"
                                    size: Kit.DishButton.Small
                                    Accessible.description: row.label
                                    text: qsTr("Cancel")
                                    onClicked: App.connections.disconnectConnection(row.connectionId)
                                }

                                Kit.OutlineButton {
                                    visible: row.live
                                    size: Kit.DishButton.Small
                                    Accessible.description: row.label
                                    text: qsTr("Disconnect")
                                    onClicked: App.connections.disconnectConnection(row.connectionId)
                                }

                                Kit.OutlineButton {
                                    size: Kit.DishButton.Small
                                    Accessible.description: row.label
                                    text: qsTr("Open")
                                    onClicked: {
                                        popover.close();
                                        popover.openPc(row.connectionId, row.label);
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
                text: App.settings.keepAwakeLid
                      ? qsTr("Kept awake, even with the lid closed")
                      : App.settings.keepAwakeReach === "display"
                        ? qsTr("Display and computer kept awake")
                        : App.settings.keepAwakeReach === "system"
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
