// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Connections destination — unified inventory of Satellite and Moonlight
// PCs (D-18, D-66, D-68), discovered hosts on the LAN, and unified Add by
// address (`host[:port]` with IPv6 bracket guard).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: qsTr("Connections")

    readonly property bool wantsDiscovery: true
    readonly property int savedCount: savedGrid.count
    readonly property int foundCount: foundSatelliteModel.count + foundMoonlightModel.count
    readonly property int totalPcCount: page.savedCount + page.foundCount
    readonly property bool scanningAny: App.connections.scanning || App.connections.moonlightScanning
    readonly property bool discoveryLive: App.connections.discoveryActive || page.scanningAny
    readonly property bool emptyEverywhere: page.savedCount === 0 && page.foundCount === 0
    readonly property string headerTitle: qsTr("Connections")
    readonly property string headerProgress: page.discoveryLive
        ? (page.totalPcCount === 0 ? qsTr("Looking for PCs on your network…") : qsTr("Searching…"))
        : ""
    readonly property string headerSub: page.savedCount === 0
        ? (page.discoveryLive ? "" : qsTr("%n found", "", page.foundCount))
        : qsTr("%n online", "", App.connections.onlineCount) + " · "
          + qsTr("%n paired", "", page.savedCount)
    readonly property string headerDot: page.savedCount === 0 ? "muted"
                                        : App.connections.onlineCount > 0 ? "success" : "warning"

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"
    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null

    // Keep paired Moonlight rows, discovered Satellites, and unpaired Moonlight
    // hosts in-place synced so periodic foreground sweeps never destroy and
    // recreate delegates (D-82, D-83.1).
    ListModel { id: foundSatelliteModel }
    ListModel { id: foundMoonlightModel }

    function syncModelByKey(model, keyField, rows) {
        const nextIds = {};
        for (let i = 0; i < rows.length; ++i)
            nextIds[rows[i][keyField]] = true;
        for (let r = model.count - 1; r >= 0; --r) {
            if (!nextIds[model.get(r)[keyField]])
                model.remove(r);
        }
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i];
            if (i >= model.count || model.get(i)[keyField] !== row[keyField]) {
                let existing = -1;
                for (let j = i + 1; j < model.count; ++j) {
                    if (model.get(j)[keyField] === row[keyField]) {
                        existing = j;
                        break;
                    }
                }
                if (existing >= 0) {
                    model.move(existing, i, 1);
                } else {
                    model.insert(i, row);
                    continue;
                }
            }
            const cur = model.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    model.setProperty(i, k, row[k]);
            }
        }
    }

    function syncMoonlightPcs() {
        const raw = App.connections.moonlightHosts;
        const foundRows = [];
        for (let i = 0; i < raw.length; ++i) {
            const h = raw[i];
            const id = String(h.uuid || "");
            if (id.length === 0)
                continue;
            const entry = {
                pcUuid: id,
                pcLabel: h.name && h.name.length > 0 ? String(h.name) : String(h.address || ""),
                pcAddress: String(h.address || ""),
                pcPaired: Boolean(h.paired),
                pcDiscovered: Boolean(h.discovered),
                pcLink: String(h.link || ""),
                pcAppName: String(h.appName || ""),
                pcBoundYours: App.setup.hostBoundSlotCount(id)
            };
            if (!entry.pcPaired)
                foundRows.push(entry);
        }
        page.syncModelByKey(foundMoonlightModel, "pcUuid", foundRows);
    }

    function syncFoundSatellites() {
        const raw = App.connections.discoveredServers;
        const rows = [];
        for (let i = 0; i < raw.length; ++i) {
            const s = raw[i];
            const id = String(s.id || "");
            if (id.length === 0)
                continue;
            const name = String(s.name || "");
            const ip = String(s.ip || "");
            rows.push({
                pcId: id,
                pcLabel: name.length > 0 ? name : ip,
                pcIp: ip,
                pcSource: String(s.source || ""),
                pcDiscovered: s.discovered !== false,
                pcPairing: Boolean(s.pairing)
            });
        }
        page.syncModelByKey(foundSatelliteModel, "pcId", rows);
    }

    Component.onCompleted: {
        page.syncMoonlightPcs();
        page.syncFoundSatellites();
        App.connections.rescanAll();
    }

    Connections {
        target: App.connections
        function onMoonlightChanged() { page.syncMoonlightPcs(); }
        function onDiscoveredChanged() { page.syncFoundSatellites(); }
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(parent ? parent.width : 0, Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap
        readonly property bool compactRows: bodyColumn.width < Tokens.windowMedium
                                            || Tokens.textScale >= 1.5

        // ── Active Moonlight pairing PIN notice ──────────────────────────────
        Kit.Card {
            visible: App.connections.moonlightPairing.active
                     && !(page.shellApi && page.shellApi.pairingDialogOpen)
            Layout.fillWidth: true
            Layout.maximumWidth: Tokens.contentMaxReading
            contentItem: GridLayout {
                columns: bodyColumn.compactRows ? 1 : 2
                columnSpacing: Tokens.s6
                rowSpacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Enter this PIN on your Moonlight host")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                        wrapMode: Text.WordWrap
                    }
                    Label {
                        text: App.connections.moonlightPairing.pin
                        color: Theme.primary
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textTitle
                        font.weight: Font.Bold
                    }
                }

                Kit.OutlineButton {
                    text: qsTr("Cancel")
                    onClicked: App.connections.cancelMoonlightPairing()
                }
            }
        }

        // ── Top controls (D-84.4: single page action bar across all states) ──
        Flow {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.OutlineButton {
                text: qsTr("Custom connection")
                onClicked: customDialog.open()
            }
            Kit.OutlineButton {
                text: qsTr("Scan again")
                enabled: !page.scanningAny
                onClicked: App.connections.rescanAll()
            }
        }

        // ── Unboxed empty scanning / zero-PCs state (D-84.4) ────────────────
        ColumnLayout {
            visible: page.emptyEverywhere
            Layout.fillWidth: true
            Layout.maximumWidth: Tokens.contentMaxReading
            spacing: Tokens.s4

            Kit.BrandGlyph {
                glyph: "satellite"
                Layout.preferredWidth: Tokens.glyphMd
                Layout.preferredHeight: Tokens.glyphMd
            }

            Label {
                Layout.fillWidth: true
                visible: !page.discoveryLive
                text: qsTr("No PCs found yet")
                color: Theme.onSurface
                font.pixelSize: Tokens.textBase
                font.weight: Font.DemiBold
                wrapMode: Text.WordWrap
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("Start Satellite, Sunshine, Apollo, or Wolf on a PC on the same network.")
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
            }

            Kit.OutlineButton {
                text: qsTr("Get Satellite")
                onClicked: App.openExternalUrl(page.satelliteUrl)
            }
        }

        // ── Paired PCs (unified Satellite + paired Moonlight) ────────────────
        ColumnLayout {
            visible: page.savedCount > 0
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.compactRows ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "satellite"
                    label: qsTr("Paired")
                    Layout.fillWidth: true
                }
                Kit.LiveStat {
                    text: qsTr("%n paired", "", page.savedCount)
                    Layout.alignment: bodyColumn.compactRows ? Qt.AlignLeft : Qt.AlignRight
                }
            }

            SavedConnectionGrid {
                id: savedGrid
                Layout.fillWidth: true
                shellApi: page.shellApi
            }
        }

        // ── Found on network (unpaired Satellite + Moonlight hosts) ──────────
        ColumnLayout {
            visible: !page.emptyEverywhere && (page.foundCount > 0 || !page.discoveryLive)
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                visible: page.foundCount > 0
                Layout.fillWidth: true
                columns: bodyColumn.compactRows ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "satellite"
                    label: qsTr("Found on network")
                    Layout.fillWidth: true
                }
                Kit.LiveStat {
                    text: qsTr("%n found", "", page.foundCount)
                    Layout.alignment: bodyColumn.compactRows ? Qt.AlignLeft : Qt.AlignRight
                }
            }

            GridLayout {
                visible: page.foundCount === 0 && !page.discoveryLive
                Layout.fillWidth: true
                Layout.maximumWidth: Tokens.contentMaxReading
                columns: bodyColumn.compactRows ? 1 : 2
                columnSpacing: Tokens.s6
                rowSpacing: Tokens.s3

                Label {
                    Layout.fillWidth: true
                    text: qsTr("No new PCs found. Start Satellite, Sunshine, Apollo, or Wolf on a PC on the same network.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Kit.OutlineButton {
                    text: qsTr("Get Satellite")
                    onClicked: App.openExternalUrl(page.satelliteUrl)
                }
            }

            Kit.CardGrid {
                id: foundFlow
                visible: page.foundCount > 0
                Layout.fillWidth: true

                Repeater {
                    model: foundSatelliteModel
                    delegate: Item {
                        id: satFoundCell
                        required property string pcId
                        required property string pcLabel
                        required property string pcIp
                        required property string pcSource
                        required property bool pcDiscovered
                        required property bool pcPairing

                        readonly property bool isReversePairing:
                            App.connections.reversePairing.phase === "awaiting"
                            && App.connections.reversePairing.serverId === satFoundCell.pcId
                        readonly property bool isPairing:
                            satFoundCell.pcPairing || satFoundCell.isReversePairing

                        width: foundFlow.width > 0
                               ? Math.min(Tokens.cardWidth, foundFlow.width) : Tokens.cardWidth
                        height: satFoundCard.height

                        Kit.PcCard {
                            id: satFoundCard
                            width: parent.width
                            name: satFoundCell.pcLabel
                            kindLabel: qsTr("Satellite")
                            address: satFoundCell.pcIp
                            glyphName: "satellite"
                            statusTone: satFoundCell.isPairing ? "warning"
                                        : (satFoundCell.pcDiscovered ? "primary" : "muted")
                            statusText: satFoundCell.isReversePairing && App.connections.reversePairing.pin.length > 0
                                        ? qsTr("Pairing… · %1").arg(App.connections.reversePairing.pin)
                                        : (satFoundCell.isPairing ? qsTr("Pairing…")
                                           : (satFoundCell.pcDiscovered ? qsTr("Found") : qsTr("Offline")))
                            latencyText: ""
                            updateReady: false
                            actionText: satFoundCell.isReversePairing ? qsTr("Show pairing") : qsTr("Pair")
                            actionFilled: !satFoundCell.isPairing
                            maxSlots: 16
                            yourSlots: 0
                            otherSlots: 0
                            sessionText: satFoundCell.pcSource.length > 0
                                         ? satFoundCell.pcSource : qsTr("Found on network")
                            pointerText: qsTr("Not available")

                            onCardActivated: savedGrid.openPc(satFoundCell.pcId, satFoundCell.pcLabel)
                            onActionClicked: {
                                if (page.shellApi)
                                    page.shellApi.openSatellitePairing(satFoundCell.pcId, satFoundCell.pcLabel);
                            }
                            onContextMenuRequested: function (menuX, menuY) {
                                pcContextMenu.openFor(satFoundCard, menuX, menuY, {
                                    id: satFoundCell.pcId,
                                    label: satFoundCell.pcLabel,
                                    address: satFoundCell.pcIp,
                                    kind: "satellite",
                                    saved: false,
                                    paired: false,
                                    live: false,
                                    connecting: satFoundCell.isPairing,
                                    needsPairing: true
                                });
                            }
                        }
                    }
                }

                Repeater {
                    model: foundMoonlightModel
                    delegate: Item {
                        id: moonFoundCell
                        required property string pcUuid
                        required property string pcLabel
                        required property string pcAddress
                        required property bool pcPaired
                        required property bool pcDiscovered
                        required property string pcLink
                        required property string pcAppName
                        required property int pcBoundYours

                        width: foundFlow.width > 0
                               ? Math.min(Tokens.cardWidth, foundFlow.width) : Tokens.cardWidth
                        height: moonFoundCard.height

                        Kit.PcCard {
                            id: moonFoundCard
                            width: parent.width
                            name: moonFoundCell.pcLabel
                            kindLabel: qsTr("Moonlight")
                            address: moonFoundCell.pcAddress
                            glyphName: "satellite"
                            statusTone: moonFoundCell.pcLink === "linking" ? "warning"
                                      : moonFoundCell.pcLink === "failed" ? "error"
                                      : moonFoundCell.pcDiscovered ? "primary" : "warning"
                            statusText: moonFoundCell.pcLink === "linking" ? qsTr("Starting…")
                                      : moonFoundCell.pcLink === "failed" ? qsTr("Couldn’t connect")
                                      : moonFoundCell.pcDiscovered ? qsTr("Found") : qsTr("Not paired")
                            latencyText: ""
                            updateReady: false
                            actionText: moonFoundCell.pcLink === "linking" ? qsTr("Cancel") : qsTr("Pair")
                            actionFilled: moonFoundCell.pcLink !== "linking"
                            maxSlots: 4
                            yourSlots: moonFoundCell.pcBoundYours
                            otherSlots: 0
                            sessionText: moonFoundCell.pcAppName.length > 0
                                         ? qsTr("%1 · %2 of 4").arg(moonFoundCell.pcAppName).arg(moonFoundCell.pcBoundYours)
                                         : qsTr("%1 of 4 slots").arg(moonFoundCell.pcBoundYours)
                            pointerText: qsTr("Mouse control not supported")

                            onCardActivated: savedGrid.openPc(moonFoundCell.pcUuid, moonFoundCell.pcLabel)
                            onActionClicked: {
                                if (moonFoundCell.pcLink === "linking")
                                    App.connections.disconnectConnection(moonFoundCell.pcUuid);
                                else if (page.shellApi)
                                    page.shellApi.openMoonlightPairing(moonFoundCell.pcUuid, moonFoundCell.pcLabel);
                            }
                            onContextMenuRequested: function (menuX, menuY) {
                                pcContextMenu.openFor(moonFoundCard, menuX, menuY, {
                                    id: moonFoundCell.pcUuid,
                                    label: moonFoundCell.pcLabel,
                                    address: moonFoundCell.pcAddress,
                                    kind: "moonlight",
                                    saved: false,
                                    paired: moonFoundCell.pcPaired,
                                    live: moonFoundCell.pcLink === "live",
                                    connecting: moonFoundCell.pcLink === "linking",
                                    needsPairing: !moonFoundCell.pcPaired
                                });
                            }
                        }
                    }
                }
            }
        }
    }

    footer: Item {
        implicitHeight: telemetryRow.implicitHeight + Tokens.s8

        Flow {
            id: telemetryRow
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.leftMargin: Tokens.pagePadding
            width: Math.min(Math.max(0, parent.width - 2 * Tokens.pagePadding),
                            Tokens.contentMaxGrid)
            spacing: Tokens.s6

            Kit.LiveStat {
                text: qsTr("%n online", "", App.connections.onlineCount) + " · "
                      + qsTr("%n binding(s)", "", App.controllers.boundSlotCount)
            }
            Kit.LiveStat {
                text: qsTr("%n paired", "", page.savedCount)
            }
        }
    }

    PcContextMenu {
        id: pcContextMenu
        shellApi: page.shellApi
        onPairSatelliteRequested: function (serverId, label) {
            if (page.shellApi)
                page.shellApi.openSatellitePairing(serverId, label);
        }
        onPairMoonlightRequested: function (uuid, label) {
            if (page.shellApi)
                page.shellApi.openMoonlightPairing(uuid, label);
        }
    }

    CustomConnectionDialog {
        id: customDialog
        onSubmitted: function (transport, pairingStarted) {
            if (transport === "moonlight" && !pairingStarted && page.shellApi) {
                const hosts = App.connections.moonlightHosts;
                for (let i = hosts.length - 1; i >= 0; --i) {
                    if (!Boolean(hosts[i].paired)) {
                        page.shellApi.openMoonlightPairing(String(hosts[i].uuid || ""),
                                                           String(hosts[i].name || hosts[i].address || ""));
                        break;
                    }
                }
            }
        }
    }
}
