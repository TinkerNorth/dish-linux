// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
pragma ComponentBehavior: Bound

import QtQuick
import "../kit" as Kit
import Dish.Chrome

Kit.CardGrid {
    id: page
    required property var shellApi
    property bool availableOnly: false
    readonly property int count: cards.count

    ListModel { id: cards }

    // Repeater learns its role names from the first ListModel entry. Seed
    // both transports even when only one kind of PC has been saved so far.
    function cardFields(row) {
        return {
            pcKey: row.pcKey,
            connectionId: row.connectionId,
            kind: row.kind,
            label: row.label,
            ip: row.ip,
            liveLink: row.liveLink,
            linkState: row.linkState,
            trust: row.trust || "",
            latencyText: row.latencyText || "",
            maxControllers: row.maxControllers,
            otherSlots: row.otherSlots,
            compat: row.compat || "",
            pointerRefused: row.pointerRefused === true,
            yourSlots: row.yourSlots,
            chip: row.chip || "",
            dotColor: row.dotColor || "",
            sessionFailure: row.sessionFailure || "",
            mouseControlState: row.mouseControlState || "",
            appName: row.appName || ""
        };
    }

    function refresh() {
        const rows = App.connections.savedConnectionCards(page.availableOnly).map(page.cardFields);
        const keep = new Set(rows.map(row => row.pcKey));
        for (let i = cards.count - 1; i >= 0; --i) {
            if (!keep.has(cards.get(i).pcKey))
                cards.remove(i);
        }
        for (let i = 0; i < rows.length; ++i) {
            let j = i;
            while (j < cards.count && cards.get(j).pcKey !== rows[i].pcKey)
                ++j;
            if (j === cards.count) {
                cards.insert(i, rows[i]);
                continue;
            }
            if (j !== i)
                cards.move(j, i, 1);
            cards.set(i, rows[i]);
        }
    }

    Component.onCompleted: page.refresh()
    Connections {
        target: App
        function onStateChanged() { page.refresh(); }
    }
    Connections {
        target: App.connections
        function onMoonlightChanged() { page.refresh(); }
    }
    Connections {
        target: App.connections.connectionModel
        function onNonLatencyChanged() { page.refresh(); }
        function onLatencyChanged() {
            for (let i = 0; i < cards.count; ++i) {
                const pc = cards.get(i);
                if (pc.kind === "satellite")
                    cards.setProperty(i, "latencyText", App.connections.connectionModel.latencyTextFor(pc.connectionId));
            }
        }
    }

    function openPc(connectionId, label) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                 label.length > 0 ? label : qsTranslate("ConnectionsPage", "PC"),
                                 { connectionId: connectionId });
    }

    function satelliteStatus(row) {
        if (row.sessionFailure === "busy")
            return { tone: "warning", text: qsTranslate("ConnectionsPage", "PC is busy"), action: qsTranslate("ConnectionsPage", "Try again"), filled: false };
        if (row.sessionFailure === "identityChanged")
            return { tone: "error", text: qsTranslate("ConnectionsPage", "Host identity changed"), action: qsTranslate("ConnectionsPage", "Inspect"), filled: false };
        if (row.sessionFailure === "versionMismatch" || row.compat === "tooOld" || row.compat === "tooNew")
            return { tone: "error", text: qsTranslate("ConnectionsPage", "Update required"), action: qsTranslate("ConnectionsPage", "How to update"), filled: false };
        if (row.trust === "refused" || row.chip === "needsPairing" || row.sessionFailure === "authRejected" || row.linkState === "stale")
            return { tone: "warning", text: qsTranslate("ConnectionsPage", "Pairing required"), action: qsTranslate("ConnectionsPage", "Pair"), filled: true };
        if (row.linkState === "connecting")
            return { tone: "warning", text: qsTranslate("ConnectionsPage", "Connecting…"), action: qsTranslate("ConnectionsPage", "Cancel"), filled: false };
        if (row.chip === "driverUnavailable")
            return { tone: row.dotColor, text: qsTranslate("ConnectionsPage", "Driver unavailable"), action: qsTranslate("ConnectionsPage", "Disconnect"), filled: false };
        if (row.linkState === "unstable")
            return { tone: "warning", text: qsTranslate("ConnectionsPage", "Unstable"), action: qsTranslate("ConnectionsPage", "Disconnect"), filled: false };
        if (row.liveLink)
            return { tone: "success", text: qsTranslate("ConnectionsPage", "Connected"), action: qsTranslate("ConnectionsPage", "Disconnect"), filled: false };
        if (row.linkState === "ready")
            return { tone: "primary", text: qsTranslate("LinkVocabulary", "Ready"), action: qsTranslate("ConnectionsPage", "Connect"), filled: false };
        return { tone: "muted", text: qsTranslate("ConnectionsPage", "Offline"), action: qsTranslate("ConnectionsPage", "Connect"), filled: false };
    }

    function runSatelliteAction(row) {
        if (row.sessionFailure === "identityChanged"
                || row.sessionFailure === "versionMismatch"
                || row.compat === "tooOld" || row.compat === "tooNew") {
            page.openPc(row.connectionId, row.label);
            return;
        }
        if (row.trust === "refused" || row.chip === "needsPairing" || row.sessionFailure === "authRejected" || row.linkState === "stale") {
            if (page.shellApi)
                page.shellApi.openSatellitePairing(row.connectionId, row.label);
            return;
        }
        if (row.liveLink || row.linkState === "connecting") {
            App.connections.disconnectConnection(row.connectionId);
            return;
        }
        App.connections.reconnectConnection(row.connectionId);
    }

    function satelliteSessionText(maxSlots, yourSlots, otherSlots, live) {
        const cap = Math.max(1, maxSlots);
        const total = yourSlots + otherSlots;
        if (otherSlots > 0)
            return qsTranslate("ConnectionsPage", "%1 of %2 · %3 yours · %4 elsewhere")
                   .arg(total).arg(cap).arg(yourSlots).arg(otherSlots);
        if (yourSlots > 0)
            return qsTranslate("ConnectionsPage", "%1 of %2 slots").arg(yourSlots).arg(cap);
        return live ? qsTranslate("ConnectionsPage", "0 of %1 slots").arg(cap) : qsTranslate("ConnectionsPage", "Idle");
    }

    function satellitePointerText(mouseControlState, pointerRefused, live) {
        if (!live)
            return qsTranslate("ConnectionsPage", "Off");
        if (pointerRefused)
            return qsTranslate("ConnectionsPage", "Blocked by elevated window");
        if (mouseControlState === "granted")
            return qsTranslate("ConnectionsPage", "Mouse control on");
        if (mouseControlState === "disabledByHost")
            return qsTranslate("ConnectionsPage", "Mouse control is off");
        if (mouseControlState === "notSupported")
            return qsTranslate("ConnectionsPage", "Mouse control not supported");
        return qsTranslate("ConnectionsPage", "Unknown");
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


    Repeater {
        model: cards
        delegate: Item {
            id: cell
            required property var model
            readonly property bool moon: cell.model.kind === "moonlight"
            width: Math.min(Tokens.cardWidth, page.width)
            height: card.height
            readonly property bool linking: cell.model.linkState === "linking"
            readonly property bool failed: cell.model.linkState === "failed"
            readonly property var status: cell.moon ? ({
                tone: cell.model.liveLink ? "success" : cell.linking ? "warning" : cell.failed ? "error" : "muted",
                text: cell.model.liveLink ? qsTranslate("ConnectionsPage", "Streaming") : cell.linking ? qsTranslate("ConnectionsPage", "Starting…")
                      : cell.failed ? qsTranslate("ConnectionsPage", "Couldn’t connect") : qsTranslate("ConnectionsPage", "Paired"),
                action: cell.model.liveLink ? qsTranslate("ConnectionsPage", "Disconnect")
                      : cell.linking ? qsTranslate("ConnectionsPage", "Cancel")
                      : qsTranslate("ConnectionsPage", "Open"),
                filled: false
            }) : page.satelliteStatus(cell.model)
            readonly property string moonSession: !cell.moon ? ""
                : cell.model.appName ? qsTranslate("ConnectionsPage", "%1 · %2 of 4").arg(cell.model.appName).arg(cell.model.yourSlots)
                : qsTranslate("ConnectionsPage", "%1 of 4 slots").arg(cell.model.yourSlots)

            Kit.PcCard {
                id: card
                width: cell.width
                name: cell.model.label
                kindLabel: cell.moon ? qsTranslate("ConnectionsPage", "Moonlight") : qsTranslate("ConnectionsPage", "Satellite")
                address: cell.model.ip
                glyphName: "satellite"
                statusTone: cell.status.tone
                statusText: cell.status.text
                latencyText: !cell.moon && cell.model.liveLink && cell.model.chip !== "driverUnavailable"
                             ? cell.model.latencyText : ""
                updateReady: !cell.moon && cell.model.compat === "older"
                actionText: cell.status.action
                actionFilled: cell.status.filled
                maxSlots: cell.model.maxControllers
                yourSlots: cell.model.yourSlots
                otherSlots: cell.model.otherSlots
                slotsBlocked: !cell.moon && cell.model.sessionFailure === "busy"
                sessionText: cell.moon ? cell.moonSession
                             : page.satelliteSessionText(cell.model.maxControllers, cell.model.yourSlots,
                                                         cell.model.otherSlots, cell.model.liveLink)
                pointerText: cell.moon ? qsTranslate("ConnectionsPage", "Mouse control in Desktop Mode")
                             : page.satellitePointerText(cell.model.mouseControlState,
                                                         cell.model.pointerRefused, cell.model.liveLink)
                onCardActivated: page.openPc(cell.model.connectionId, cell.model.label)
                onActionClicked: {
                    if (!cell.moon)
                        page.runSatelliteAction(cell.model);
                    else if (cell.linking || cell.model.liveLink)
                        App.connections.disconnectConnection(cell.model.connectionId);
                    else
                        page.openPc(cell.model.connectionId, cell.model.label);
                }
                onContextMenuRequested: function (menuX, menuY) {
                    pcContextMenu.openFor(card, menuX, menuY, {
                        id: cell.model.connectionId, label: cell.model.label, address: cell.model.ip,
                        kind: cell.model.kind, live: cell.model.liveLink, saved: true, paired: true,
                        connecting: cell.linking || cell.model.linkState === "connecting",
                        needsPairing: !cell.moon && (cell.model.trust === "refused"
                                                     || cell.model.chip === "needsPairing"
                                                     || cell.model.sessionFailure === "authRejected"
                                                     || cell.model.linkState === "stale")
                    });
                }
            }
        }
    }
}
