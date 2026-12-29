// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Open-source licenses detail sub-page, pushed from Settings ▸ About. Rows come
// from App.settings.licenses() (the bundled manifest); links route through
// App.openExternalUrl so a failure raises the shared toast.

// Bound: the license-row delegate references the outer `licensesPage` id.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: licensesPage
    title: qsTr("Open source licenses")
    scrollable: false

    readonly property string headerTitle: qsTr("Open source licenses")
    readonly property string headerSub: qsTr("Acknowledgements for the libraries Dish is built on.")

    // Read once: the manifest is a static resource, so there is nothing to notify on.
    readonly property var entries: App.settings.licenses()

    // `·` is the app's one separator outside the contract's "<ip> • UDP <port>".
    function metaLine(entry) {
        let parts = [];
        if (entry.version && entry.version.length > 0) { parts.push(entry.version); }
        if (entry.license && entry.license.length > 0) { parts.push(entry.license); }
        if (entry.url && entry.url.length > 0) { parts.push(entry.url); }
        return parts.join(" · ");
    }

    function openUrl(url) {
        if (url && url.length > 0) {
            App.openExternalUrl(url);
        }
    }

    Item {
        width: Math.min(Tokens.contentMaxReading, parent ? parent.width : 0)
        height: parent ? parent.height : 0

        // Every list carries an empty state, even one that is never empty in practice.
        Kit.EmptyState {
            visible: licensesPage.entries.length === 0
            width: parent.width
            glyph: "dish-off"
            title: qsTr("No license manifest")
            body: qsTr("The bundled acknowledgements could not be read from this build.")
        }

        ListView {
            id: licenseList
            visible: licensesPage.entries.length > 0
            anchors.fill: parent
            clip: true
            spacing: Tokens.s5
            boundsBehavior: Flickable.StopAtBounds
            model: licensesPage.entries

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
            }

            delegate: Kit.RowButton {
                id: licenseRow
                required property var modelData

                width: licenseList.width
                title: licenseRow.modelData.name
                subtitle: licensesPage.metaLine(licenseRow.modelData)
                onClicked: licensesPage.openUrl(licenseRow.modelData.url)
            }

            footer: Component {
                Item {
                    width: licenseList.width
                    height: footerLabel.implicitHeight + Tokens.s8

                    Label {
                        id: footerLabel
                        width: parent.width
                        anchors.bottom: parent.bottom
                        text: qsTr("Dish %1 · TinkerNorth · LGPL-3.0").arg(App.appVersion)
                        color: Theme.muted
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }
}
