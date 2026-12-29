// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Settings destination — Dish 1.0 canonical 9-section order (D-4, D-72, D-79):
//   1. This device          2. Appearance          3. Forwarded features (4 global switches)
//   4. Power and screen     5. Platform and input  6. Updates and controller database
//   7. Setup and help       8. Diagnostics and support   9. About and Support Dish (LAST)

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: settingsPage
    title: qsTr("Settings")

    readonly property string headerTitle: qsTr("Settings")
    readonly property var shellView: StackView.view
    readonly property var shellApi: settingsPage.shellView ? settingsPage.shellView.shellApi : null

    Component.onCompleted: App.setup.refreshUdevRuleState()

    readonly property bool twoColumn:
        settingsPage.availableWidth >= Math.round(Tokens.windowDefaultWidth * Tokens.textScale)
    readonly property bool compactRows:
        settingsPage.availableWidth < Tokens.windowMedium || Tokens.textScale >= 1.5

    function pushDetail(file, title) {
        if (!settingsPage.shellView)
            return;
        if (settingsPage.shellApi)
            settingsPage.shellApi.pushDetail(Qt.resolvedUrl(file), title);
        else
            settingsPage.shellView.push(Qt.resolvedUrl(file));
    }

    GridLayout {
        width: Math.min(parent ? parent.width : 0,
                        settingsPage.twoColumn ? Tokens.contentMaxGrid : Tokens.contentMaxReading)
        columns: settingsPage.twoColumn ? 2 : 1
        columnSpacing: Tokens.sectionGap
        rowSpacing: Tokens.sectionGap

        // Left column (1-column order: 1..4 + Streaming)
        SettingsDeviceAndStreamingColumn {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop
            compactRows: settingsPage.compactRows
        }

        // Right column (1-column order: 5..9, Support Dish strictly LAST)
        SettingsSystemColumn {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop
            compactRows: settingsPage.compactRows
            shellApi: settingsPage.shellApi
            onPushDetailRequested: function (file, title) { settingsPage.pushDetail(file, title); }
        }
    }
}
