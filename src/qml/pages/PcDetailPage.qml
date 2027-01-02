// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 PC detail page (D-70, D-66, D-75): inspects a Satellite or Moonlight
// PC, shows dynamic slot occupancy (up to 16 on Satellite, 4 on Moonlight) with
// aggregate privacy ("elsewhere"), mouse control / UIPI refusal status, audio /
// haptic capabilities, Moonlight app picker, and safe Forget confirmation.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: page.detail.exists ? page.detail.label : qsTr("PC")

    property string connectionId: ""
    property var detail: ({ exists: false })
    property var screenSection: ({ visible: false })
    property string pendingCloseAppId: ""
    property string pendingCloseAppName: ""
    property bool pendingCloseAppCurrent: false
    property string pendingForceCloseAppId: ""
    property string pendingForceCloseAppName: ""
    property int streamSettingsRev: 0

    readonly property bool hasPcStreamOverrides: page.streamSettingsRev >= 0
        && page.connectionId.length > 0 && App.streamSettings.hasPcStreamOverrides(page.connectionId)

    ListModel { id: carriedModel }
    ListModel { id: pcAppsModel }

    readonly property bool isMoonlight: page.detail.exists && page.detail.kind === "moonlight"
    readonly property bool satelliteReversePairingActive: !page.isMoonlight
        && page.connectionId.length > 0
        && App.connections.reversePairing.phase === "awaiting"
        && App.connections.reversePairing.serverId === page.connectionId
    readonly property string reversePairingCountdownText: {
        const total = Math.max(0, Number(App.connections.reversePairing.remainingSec || 0));
        const mins = Math.floor(total / 60);
        const secs = total % 60;
        return mins + ":" + (secs < 10 ? "0" : "") + secs;
    }
    readonly property bool moonlightPairingForThisHost: page.isMoonlight
        && App.connections.moonlightPairing.active
        && App.connections.moonlightPairing.host === page.connectionId
    readonly property string trust: String(page.detail.trust
        || (page.detail.paired === true ? "paired"
            : (page.detail.linkState === "stale" ? "refused" : "notPaired")))
    readonly property bool isRefusedSatellite: !page.isMoonlight
        && page.detail.exists === true
        && page.trust === "refused"
    readonly property bool isUnpairedSatellite: !page.isMoonlight
        && page.detail.exists === true
        && page.trust === "notPaired"
    readonly property string headerTitle: page.detail.exists ? page.detail.label : qsTr("PC")
    readonly property string headerSub: {
        if (!page.detail.exists)
            return qsTr("This PC is no longer saved");
        const kindWord = page.isMoonlight
                         ? App.connections.moonlightVendorLabel(page.connectionId)
                         : qsTr("Satellite");
        const addr = page.detail.address || "";
        return addr.length > 0 ? kindWord + " · " + addr : kindWord;
    }
    readonly property string headerDot: {
        if (!page.detail.exists) return "muted";
        if (page.satelliteReversePairingActive || page.moonlightPairingForThisHost) return "warning";
        if (page.detail.sessionFailure && page.detail.sessionFailure.length > 0)
            return page.detail.sessionFailure === "busy" ? "warning" : "error";
        if (page.detail.chip === "driverUnavailable") return page.detail.dotColor;
        if (page.detail.live) return "success";
        if (page.detail.linkState === "connecting" || page.detail.linkState === "unstable") return "warning";
        if (page.isRefusedSatellite || page.detail.linkState === "stale") return "error";
        return "muted";
    }

    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null
    readonly property bool wantsTelemetry: page.detail.live === true
    readonly property bool compactRows: page.availableWidth < Tokens.windowMedium
                                        || Tokens.textScale >= 1.5

    function syncModelByKey(model, keyField, rows) {
        const want = {};
        for (let i = 0; i < rows.length; ++i)
            want[rows[i][keyField]] = true;
        for (let i = model.count - 1; i >= 0; --i) {
            if (!want[model.get(i)[keyField]])
                model.remove(i);
        }
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i];
            let idx = -1;
            for (let j = 0; j < model.count; ++j) {
                if (model.get(j)[keyField] === row[keyField]) { idx = j; break; }
            }
            if (idx < 0) { model.insert(i, row); continue; }
            if (idx !== i) model.move(idx, i, 1);
            const cur = model.get(i);
            for (const k in row) {
                if (cur[k] !== row[k]) model.setProperty(i, k, row[k]);
            }
        }
    }

    function syncCarried() {
        const raw = page.detail.exists ? App.controllers.carriedPads(page.connectionId) : [];
        const rows = [];
        for (let i = 0; i < raw.length; ++i) {
            const p = raw[i];
            rows.push({
                slotId: String(p.slotId || ""),
                padName: String(p.name || ""),
                emulateName: String(p.emulateName || "")
            });
        }
        page.syncModelByKey(carriedModel, "slotId", rows);
    }

    function syncApps() {
        const raw = page.isMoonlight ? App.connections.moonlightApps(page.connectionId) : [];
        const rows = [];
        for (let i = 0; i < raw.length; ++i) {
            const a = raw[i];
            rows.push({ appId: String(a.id || ""), appTitle: String(a.title || "") });
        }
        page.syncModelByKey(pcAppsModel, "appId", rows);
    }

    function refresh(includeApps) {
        page.detail = App.connections.connectionDetail(page.connectionId);
        page.screenSection = page.isMoonlight
                             ? ({ visible: false })
                             : App.play.screenSectionFor(page.connectionId);
        page.syncCarried();
        if (includeApps || !page.isMoonlight)
            page.syncApps();
    }

    function openBindController() {
        if (!page.shellApi)
            return;
        const slotId = App.controllers.defaultUnboundPadSlotId.length > 0
                       ? App.controllers.defaultUnboundPadSlotId : App.controllers.defaultPadSlotId;
        if (slotId && slotId.length > 0) {
            page.shellApi.pushDetail(Qt.resolvedUrl("EditBindingPage.qml"),
                                     qsTr("Add a binding"),
                                     { slotId: slotId, seedHostId: page.connectionId });
        } else {
            page.shellApi.openSetupWizard("");
        }
    }

    function slotsSummaryText() {
        const cap = Math.max(1, page.detail.maxControllers || 4);
        const yours = page.detail.yourSlots || 0;
        const others = page.detail.otherSlots || 0;
        const total = yours + others;
        if (others > 0)
            return qsTr("%1 of %2 slots · %3 yours · %4 elsewhere")
                   .arg(total).arg(cap).arg(yours).arg(others);
        return qsTr("%1 of %2 slots in use").arg(yours).arg(cap);
    }

    Component.onCompleted: {
        page.refresh(true);
        if (page.isMoonlight && page.detail.paired) {
            App.connections.probeMoonlightHost(page.connectionId);
            App.connections.refreshMoonlightApps(page.connectionId);
        } else if (!page.isMoonlight && page.detail.live) {
            App.play.refreshScreenTargets(page.connectionId);
        }
    }

    Component.onDestruction: App.play.cancelPendingPlay(page.connectionId)

    Connections { target: App; function onStateChanged() { page.refresh(false); } }
    Connections {
        target: App.connections
        function onStateChanged() { page.refresh(false); }
        function onDiscoveredChanged() { if (!page.isMoonlight) page.refresh(false); }
        function onMoonlightChanged() { if (!page.detail.exists || page.isMoonlight) page.refresh(true); }
        function onMoonlightAppsChanged(uuid) { if (uuid === page.connectionId && page.isMoonlight) page.syncApps(); }
        function onEditAddressSucceeded(oldConnectionId, newConnectionId) {
            if (oldConnectionId !== page.connectionId)
                return;
            if (newConnectionId && newConnectionId.length > 0)
                page.connectionId = newConnectionId;
            pcDialogs.closeEditAddress();
            page.refresh(true);
            if (page.shellApi)
                page.shellApi.toast(qsTr("Address updated"), "success");
        }
    }
    Connections { target: App.play; function onScreenStateChanged() { if (!page.isMoonlight) page.screenSection = App.play.screenSectionFor(page.connectionId); } }
    Connections { target: App.streamSettings; function onStreamSettingsChanged() { ++page.streamSettingsRev; } }
    Connections { target: App.play.telemetry; function onTelemetryChanged() { if (!page.isMoonlight && page.screenSection.showingHere === true) page.screenSection = App.play.screenSectionFor(page.connectionId); } }
    Connections {
        target: App.diagnostics
        function onTelemetryChanged() { if (page.detail.live === true) page.detail = App.connections.connectionDetail(page.connectionId); }
        function onDiagnosticsHostsChanged() { if (page.detail.exists && !page.isMoonlight) page.detail = App.connections.connectionDetail(page.connectionId); }
    }

    ColumnLayout {
        width: Math.min(parent ? parent.width : 0, Tokens.contentMaxReading)
        spacing: Tokens.sectionGap

        Kit.EmptyState {
            visible: !page.detail.exists
            Layout.fillWidth: true
            glyph: "satellite-off"
            title: qsTr("PC no longer available")
            body: qsTr("This PC was forgotten or removed.")
            actionText: qsTr("Back")
            showAction: true
            onActionRequested: if (page.shellView) page.shellView.pop()
        }

        ColumnLayout {
            visible: page.detail.exists
            Layout.fillWidth: true
            spacing: Tokens.sectionGap

            PcDetailConnectionSection {
                Layout.fillWidth: true
                connectionId: page.connectionId
                detail: page.detail
                screenSection: page.screenSection
                isMoonlight: page.isMoonlight
                compactRows: page.compactRows
                headerDot: page.headerDot
                isUnpairedSatellite: page.isUnpairedSatellite
                satelliteReversePairingActive: page.satelliteReversePairingActive
                reversePairingCountdownText: page.reversePairingCountdownText
                moonlightPairingForThisHost: page.moonlightPairingForThisHost
                shellApi: page.shellApi
                onEditAddressRequested: pcDialogs.openEditAddress()
            }

            // ── Slots & Active Bindings ──────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                GridLayout {
                    Layout.fillWidth: true
                    columns: page.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s2

                    Kit.SectionHeader { glyph: "pad"; label: qsTr("Controller slots"); Layout.fillWidth: true }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTr("+ Bind a controller")
                        Layout.alignment: page.compactRows ? Qt.AlignLeft : Qt.AlignRight
                        onClicked: page.openBindController()
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s6

                            Kit.SlotMeter {
                                Layout.preferredWidth: 88
                                Layout.alignment: Qt.AlignVCenter
                                maxSlots: page.detail.maxControllers || 4
                                yourSlots: page.detail.yourSlots || 0
                                otherSlots: page.detail.otherSlots || 0
                                blocked: page.detail.sessionFailure === "busy"
                            }

                            Label {
                                Layout.fillWidth: true
                                text: page.slotsSummaryText()
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                wrapMode: Text.WordWrap
                            }
                        }

                        Label {
                            visible: carriedModel.count === 0
                            Layout.fillWidth: true
                            text: qsTr("No controllers from this device are bound to this PC yet.")
                            color: Theme.muted; font.pixelSize: Tokens.textDetail; wrapMode: Text.WordWrap
                        }

                        Repeater {
                            model: carriedModel
                            delegate: Kit.RowButton {
                                id: padRow
                                required property string slotId
                                required property string padName
                                required property string emulateName
                                Layout.fillWidth: true
                                title: padRow.padName
                                subtitle: padRow.emulateName.length > 0
                                          ? qsTr("Emulating %1").arg(padRow.emulateName)
                                          : qsTr("Bound to this PC")
                                onClicked: {
                                    if (!page.shellApi)
                                        return;
                                    page.shellApi.pushDetail(Qt.resolvedUrl("EditBindingPage.qml"),
                                                             qsTr("Edit binding"),
                                                             { slotId: padRow.slotId, slotName: padRow.padName });
                                }
                            }
                        }
                    }
                }
            }

            PcDetailScreenSection {
                Layout.fillWidth: true
                connectionId: page.connectionId
                detail: page.detail
                screenSection: page.screenSection
                isMoonlight: page.isMoonlight
                compactRows: page.compactRows
                hasPcStreamOverrides: page.hasPcStreamOverrides
                shellApi: page.shellApi
                onCloseAppRequested: function (appId, appName, isCurrent) {
                    page.pendingCloseAppId = appId;
                    page.pendingCloseAppName = appName;
                    page.pendingCloseAppCurrent = isCurrent;
                    pcDialogs.openCloseApp();
                }
                onForceCloseAppRequested: function (appId, appName) {
                    page.pendingForceCloseAppId = appId;
                    page.pendingForceCloseAppName = appName;
                    pcDialogs.openForceCloseApp();
                }
            }

            PcDetailTelemetryAndAppsSection {
                Layout.fillWidth: true
                connectionId: page.connectionId
                detail: page.detail
                isMoonlight: page.isMoonlight
                compactRows: page.compactRows
                hasPcStreamOverrides: page.hasPcStreamOverrides
                appsModel: pcAppsModel
                shellApi: page.shellApi
            }

            RowLayout {
                visible: Boolean(page.detail.paired)
                Layout.fillWidth: true
                spacing: Tokens.s4

                Item { Layout.fillWidth: true }
                Kit.DishButton {
                    variant: Kit.DishButton.Destructive
                    text: qsTr("Forget PC…")
                    onClicked: {
                        const names = [];
                        for (let i = 0; i < carriedModel.count; ++i)
                            names.push(carriedModel.get(i).padName);
                        pcDialogs.openForget(names);
                    }
                }
            }
        }
    }

    PcDetailDialogs {
        id: pcDialogs
        connectionId: page.connectionId
        detail: page.detail
        screenSection: page.screenSection
        isMoonlight: page.isMoonlight
        pendingCloseAppId: page.pendingCloseAppId
        pendingCloseAppName: page.pendingCloseAppName
        pendingCloseAppCurrent: page.pendingCloseAppCurrent
        pendingForceCloseAppId: page.pendingForceCloseAppId
        pendingForceCloseAppName: page.pendingForceCloseAppName
        onPcForgotten: if (page.shellView) page.shellView.pop()
    }
}
