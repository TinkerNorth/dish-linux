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
    readonly property int savedCount: App.connectionCount + moonlightPcModel.count
    readonly property int foundCount: foundSatelliteModel.count + foundMoonlightModel.count
    readonly property int totalPcCount: page.savedCount + page.foundCount
    readonly property bool scanningAny: App.scanning || App.moonlightScanning
    readonly property bool discoveryLive: App.discoveryActive || page.scanningAny
    readonly property bool emptyEverywhere: page.savedCount === 0 && page.foundCount === 0
    readonly property bool emptyScanning: page.emptyEverywhere && page.discoveryLive
    readonly property string headerTitle: qsTr("Connections")
    readonly property string headerSub: page.savedCount === 0
        ? (page.emptyScanning
           ? qsTr("Looking for PCs on your network…")
           : qsTr("%n found", "", page.foundCount))
        : qsTr("%n online", "", App.onlineCount) + " · "
          + qsTr("%n paired", "", page.savedCount)
    readonly property string headerDot: page.savedCount === 0 ? "muted"
                                        : App.onlineCount > 0 ? "success" : "warning"

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"
    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null

    // Keep paired Moonlight rows, discovered Satellites, and unpaired Moonlight
    // hosts in-place synced so periodic foreground sweeps never destroy and
    // recreate delegates (D-82, D-83.1).
    ListModel { id: moonlightPcModel }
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
        const raw = App.moonlightHosts;
        const pairedRows = [];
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
                pcBoundYours: App.hostBoundSlotCount(id)
            };
            if (entry.pcPaired)
                pairedRows.push(entry);
            else
                foundRows.push(entry);
        }
        page.syncModelByKey(moonlightPcModel, "pcUuid", pairedRows);
        page.syncModelByKey(foundMoonlightModel, "pcUuid", foundRows);
    }

    function syncFoundSatellites() {
        const raw = App.discoveredServers;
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
                pcSource: String(s.source || "")
            });
        }
        page.syncModelByKey(foundSatelliteModel, "pcId", rows);
    }

    function syncMoonlightBoundCounts() {
        for (let i = 0; i < moonlightPcModel.count; ++i) {
            const id = moonlightPcModel.get(i).pcUuid;
            const nextCount = App.hostBoundSlotCount(id);
            if (moonlightPcModel.get(i).pcBoundYours !== nextCount)
                moonlightPcModel.setProperty(i, "pcBoundYours", nextCount);
        }
    }

    Component.onCompleted: {
        page.syncMoonlightPcs();
        page.syncFoundSatellites();
        App.rescanAll();
    }

    Connections {
        target: App
        function onStateChanged() {
            page.syncMoonlightBoundCounts();
            if (App.pairingActive && !pairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                pairDialog.openFor(id, name);
            }
        }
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
            visible: App.moonlightPairingActive && !moonPairDialog.visible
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
                        text: App.moonlightPairingPin
                        color: Theme.primary
                        font.family: Tokens.monoFamily
                        font.pixelSize: Tokens.textTitle
                        font.weight: Font.Bold
                    }
                }

                Kit.OutlineButton {
                    text: qsTr("Cancel")
                    onClicked: App.cancelMoonlightPairing()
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
                onClicked: App.rescanAll()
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
                text: page.emptyScanning
                      ? qsTr("Looking for PCs on your network…")
                      : qsTr("No PCs found yet")
                color: Theme.onSurface
                font.pixelSize: Tokens.textBase
                font.weight: Font.DemiBold
                wrapMode: Text.WordWrap
            }

            Kit.DishProgressBar {
                visible: page.emptyScanning
                indeterminate: true
                Layout.fillWidth: true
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

            Kit.CardGrid {
                id: savedFlow
                Layout.fillWidth: true

                Repeater {
                    model: App.connectionModel
                    delegate: Item {
                        id: satCell
                        required property string connectionId
                        required property string label
                        required property string ip
                        required property string linkState
                        required property string chip
                        required property bool liveLink
                        required property string latencyText
                        required property int latencySamples
                        required property string compat
                        required property int maxControllers
                        required property int yourSlots
                        required property int otherSlots
                        required property string mouseControlState
                        required property bool pointerRefused
                        required property string sessionFailure

                        readonly property var statusInfo: page.satelliteStatus(satCell)
                        readonly property int effectiveYours:
                            Math.max(satCell.yourSlots,
                                     page.boundCountFor(satCell.connectionId, App.boundSlotCount))

                        width: savedFlow.width > 0
                               ? Math.min(Tokens.cardWidth, savedFlow.width) : Tokens.cardWidth
                        height: satCard.height

                        Kit.PcCard {
                            id: satCard
                            width: parent.width
                            name: satCell.label
                            kindLabel: qsTr("Satellite")
                            address: satCell.ip
                            glyphName: "satellite"
                            statusTone: satCell.statusInfo.tone
                            statusText: satCell.statusInfo.text
                            latencyText: satCell.latencySamples > 0
                                         && (satCell.linkState === "connected" || satCell.chip === "unstable")
                                         ? satCell.latencyText : ""
                            updateReady: satCell.compat === "older"
                            actionText: satCell.statusInfo.action
                            actionFilled: satCell.statusInfo.filled
                            maxSlots: satCell.maxControllers
                            yourSlots: satCell.effectiveYours
                            otherSlots: satCell.otherSlots
                            slotsBlocked: satCell.sessionFailure === "busy"
                            sessionText: page.satelliteSessionText(satCell.maxControllers,
                                                                   satCell.effectiveYours,
                                                                   satCell.otherSlots,
                                                                   satCell.liveLink)
                            pointerText: page.satellitePointerText(satCell.mouseControlState,
                                                                   satCell.pointerRefused,
                                                                   satCell.liveLink)

                            onCardActivated: page.openPc(satCell.connectionId, satCell.label)
                            onActionClicked: page.runSatelliteAction(satCell)
                            onContextMenuRequested: function (menuX, menuY) {
                                pcContextMenu.openFor(satCard, menuX, menuY, {
                                    id: satCell.connectionId,
                                    label: satCell.label,
                                    address: satCell.ip,
                                    kind: "satellite",
                                    saved: true,
                                    paired: true,
                                    live: satCell.liveLink,
                                    connecting: satCell.linkState === "connecting",
                                    needsPairing: satCell.chip === "needsPairing"
                                                  || satCell.sessionFailure === "authRejected"
                                });
                            }
                        }
                    }
                }

                Repeater {
                    model: moonlightPcModel
                    delegate: Item {
                        id: moonCell
                        required property string pcUuid
                        required property string pcLabel
                        required property string pcAddress
                        required property bool pcPaired
                        required property bool pcDiscovered
                        required property string pcLink
                        required property string pcAppName
                        required property int pcBoundYours

                        width: savedFlow.width > 0
                               ? Math.min(Tokens.cardWidth, savedFlow.width) : Tokens.cardWidth
                        height: moonCard.height

                        Kit.PcCard {
                            id: moonCard
                            width: parent.width
                            name: moonCell.pcLabel
                            kindLabel: qsTr("Moonlight")
                            address: moonCell.pcAddress
                            glyphName: "satellite"
                            statusTone: moonCell.pcLink === "live" ? "success"
                                      : moonCell.pcLink === "linking" ? "warning"
                                      : moonCell.pcLink === "failed" ? "error"
                                      : !moonCell.pcPaired ? (moonCell.pcDiscovered ? "primary" : "warning")
                                      : "muted"
                            statusText: moonCell.pcLink === "live" ? qsTr("Streaming")
                                      : moonCell.pcLink === "linking" ? qsTr("Starting…")
                                      : moonCell.pcLink === "failed" ? qsTr("Couldn’t connect")
                                      : !moonCell.pcPaired ? (moonCell.pcDiscovered ? qsTr("Found") : qsTr("Not paired"))
                                      : qsTr("Paired")
                            actionText: moonCell.pcLink === "linking" ? qsTr("Cancel")
                                      : !moonCell.pcPaired ? qsTr("Pair") : qsTr("Open")
                            actionFilled: moonCell.pcLink !== "linking" && !moonCell.pcPaired
                            maxSlots: 4
                            yourSlots: moonCell.pcBoundYours
                            otherSlots: 0
                            sessionText: moonCell.pcAppName.length > 0
                                         ? qsTr("%1 · %2 of 4").arg(moonCell.pcAppName).arg(moonCell.pcBoundYours)
                                         : qsTr("%1 of 4 slots").arg(moonCell.pcBoundYours)
                            pointerText: qsTr("Mouse control not supported")

                            onCardActivated: page.openPc(moonCell.pcUuid, moonCell.pcLabel)
                            onActionClicked: {
                                if (moonCell.pcLink === "linking")
                                    App.disconnectConnection(moonCell.pcUuid);
                                else if (!moonCell.pcPaired)
                                    moonPairDialog.openFor(moonCell.pcUuid, moonCell.pcLabel);
                                else
                                    page.openPc(moonCell.pcUuid, moonCell.pcLabel);
                            }
                            onContextMenuRequested: function (menuX, menuY) {
                                pcContextMenu.openFor(moonCard, menuX, menuY, {
                                    id: moonCell.pcUuid,
                                    label: moonCell.pcLabel,
                                    address: moonCell.pcAddress,
                                    kind: "moonlight",
                                    saved: true,
                                    paired: moonCell.pcPaired,
                                    live: moonCell.pcLink === "live",
                                    connecting: moonCell.pcLink === "linking",
                                    needsPairing: !moonCell.pcPaired
                                });
                            }
                        }
                    }
                }
            }
        }

        // ── Found on network (unpaired Satellite + Moonlight hosts) ──────────
        ColumnLayout {
            visible: !page.emptyEverywhere
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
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
                    live: page.discoveryLive
                    text: page.discoveryLive
                          ? qsTr("Searching…")
                          : qsTr("%n found", "", page.foundCount)
                    Layout.alignment: bodyColumn.compactRows ? Qt.AlignLeft : Qt.AlignRight
                }
            }

            Kit.DishProgressBar {
                visible: page.discoveryLive
                indeterminate: true
                Layout.fillWidth: true
                Layout.maximumWidth: Tokens.contentMaxReading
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
                            statusTone: "primary"
                            statusText: qsTr("Found")
                            latencyText: ""
                            updateReady: false
                            actionText: qsTr("Pair")
                            actionFilled: true
                            maxSlots: 16
                            yourSlots: 0
                            otherSlots: 0
                            sessionText: satFoundCell.pcSource.length > 0
                                         ? satFoundCell.pcSource : qsTr("Found on network")
                            pointerText: qsTr("Not available")

                            onCardActivated: pairDialog.openFor(satFoundCell.pcId, satFoundCell.pcLabel)
                            onActionClicked: pairDialog.openFor(satFoundCell.pcId, satFoundCell.pcLabel)
                            onContextMenuRequested: function (menuX, menuY) {
                                pcContextMenu.openFor(satFoundCard, menuX, menuY, {
                                    id: satFoundCell.pcId,
                                    label: satFoundCell.pcLabel,
                                    address: satFoundCell.pcIp,
                                    kind: "satellite",
                                    saved: false,
                                    paired: false,
                                    live: false,
                                    connecting: false,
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

                            onCardActivated: page.openPc(moonFoundCell.pcUuid, moonFoundCell.pcLabel)
                            onActionClicked: {
                                if (moonFoundCell.pcLink === "linking")
                                    App.disconnectConnection(moonFoundCell.pcUuid);
                                else
                                    moonPairDialog.openFor(moonFoundCell.pcUuid, moonFoundCell.pcLabel);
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
                text: qsTr("%n online", "", App.onlineCount) + " · "
                      + qsTr("%n binding(s)", "", App.boundSlotCount)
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
            pairDialog.openFor(serverId, label);
        }
        onPairMoonlightRequested: function (uuid, label) {
            moonPairDialog.openFor(uuid, label);
        }
    }

    PairingDialog { id: pairDialog }
    MoonlightPairingDialog { id: moonPairDialog }
    CustomConnectionDialog { id: customDialog }

    function boundCountFor(connectionId, epoch) {
        return App.hostBoundSlotCount(connectionId);
    }

    function openPc(connectionId, label) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                 label.length > 0 ? label : qsTr("PC"),
                                 { connectionId: connectionId });
    }

    function satelliteStatus(row) {
        if (row.sessionFailure === "busy")
            return { tone: "warning", text: qsTr("PC is busy"), action: qsTr("Try again"), filled: false };
        if (row.sessionFailure === "identityChanged")
            return { tone: "error", text: qsTr("Host identity changed"), action: qsTr("Inspect"), filled: false };
        if (row.sessionFailure === "versionMismatch" || row.compat === "tooOld" || row.compat === "tooNew")
            return { tone: "error", text: qsTr("Update required"), action: qsTr("How to update"), filled: false };
        if (row.chip === "needsPairing" || row.sessionFailure === "authRejected")
            return { tone: "warning", text: qsTr("Pairing required"), action: qsTr("Pair"), filled: true };
        if (row.linkState === "connecting")
            return { tone: "warning", text: qsTr("Connecting…"), action: qsTr("Cancel"), filled: false };
        if (row.linkState === "unstable")
            return { tone: "warning", text: qsTr("Unstable"), action: qsTr("Disconnect"), filled: false };
        if (row.liveLink)
            return { tone: "success", text: qsTr("Connected"), action: qsTr("Disconnect"), filled: false };
        if (row.linkState === "stale")
            return { tone: "error", text: qsTr("Disconnected"), action: qsTr("Reconnect"), filled: false };
        return { tone: "muted", text: qsTr("Offline"), action: qsTr("Connect"), filled: false };
    }

    function runSatelliteAction(row) {
        if (row.sessionFailure === "identityChanged"
                || row.sessionFailure === "versionMismatch"
                || row.compat === "tooOld" || row.compat === "tooNew") {
            page.openPc(row.connectionId, row.label);
            return;
        }
        if (row.chip === "needsPairing" || row.sessionFailure === "authRejected") {
            pairDialog.openFor(row.connectionId, row.label);
            return;
        }
        if (row.liveLink || row.linkState === "connecting") {
            App.disconnectConnection(row.connectionId);
            return;
        }
        App.reconnectConnection(row.connectionId);
    }

    function satelliteSessionText(maxSlots, yourSlots, otherSlots, live) {
        const cap = Math.max(1, maxSlots);
        const total = yourSlots + otherSlots;
        if (otherSlots > 0)
            return qsTr("%1 of %2 · %3 yours · %4 elsewhere")
                   .arg(total).arg(cap).arg(yourSlots).arg(otherSlots);
        if (yourSlots > 0)
            return qsTr("%1 of %2 slots").arg(yourSlots).arg(cap);
        return live ? qsTr("0 of %1 slots").arg(cap) : qsTr("Idle");
    }

    function satellitePointerText(mouseControlState, pointerRefused, live) {
        if (!live)
            return qsTr("—");
        if (pointerRefused)
            return qsTr("Blocked by elevated window");
        if (mouseControlState === "granted")
            return qsTr("Mouse control on");
        if (mouseControlState === "disabledByHost")
            return qsTr("Mouse control is off");
        if (mouseControlState === "notSupported")
            return qsTr("Mouse control not supported");
        return qsTr("—");
    }
}
