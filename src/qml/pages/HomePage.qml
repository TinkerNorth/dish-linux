// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Home destination — Dish 1.0 desktop card grid (D-15, D-17, D-18, D-66, D-75):
//   * Controllers section: 2-column responsive Flow of fixed-box ControllerCards (C0-C32).
//   * PCs section: unified Satellite + Moonlight PcCards (P0-P29) with adaptive SlotMeter.
// Clicking any controller opens ControllerPage; clicking any PC opens PcDetailPage.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: qsTr("Home")

    readonly property string headerTitle: qsTr("Home")
    readonly property int savedPcCount: App.connectionCount + moonlightPcModel.count
    readonly property int foundPcCount: foundSatelliteModel.count + foundMoonlightModel.count
    readonly property int totalPcCount: page.savedPcCount + page.foundPcCount
    readonly property bool emptyScanning: page.totalPcCount === 0 && App.discoveryActive
    readonly property string headerSub: {
        if (App.slotCount === 0 && page.totalPcCount === 0)
            return qsTr("Plug in a controller and add a PC to get started");
        if (App.streamingSlotCount > 0)
            return qsTr("%n controller(s) streaming", "", App.streamingSlotCount)
                   + " · " + qsTr("%n PC(s) online", "", App.onlineCount);
        if (App.onlineCount > 0)
            return qsTr("%n PC(s) online", "", App.onlineCount) + " · " + qsTr("Idle");
        return qsTr("Idle");
    }
    readonly property string headerDot: {
        if (App.streamingSlotCount > 0)
            return "success";
        if (App.onlineCount > 0)
            return "primary";
        return "muted";
    }

    readonly property var shellStack: StackView.view
    readonly property var shellApi: page.shellStack ? page.shellStack.shellApi : null

    Kit.LiveStat { id: rateFormat; visible: false }

    // Paired Moonlight PCs, discovered unpaired Satellites, and unpaired Moonlight
    // hosts are synced in-place by stable key so periodic sweeps emit zero QML
    // Repeater teardown storms (D-82, D-83.1, D-83.2).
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

    function syncPcLists() {
        page.syncMoonlightPcs();
        page.syncFoundSatellites();
    }

    function performContextUnbind(slotId, allowUndo) {
        ctrlContextMenu.performUnbind(slotId, allowUndo);
    }

    Component.onCompleted: page.syncPcLists()

    // Park-triggered pairing sheet (e.g. stale key on reconnect).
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
        readonly property bool compactHeader: bodyColumn.width < Tokens.windowMedium
                                              || Tokens.textScale >= 1.5

        // ── Controllers ──────────────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.compactHeader ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "pad"
                    label: qsTr("Controllers")
                    Layout.fillWidth: true
                }
                Flow {
                    spacing: Tokens.s4
                    Layout.fillWidth: bodyColumn.compactHeader
                    Layout.alignment: bodyColumn.compactHeader ? Qt.AlignLeft : Qt.AlignRight

                    Kit.LiveStat {
                        text: App.slotCount > 0
                              ? qsTr("%n connected", "", App.slotCount)
                              : qsTr("None connected")
                    }
                    Kit.OutlineButton {
                        visible: App.slotCount > 0
                        size: Kit.DishButton.Small
                        text: qsTr("Set up")
                        onClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
                    }
                }
            }

            Kit.CardGrid {
                id: ctrlFlow
                Layout.fillWidth: true

                Kit.ControllerCard {
                    visible: App.slotCount === 0
                    empty: true
                    width: ctrlFlow.width > 0
                           ? Math.min(Tokens.cardWidth, ctrlFlow.width) : Tokens.cardWidth
                    onPrimaryActionClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
                }

                Repeater {
                    model: App.slotModel
                    delegate: Item {
                        id: ctrlCell
                        required property string slotId
                        required property string name
                        required property bool bound
                        required property string boundConnectionId
                        required property string boundLabel
                        required property bool live
                        required property bool registering
                        required property bool bindable
                        required property bool bluetooth
                        required property bool remappable
                        required property string emulateName
                        required property int batteryLevel
                        required property int batteryStatus
                        required property bool batteryKnown
                        required property bool batteryLow
                        required property int gamepadHz
                        required property bool gamepadHzLive
                        required property bool gamepadHzShown
                        required property int motionHz
                        required property bool motionHzShown
                        required property int pollHz
                        required property bool pollHzShown
                        required property string pathPhase
                        required property bool claimInProgress
                        required property string directFailure
                        required property bool waitingForController
                        required property string satLinkState
                        required property string satChip
                        required property bool verifiedModel

                        readonly property var statusInfo: page.controllerStatus(ctrlCell)

                        width: ctrlFlow.width > 0
                               ? Math.min(Tokens.cardWidth, ctrlFlow.width) : Tokens.cardWidth
                        height: ctrlCard.height

                        Kit.ControllerCard {
                            id: ctrlCard
                            width: parent.width
                            name: ctrlCell.name
                            connectionDetail: page.controllerConnectionDetail(ctrlCell)
                            batteryText: ctrlCell.batteryKnown
                                         && !(ctrlCell.bluetooth && ctrlCell.batteryStatus === 4)
                                         ? page.shortBatteryText(ctrlCell.batteryLevel, ctrlCell.batteryStatus)
                                         : ""
                            batteryLevel: ctrlCell.batteryLevel
                            batteryLow: ctrlCell.batteryLow
                            batteryCharging: ctrlCell.batteryStatus === 2
                            statusTone: ctrlCell.statusInfo.tone
                            statusText: ctrlCell.statusInfo.text
                            fixText: ctrlCell.statusInfo.fix
                            sendsToText: ctrlCell.bound ? ctrlCell.boundLabel : qsTr("Not bound")
                            emulateAsText: ctrlCell.bound && ctrlCell.emulateName.length > 0
                                           ? ctrlCell.emulateName : qsTr("—")
                            ratesText: page.controllerRatesText(ctrlCell)
                            primaryActionText: ctrlCell.bound
                                               ? qsTr("Configure binding")
                                               : ctrlCell.bindable ? qsTr("Bind") : qsTr("Details")
                            primaryActionFilled: !ctrlCell.bound && ctrlCell.bindable
                            showConfigureIcon: false

                            onCardActivated: page.openController(ctrlCell.slotId, ctrlCell.name)
                            onPrimaryActionClicked: page.openController(ctrlCell.slotId, ctrlCell.name)
                            onFixClicked: page.runControllerFix(ctrlCell)
                            onContextMenuRequested: function (menuX, menuY) {
                                ctrlContextMenu.openFor(ctrlCard, menuX, menuY, {
                                    slotId: ctrlCell.slotId,
                                    name: ctrlCell.name,
                                    bound: ctrlCell.bound,
                                    remappable: ctrlCell.remappable,
                                    bindable: ctrlCell.bindable
                                });
                            }
                        }
                    }
                }
            }
        }

        // ── PCs (unified Satellite + Moonlight) ──────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.compactHeader ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "satellite"
                    label: qsTr("PCs")
                    Layout.fillWidth: true
                }
                Flow {
                    spacing: Tokens.s4
                    Layout.fillWidth: bodyColumn.compactHeader
                    Layout.alignment: bodyColumn.compactHeader ? Qt.AlignLeft : Qt.AlignRight

                    Kit.LiveStat {
                        text: {
                            if (page.savedPcCount > 0 && page.foundPcCount > 0) {
                                return qsTr("%n online", "", App.onlineCount) + " · "
                                       + qsTr("%n paired", "", page.savedPcCount) + " · "
                                       + qsTr("%n found", "", page.foundPcCount);
                            }
                            if (page.savedPcCount > 0) {
                                return qsTr("%n online", "", App.onlineCount) + " · "
                                       + qsTr("%n paired", "", page.savedPcCount);
                            }
                            if (page.foundPcCount > 0)
                                return qsTr("%n found", "", page.foundPcCount);
                            return qsTr("None paired");
                        }
                    }
                    Kit.OutlineButton {
                        visible: page.totalPcCount > 0
                        size: Kit.DishButton.Small
                        text: qsTr("Manage connections")
                        onClicked: if (page.shellApi) page.shellApi.selectDestination(2)
                    }
                }
            }

            ColumnLayout {
                visible: page.emptyScanning
                Layout.fillWidth: true
                Layout.maximumWidth: Tokens.cardWidth
                spacing: Tokens.s2

                Label {
                    text: qsTr("Looking for PCs on your network…")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                Kit.DishProgressBar {
                    indeterminate: true
                    Layout.fillWidth: true
                }
            }

            Kit.CardGrid {
                id: pcFlow
                Layout.fillWidth: true

                Kit.PcCard {
                    visible: page.totalPcCount === 0
                    empty: true
                    emptyActionText: qsTr("Add a connection")
                    width: pcFlow.width > 0
                           ? Math.min(Tokens.cardWidth, pcFlow.width) : Tokens.cardWidth
                    onActionClicked: if (page.shellApi) page.shellApi.selectDestination(2)
                }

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

                        width: pcFlow.width > 0
                               ? Math.min(Tokens.cardWidth, pcFlow.width) : Tokens.cardWidth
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
                        required property string pcLink
                        required property string pcAppName
                        required property int pcBoundYours

                        width: pcFlow.width > 0
                               ? Math.min(Tokens.cardWidth, pcFlow.width) : Tokens.cardWidth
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
                                      : !moonCell.pcPaired ? "warning"
                                      : "muted"
                            statusText: moonCell.pcLink === "live" ? qsTr("Streaming")
                                      : moonCell.pcLink === "linking" ? qsTr("Starting…")
                                      : moonCell.pcLink === "failed" ? qsTr("Couldn’t connect")
                                      : !moonCell.pcPaired ? qsTr("Not paired")
                                      : qsTr("Paired")
                            latencyText: ""
                            updateReady: false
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

                Repeater {
                    model: foundSatelliteModel
                    delegate: Item {
                        id: satFoundCell
                        required property string pcId
                        required property string pcLabel
                        required property string pcIp
                        required property string pcSource

                        width: pcFlow.width > 0
                               ? Math.min(Tokens.cardWidth, pcFlow.width) : Tokens.cardWidth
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

                        width: pcFlow.width > 0
                               ? Math.min(Tokens.cardWidth, pcFlow.width) : Tokens.cardWidth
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

            RowLayout {
                visible: page.totalPcCount === 0
                spacing: Tokens.s4

                Kit.OutlineButton {
                    text: qsTr("Custom connection")
                    onClicked: customDialog.open()
                }
            }
        }
    }

    ControllerContextMenu {
        id: ctrlContextMenu
        shellApi: page.shellApi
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
                text: qsTr("events/s %1   sends/s %2")
                          .arg(App.eventsPerSec).arg(App.sendsPerSec)
            }
            Kit.LiveStat {
                text: qsTr("total %1").arg(App.totalSent)
            }
        }
    }

    function boundCountFor(connectionId, epoch) {
        return App.hostBoundSlotCount(connectionId);
    }

    function openController(slotId, name) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("ControllerPage.qml"),
                                 name.length > 0 ? name : qsTr("Controller"),
                                 { slotId: slotId });
    }

    function openPc(connectionId, label) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                 label.length > 0 ? label : qsTr("PC"),
                                 { connectionId: connectionId });
    }

    function controllerConnectionDetail(row) {
        let parts = [row.bluetooth ? qsTr("Bluetooth") : qsTr("USB")];
        if (row.pathPhase === "direct")
            parts.push(qsTr("Direct"));
        else
            parts.push(qsTr("Standard"));
        return parts.join(" · ");
    }

    function shortBatteryText(level, status) {
        if (status === 4)
            return qsTr("Wired");
        if (status === 2)
            return qsTr("%1% ↑").arg(level);
        if (status === 3)
            return qsTr("Full");
        return qsTr("%1%").arg(level);
    }

    function controllerRatesText(row) {
        if (!row.live)
            return qsTr("Idle");
        let parts = [];
        if (row.gamepadHzShown) {
            const g = rateFormat.rateText(row.gamepadHz, row.gamepadHzLive);
            if (g.length > 0)
                parts.push(g);
        }
        if (row.motionHzShown && row.motionHz > 0)
            parts.push(qsTr("Gyro %1 Hz").arg(row.motionHz));
        if (row.pollHzShown && row.pollHz > 0 && row.pathPhase === "direct")
            parts.push(qsTr("Poll %1 Hz").arg(row.pollHz));
        return parts.length > 0 ? parts.join(" · ") : qsTr("Live");
    }

    function controllerStatus(row) {
        if (row.registering)
            return { tone: "primary", text: qsTr("Registering controller…"), fix: "" };
        if (row.claimInProgress)
            return { tone: "primary", text: qsTr("Switching to Direct…"), fix: "" };
        if (row.waitingForController)
            return { tone: "primary", text: qsTr("Turn on paired controller"), fix: "" };
        if (row.pathPhase === "needsReplug")
            return { tone: "warning", text: qsTr("Replug to finish switching"), fix: qsTr("Details") };
        if (row.pathPhase === "restoreStuck")
            return { tone: "warning", text: qsTr("Standard mode stuck"), fix: qsTr("Retry") };
        if (row.directFailure.length > 0) {
            if (row.directFailure === "permissionDenied")
                return { tone: "warning", text: qsTr("USB permission needed"), fix: qsTr("Fix") };
            if (row.directFailure === "busy")
                return { tone: "warning", text: qsTr("Direct busy (another app)"), fix: qsTr("Retry") };
            if (row.directFailure === "dropped")
                return { tone: "error", text: qsTr("Dropped during claim"), fix: qsTr("Details") };
            return { tone: "warning", text: qsTr("Direct failed · Standard"), fix: qsTr("Details") };
        }
        if (row.bound) {
            if (row.live)
                return { tone: "success", text: qsTr("Streaming"), fix: "" };
            if (row.satLinkState === "connecting")
                return { tone: "warning", text: qsTr("Connecting…"), fix: "" };
            if (row.satChip === "needsPairing")
                return { tone: "error", text: qsTr("Pairing required"), fix: qsTr("Pair") };
            if (row.satLinkState === "unstable")
                return { tone: "warning", text: qsTr("Link unstable"), fix: "" };
            return { tone: "muted", text: qsTr("Bound · PC offline"), fix: qsTr("Connect") };
        }
        if (!row.bindable)
            return { tone: "muted", text: qsTr("Receiver ready"), fix: "" };
        return { tone: "muted", text: qsTr("Not bound"), fix: "" };
    }

    function runControllerFix(row) {
        if (row.directFailure === "busy" || row.pathPhase === "restoreStuck") {
            App.setSlotPath(row.slotId, "direct");
            return;
        }
        if (row.bound && row.satChip === "needsPairing") {
            pairDialog.openFor(row.boundConnectionId, row.boundLabel);
            return;
        }
        if (row.bound && !row.live && row.boundConnectionId.length > 0) {
            App.reconnectConnection(row.boundConnectionId);
            return;
        }
        page.openController(row.slotId, row.name);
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
