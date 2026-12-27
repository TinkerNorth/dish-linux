// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// AppLibrarySheet — D-99 All Apps library modal for a PC (Satellite or
// Moonlight / Sunshine / Apollo). Displays offline box art via image://dishart/
// with clean fallback glyphs, instant search filter, and 1-tap launch.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "kit" as Kit
import Dish.Chrome

Kit.ContentDialog {
    id: sheet

    property string connectionId: ""
    property string pcName: ""
    property bool isMoonlight: false
    property string searchQuery: ""
    property var allApps: []

    readonly property var filteredApps: {
        const q = sheet.searchQuery.trim().toLowerCase();
        const src = sheet.allApps || [];
        if (q.length === 0)
            return src;
        const out = [];
        for (let i = 0; i < src.length; ++i) {
            const name = String(src[i].name || "").toLowerCase();
            if (name.indexOf(q) >= 0)
                out.push(src[i]);
        }
        return out;
    }

    eyebrow: sheet.pcName.length > 0 ? sheet.pcName : qsTr("Apps")
    heading: qsTr("All apps")
    rejectText: qsTr("Close")
    acceptText: ""
    acceptEnabled: false

    function openFor(connId, name, moonlight) {
        sheet.connectionId = String(connId || "");
        sheet.pcName = String(name || "");
        sheet.isMoonlight = Boolean(moonlight);
        sheet.searchQuery = "";
        sheet.allApps = App.allAppsFor(sheet.connectionId);
        sheet.open();
        if (sheet.connectionId.length > 0)
            App.refreshAppLibrary(sheet.connectionId);
    }

    function launchApp(appItem) {
        if (!appItem || sheet.connectionId.length === 0)
            return;
        const id = String(appItem.appId || "");
        const title = String(appItem.name || "");
        sheet.close();
        if (sheet.isMoonlight)
            App.playMoonlightApp(sheet.connectionId, id, title);
        else
            App.playScreenApp(sheet.connectionId, id);
    }

    Connections {
        target: App
        enabled: sheet.visible
        function onScreenStateChanged() {
            sheet.allApps = App.allAppsFor(sheet.connectionId);
        }
        function onMoonlightChanged() {
            if (sheet.isMoonlight)
                sheet.allApps = App.allAppsFor(sheet.connectionId);
        }
    }

    body: [
        Kit.KitTextField {
            id: searchField
            Layout.fillWidth: true
            placeholderText: qsTr("Filter apps…")
            Accessible.name: qsTr("Filter apps")
            text: sheet.searchQuery
            onTextChanged: sheet.searchQuery = text
        },

        Label {
            visible: sheet.filteredApps.length === 0
            Layout.fillWidth: true
            text: sheet.allApps.length === 0
                  ? qsTr("No apps reported by this PC yet.")
                  : qsTr("No apps match \"%1\".").arg(sheet.searchQuery.trim())
            color: Theme.muted
            font.pixelSize: Tokens.textDetail
            wrapMode: Text.WordWrap
        },

        Flickable {
            visible: sheet.filteredApps.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(appGrid.implicitHeight, Tokens.cardWidth)
            clip: true
            contentWidth: width
            contentHeight: appGrid.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            GridLayout {
                id: appGrid
                width: parent.width
                columns: width >= Tokens.cardWidth ? 2 : 1
                columnSpacing: Tokens.s3
                rowSpacing: Tokens.s3

                Repeater {
                    model: sheet.filteredApps
                    delegate: AbstractButton {
                        id: appBtn
                        required property var modelData
                        readonly property string artUrl: String(appBtn.modelData.artUrl || "")
                        readonly property string appName: String(appBtn.modelData.name || "")
                        readonly property bool isRunning: Boolean(appBtn.modelData.running)

                        Layout.fillWidth: true
                        implicitHeight: Math.max(Tokens.hitRow, rowContent.implicitHeight + Tokens.s4)
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus

                        Accessible.role: Accessible.Button
                        Accessible.name: appBtn.appName

                        onClicked: sheet.launchApp(appBtn.modelData)

                        background: Rectangle {
                            radius: Tokens.radiusButton
                            color: appBtn.hovered ? Theme.hoverWash : Theme.surfaceDim
                            border.width: appBtn.visualFocus ? 2 : 1
                            border.color: appBtn.visualFocus ? Theme.focusRing
                                        : appBtn.isRunning ? Theme.primary
                                        : Theme.outline
                        }

                        contentItem: RowLayout {
                            id: rowContent
                            spacing: Tokens.s3

                            Rectangle {
                                Layout.preferredWidth: Tokens.glyphXl
                                Layout.preferredHeight: Tokens.glyphXl
                                radius: Tokens.radiusChip
                                color: Theme.surface
                                clip: true

                                Image {
                                    id: artImage
                                    anchors.fill: parent
                                    source: appBtn.artUrl
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    cache: true
                                    visible: status === Image.Ready
                                }

                                Kit.BrandGlyph {
                                    anchors.centerIn: parent
                                    width: Tokens.glyphMd
                                    height: Tokens.glyphMd
                                    glyph: String(appBtn.modelData.glyph || "app")
                                    visible: artImage.status !== Image.Ready
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: Tokens.s1

                                Label {
                                    Layout.fillWidth: true
                                    text: appBtn.appName
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: appBtn.isRunning
                                    text: qsTr("Running")
                                    color: Theme.success
                                    font.pixelSize: Tokens.textDetail
                                }
                            }
                        }
                    }
                }
            }
        }
    ]
}
