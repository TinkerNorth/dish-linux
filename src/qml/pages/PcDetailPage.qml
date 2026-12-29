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

    // Keyed models updated in place so status/latency/state ticks never
    // destroy and recreate bound-controller rows or Moonlight app delegates.
    ListModel { id: carriedModel }
    ListModel { id: appsModel }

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
    readonly property bool isUnpairedSatellite: !page.isMoonlight
        && page.detail.exists === true
        && page.detail.paired !== true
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
        if (!page.detail.exists)
            return "muted";
        if (page.satelliteReversePairingActive || page.moonlightPairingForThisHost)
            return "warning";
        if (page.detail.sessionFailure && page.detail.sessionFailure.length > 0)
            return page.detail.sessionFailure === "busy" ? "warning" : "error";
        if (page.detail.chip === "driverUnavailable")
            return page.detail.dotColor;
        if (page.detail.live)
            return "success";
        if (page.detail.linkState === "connecting" || page.detail.linkState === "unstable")
            return "warning";
        if (page.detail.linkState === "stale")
            return "error";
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
                if (model.get(j)[keyField] === row[keyField]) {
                    idx = j;
                    break;
                }
            }
            if (idx < 0) {
                model.insert(i, row);
                continue;
            }
            if (idx !== i)
                model.move(idx, i, 1);
            const cur = model.get(i);
            for (const k in row) {
                if (cur[k] !== row[k])
                    model.setProperty(i, k, row[k]);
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
            rows.push({
                appId: String(a.id || ""),
                appTitle: String(a.title || "")
            });
        }
        page.syncModelByKey(appsModel, "appId", rows);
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

    function openEditAddressDialog() {
        App.connections.clearEditConnectionAddressState();
        const hostBase = (page.detail.hostname && String(page.detail.hostname).length > 0)
                         ? String(page.detail.hostname)
                         : String(page.detail.address || "");
        const defaultPort = page.isMoonlight ? 47989 : 9443;
        const portVal = Number(page.detail.httpPort || defaultPort);
        const formattedHost = (portVal > 0 && portVal !== defaultPort)
                              ? (hostBase.indexOf(":") >= 0 && hostBase.indexOf("[") < 0
                                 ? "[" + hostBase + "]:" + portVal
                                 : hostBase + ":" + portVal)
                              : hostBase;
        editAddressField.text = formattedHost;
        editNameField.text = String(page.detail.label || "");
        editUdpPortField.text = page.detail.udpPort && Number(page.detail.udpPort) > 0
                                ? String(page.detail.udpPort) : "9876";
        editAddressDialog.open();
        editAddressField.forceActiveFocus();
    }

    function submitEditAddress() {
        if (App.connections.editAddressBusy)
            return;
        let udpVal = 0;
        if (!page.isMoonlight) {
            const rawUdp = editUdpPortField.text.trim();
            if (rawUdp.length > 0) {
                if (!/^[0-9]+$/.test(rawUdp)) {
                    App.connections.editConnectionAddress(page.connectionId, editAddressField.text.trim(),
                                              -1, editNameField.text.trim());
                    return;
                }
                udpVal = parseInt(rawUdp, 10);
                if (udpVal <= 0 || udpVal > 65535) {
                    App.connections.editConnectionAddress(page.connectionId, editAddressField.text.trim(),
                                              -1, editNameField.text.trim());
                    return;
                }
            }
        }
        App.connections.editConnectionAddress(page.connectionId,
                                  editAddressField.text.trim(),
                                  udpVal,
                                  editNameField.text.trim());
    }

    function openBindController() {
        if (!page.shellApi)
            return;
        const slotId = App.controllers.defaultUnboundPadSlotId.length > 0
                       ? App.controllers.defaultUnboundPadSlotId : App.controllers.defaultPadSlotId;
        if (slotId && slotId.length > 0) {
            page.shellApi.pushDetail(Qt.resolvedUrl("EditBindingPage.qml"),
                                     qsTr("Add a binding"),
                                     { slotId: slotId,
                                       seedHostId: page.connectionId });
        } else {
            page.shellApi.openSetupWizard("");
        }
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

    Component.onDestruction: {
        App.play.cancelPendingPlay(page.connectionId);
    }

    Connections { target: App; function onStateChanged() { page.refresh(false); } }
    Connections {
        target: App.connections
        function onDiscoveredChanged() {
            if (!page.isMoonlight)
                page.refresh(false);
        }
        function onMoonlightChanged() {
            if (!page.detail.exists || page.isMoonlight)
                page.refresh(true);
        }
        function onMoonlightAppsChanged(uuid) {
            if (uuid === page.connectionId && page.isMoonlight)
                page.syncApps();
        }
        function onEditAddressSucceeded(oldConnectionId, newConnectionId) {
            if (oldConnectionId !== page.connectionId)
                return;
            if (newConnectionId && newConnectionId.length > 0)
                page.connectionId = newConnectionId;
            editAddressDialog.close();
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

        // Gone-object resilience (D-70)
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

            // ── Status & Identity ────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { glyph: "satellite"; label: qsTr("Connection") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s4

                        GridLayout {
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s3

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s4

                                Kit.StatusMark { token: page.headerDot }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    spacing: Tokens.s1

                                    Label {
                                        Layout.fillWidth: true
                                        text: page.statusSummary()
                                        color: Theme.onSurface
                                        font.pixelSize: Tokens.textBase
                                        font.weight: Font.DemiBold
                                        wrapMode: Text.WordWrap
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        visible: text.length > 0
                                        text: page.identityMetaLine()
                                        color: Theme.muted
                                        font.family: Tokens.monoFamily
                                        font.pixelSize: Tokens.textDetail
                                        elide: Text.ElideMiddle
                                    }
                                }
                            }

                            Flow {
                                spacing: Tokens.s3
                                Layout.fillWidth: page.compactRows
                                Layout.alignment: page.compactRows ? Qt.AlignLeft : Qt.AlignRight

                                Kit.KitButton {
                                    visible: !page.isMoonlight
                                             && (page.isUnpairedSatellite
                                                 || page.satelliteReversePairingActive
                                                 || page.detail.chip === "needsPairing"
                                                 || page.detail.sessionFailure === "authRejected")
                                    text: page.satelliteReversePairingActive
                                          ? qsTr("Show pairing") : qsTr("Pair")
                                    onClicked: {
                                        if (page.shellApi)
                                            page.shellApi.openSatellitePairing(page.connectionId, page.detail.label);
                                    }
                                }
                                Kit.KitButton {
                                    visible: page.isMoonlight && !page.detail.paired
                                    text: page.moonlightPairingForThisHost
                                          ? qsTr("Show pairing") : qsTr("Pair")
                                    onClicked: {
                                        if (page.shellApi)
                                            page.shellApi.openMoonlightPairing(page.connectionId, page.detail.label);
                                    }
                                }
                                Kit.OutlineButton {
                                    visible: (page.detail.address || "").length > 0
                                    text: qsTr("Copy address")
                                    onClicked: {
                                        const addr = String(page.detail.address || "");
                                        const port = Number(page.detail.httpPort || 0);
                                        const defPort = page.isMoonlight ? 47989 : 9879;
                                        const copyText = (port > 0 && port !== defPort)
                                                         ? (addr + ":" + port) : addr;
                                        App.copyToClipboard(copyText);
                                        if (page.shellApi)
                                            page.shellApi.toast(qsTr("Address copied."), "success");
                                    }
                                }
                                Kit.OutlineButton {
                                    visible: page.detail.canEditAddress === true
                                    text: qsTr("Edit address")
                                    onClicked: page.openEditAddressDialog()
                                }
                                Kit.OutlineButton {
                                    visible: !page.isMoonlight && page.detail.live
                                    text: qsTr("Disconnect")
                                    onClicked: App.connections.disconnectConnection(page.connectionId)
                                }
                                Kit.OutlineButton {
                                    visible: !page.isMoonlight && page.detail.live
                                             && Boolean(page.detail.hostSleepAllowed)
                                    text: qsTr("Put PC to sleep")
                                    onClicked: App.connections.putPcToSleep(page.connectionId)
                                }
                                Kit.KitButton {
                                    visible: !page.detail.live && App.connections.canWakePc(page.connectionId)
                                    enabled: !App.connections.isWakingPc(page.connectionId)
                                    text: App.connections.isWakingPc(page.connectionId)
                                          ? qsTr("Waking…") : qsTr("Wake PC")
                                    onClicked: App.connections.wakePc(page.connectionId, "")
                                }
                                Label {
                                    visible: !page.isMoonlight && page.detail.live
                                             && String(page.screenSection.castName || "").length > 0
                                    text: qsTr("The screen stays on %1.")
                                          .arg(String(page.screenSection.castName || ""))
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    Layout.alignment: Qt.AlignVCenter
                                }
                                Kit.OutlineButton {
                                    visible: page.detail.linkState === "connecting"
                                    text: qsTr("Cancel")
                                    onClicked: App.connections.disconnectConnection(page.connectionId)
                                }
                                Kit.OutlineButton {
                                    visible: !page.isMoonlight && !page.detail.live
                                             && !page.isUnpairedSatellite
                                             && !page.satelliteReversePairingActive
                                             && page.detail.linkState !== "connecting"
                                             && page.detail.chip !== "needsPairing"
                                             && page.detail.sessionFailure !== "authRejected"
                                    text: page.detail.sessionFailure === "busy"
                                          ? qsTr("Try again")
                                          : qsTr("Connect")
                                    onClicked: App.connections.reconnectConnection(page.connectionId)
                                }
                            }
                        }

                        // Active Path B pairing banner (D-96 pairing continuity): keeps the
                        // live 4-digit code and 1 Hz m:ss countdown visible on PcDetailPage.
                        Kit.Callout {
                            id: activePairingBanner
                            objectName: "pcDetailActivePairingBanner"
                            Layout.fillWidth: true
                            visible: page.satelliteReversePairingActive
                            tone: Kit.Callout.Info
                            text: qsTr("Pairing in progress · Code %1 · %2")
                                  .arg(App.connections.reversePairing.pin)
                                  .arg(page.reversePairingCountdownText)

                            Kit.OutlineButton {
                                objectName: "pcDetailShowPairingButton"
                                size: Kit.DishButton.Small
                                text: qsTr("Show pairing")
                                onClicked: {
                                    if (page.shellApi)
                                        page.shellApi.openSatellitePairing(page.connectionId, page.detail.label);
                                }
                            }
                        }

                        // Active Moonlight pairing banner when the modal is minimized/closed
                        Kit.Callout {
                            id: activeMoonlightPairingBanner
                            objectName: "pcDetailMoonlightPairingBanner"
                            Layout.fillWidth: true
                            visible: page.moonlightPairingForThisHost
                                     && !(page.shellApi && page.shellApi.pairingDialogOpen)
                            tone: Kit.Callout.Info
                            text: qsTr("Enter PIN %1 on your Moonlight host")
                                  .arg(App.connections.moonlightPairing.pin)

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: qsTr("Show pairing")
                                onClicked: {
                                    if (page.shellApi)
                                        page.shellApi.openMoonlightPairing(page.connectionId, page.detail.label);
                                }
                            }
                        }

                        // HTTP 503 busy banner (P24)
                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: page.detail.sessionFailure === "busy"
                            tone: Kit.Callout.Warning
                            text: qsTr("This PC is busy right now (all slots or session capacity are in use). Wait a moment and try again.")
                        }

                        // Protocol version mismatch / update guidance (P23)
                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: page.detail.sessionFailure === "versionMismatch"
                                     || page.detail.compat === "tooOld"
                                     || page.detail.compat === "tooNew"
                            tone: Kit.Callout.Error
                            text: qsTr("This PC’s Satellite protocol doesn’t match Dish (protocol v%1). Update Satellite on the PC and Dish here, then reconnect.")
                                  .arg(App.protocolVersion)
                        }

                        // Identity changed warning
                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: page.detail.sessionFailure === "identityChanged"
                            tone: Kit.Callout.Error
                            text: qsTr("This PC’s security identity changed. If Satellite was reinstalled, forget this PC below and pair again.")
                        }

                        // Pointer refused by elevated window (MSG_POINTER_REFUSED)
                        Kit.Callout {
                            Layout.fillWidth: true
                            visible: page.detail.pointerRefused === true
                            tone: Kit.Callout.Warning
                            text: qsTr("Mouse control is paused while an elevated (administrator) window has focus on this PC.")
                        }
                    }
                }
            }

            // ── Slots & Active Bindings ──────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                GridLayout {
                    Layout.fillWidth: true
                    columns: page.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s2

                    Kit.SectionHeader {
                        glyph: "pad"
                        label: qsTr("Controller slots")
                        Layout.fillWidth: true
                    }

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
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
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
                                                             { slotId: padRow.slotId,
                                                               slotName: padRow.padName });
                                }
                            }
                        }
                    }
                }
            }

            // ── Live Connection Telemetry (compact leaf block when live) ─────
            ColumnLayout {
                visible: page.detail.live === true
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Live telemetry") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        GridLayout {
                            visible: !page.isMoonlight
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Latency")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: page.detail.latencyText && String(page.detail.latencyText).length > 0
                                      ? String(page.detail.latencyText)
                                      : qsTr("Measuring…")
                                color: Theme.muted
                                font: Tokens.monoTabularFont
                            }
                        }

                        GridLayout {
                            visible: !page.isMoonlight
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Protocol")
                                color: Theme.muted
                                font.pixelSize: Tokens.textBase
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: page.detail.settledProtocolVersion && Number(page.detail.settledProtocolVersion) > 0
                                      ? qsTr("v%1").arg(page.detail.settledProtocolVersion)
                                      : qsTr("Unknown")
                                color: Theme.onSurface
                                font.family: Tokens.monoFamily
                                font.pixelSize: Tokens.textDetail
                            }
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Backend")
                                color: Theme.muted
                                font.pixelSize: Tokens.textBase
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: {
                                    const hasName = page.detail.backendId
                                                    && String(page.detail.backendId).length > 0;
                                    const name = hasName
                                                 ? String(page.detail.backendId)
                                                 : (page.isMoonlight
                                                    ? App.connections.moonlightVendorLabel(page.connectionId)
                                                    : qsTr("Unknown"));
                                    if (!page.isMoonlight && page.detail.backendAvailable !== undefined) {
                                        if (Number(page.detail.backendAvailable) === 1)
                                            return hasName ? qsTr("%1 · Ready").arg(name) : qsTr("Ready");
                                        if (Number(page.detail.backendAvailable) === 0)
                                            return hasName ? qsTr("%1 · Unavailable").arg(name)
                                                           : qsTr("Unavailable");
                                    }
                                    return name;
                                }
                                color: Theme.onSurface
                                font.family: Tokens.monoFamily
                                font.pixelSize: Tokens.textDetail
                            }
                        }

                        GridLayout {
                            visible: !page.isMoonlight
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Session counters")
                                color: Theme.muted
                                font.pixelSize: Tokens.textBase
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: page.telemetryCountersText()
                                color: Theme.onSurface
                                font: Tokens.monoTabularFont
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }
            }

            // ── Screen and sound (D-91, Satellite PCs only) ──────────────────
            ColumnLayout {
                visible: !page.isMoonlight && page.screenSection.visible === true
                Layout.fillWidth: true
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s3
                    Kit.SectionHeader {
                        glyph: "tv"
                        label: qsTr("Screen and sound")
                        Layout.fillWidth: true
                    }
                    Kit.CapabilityChip {
                        visible: page.hasPcStreamOverrides
                        text: qsTr("Custom")
                        tone: Kit.CapabilityChip.Ok
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTr("Stream quality")
                        onClicked: if (page.shellApi) page.shellApi.openPcStreamSettings(page.connectionId, page.detail.label)
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTr("All apps")
                        onClicked: if (page.shellApi) page.shellApi.openAppLibrary(page.connectionId, page.detail.label, false)
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s4

                        // 1. Screen permission / status row
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            GridLayout {
                                Layout.fillWidth: true
                                columns: page.compactRows ? 1 : 2
                                columnSpacing: Tokens.s4
                                rowSpacing: Tokens.s1

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Screen")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                }
                                Label {
                                    Layout.fillWidth: page.compactRows
                                    text: String(page.screenSection.screenWord || "")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                }
                            }

                            Label {
                                visible: String(page.screenSection.screenHint || "").length > 0
                                Layout.fillWidth: true
                                text: String(page.screenSection.screenHint || "")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }

                            RowLayout {
                                visible: String(page.screenSection.statusText || "").length > 0
                                Layout.fillWidth: true
                                spacing: Tokens.s2

                                Kit.StatusDot {
                                    token: String(page.screenSection.statusTone || "muted")
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: String(page.screenSection.statusText || "")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textDetail
                                }
                            }
                        }

                        // 2. Apps list (live when Allowed, remembered when disconnected)
                        ColumnLayout {
                            visible: (page.screenSection.apps || []).length > 0
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Label {
                                text: qsTr("Apps")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                font.weight: Font.DemiBold
                            }

                            Repeater {
                                model: page.screenSection.apps || []
                                delegate: Rectangle {
                                    id: screenAppRow
                                    required property var modelData
                                    readonly property bool isSelected: Boolean(screenAppRow.modelData.selected)
                                    Layout.fillWidth: true
                                    implicitHeight: Math.max(Tokens.minTouch, appRowLayout.implicitHeight + Tokens.s3)
                                    radius: Tokens.radiusButton
                                    color: screenAppRow.isSelected ? Theme.primaryFill : Theme.surfaceDim

                                    Rectangle {
                                        visible: screenAppRow.isSelected
                                        width: 3
                                        height: 16
                                        radius: Tokens.radiusBar
                                        color: Theme.primary
                                        anchors.left: parent.left
                                        anchors.leftMargin: Tokens.s1
                                        anchors.verticalCenter: parent.verticalCenter
                                    }

                                    RowLayout {
                                        id: appRowLayout
                                        anchors.fill: parent
                                        anchors.leftMargin: Tokens.s4
                                        anchors.rightMargin: Tokens.s3
                                        spacing: Tokens.s3

                                        Kit.BrandGlyph {
                                            Layout.preferredWidth: Tokens.glyphSm
                                            Layout.preferredHeight: Tokens.glyphSm
                                            glyph: String(screenAppRow.modelData.glyph || "app")
                                            tintColor: screenAppRow.isSelected ? Theme.onPrimaryFill : Theme.glyph
                                        }

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            spacing: Tokens.s0

                                            Label {
                                                Layout.fillWidth: true
                                                text: String(screenAppRow.modelData.name || "")
                                                color: screenAppRow.isSelected ? Theme.onPrimaryFill : Theme.onSurface
                                                font.pixelSize: Tokens.textBase
                                                font.weight: screenAppRow.isSelected ? Font.DemiBold : Font.Normal
                                                elide: Text.ElideRight
                                            }
                                            Label {
                                                visible: Boolean(screenAppRow.modelData.stillRunning)
                                                         || Boolean(screenAppRow.modelData.closing)
                                                         || Boolean(screenAppRow.modelData.running)
                                                text: Boolean(screenAppRow.modelData.stillRunning)
                                                      ? qsTr("%1 is still running.")
                                                            .arg(String(screenAppRow.modelData.name || ""))
                                                      : (Boolean(screenAppRow.modelData.closing)
                                                         ? qsTr("Closing…") : qsTr("Running"))
                                                color: screenAppRow.isSelected
                                                       ? Theme.onPrimaryFill
                                                       : (Boolean(screenAppRow.modelData.stillRunning)
                                                          ? Theme.warning : Theme.success)
                                                font.pixelSize: Tokens.textDetail
                                            }
                                        }

                                        Kit.DishButton {
                                            visible: Boolean(screenAppRow.modelData.canForceClose)
                                            variant: Kit.DishButton.Destructive
                                            size: Kit.DishButton.Small
                                            text: qsTr("Force close")
                                            onClicked: {
                                                page.pendingForceCloseAppId = String(screenAppRow.modelData.appId || "");
                                                page.pendingForceCloseAppName = String(screenAppRow.modelData.name || "");
                                                forceCloseAppConfirm.open();
                                            }
                                        }

                                        Kit.OutlineButton {
                                            visible: Boolean(screenAppRow.modelData.canClose)
                                                     && !Boolean(screenAppRow.modelData.canForceClose)
                                            size: Kit.DishButton.Small
                                            text: qsTr("Close")
                                            onClicked: {
                                                page.pendingCloseAppId = String(screenAppRow.modelData.appId || "");
                                                page.pendingCloseAppName = String(screenAppRow.modelData.name || "");
                                                page.pendingCloseAppCurrent = screenAppRow.isSelected;
                                                closeAppConfirm.open();
                                            }
                                        }

                                        Kit.OutlineButton {
                                            size: Kit.DishButton.Small
                                            text: {
                                                const cta = String(page.screenSection.primaryCta || "play");
                                                if (cta === "returnToStream")
                                                    return qsTr("Return to stream");
                                                if (cta === "joinStream")
                                                    return qsTr("Join stream");
                                                return qsTr("Play");
                                            }
                                            enabled: page.screenSection.tilesEnabled === true
                                            onClicked: {
                                                const aid = String(screenAppRow.modelData.appId || "");
                                                if (App.play.supportsMultiStream(page.connectionId)
                                                    && Boolean(page.screenSection.hasOtherViewer)
                                                    && page.shellApi) {
                                                    page.shellApi.openMultiStreamJoin(
                                                        page.connectionId, page.detail.label, aid);
                                                } else {
                                                    App.play.playScreenApp(page.connectionId, aid);
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // 3. Show on selector (when Allowed)
                        ColumnLayout {
                            visible: page.screenSection.allowed === true
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Tokens.s3

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Show on")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    font.weight: Font.DemiBold
                                }

                                Kit.OutlineButton {
                                    size: Kit.DishButton.Small
                                    text: qsTr("Choose TV…")
                                    onClicked: {
                                        if (page.shellApi) {
                                            page.shellApi.openPlayDestinationSheet(
                                                page.connectionId, page.detail.label,
                                                String(page.screenSection.currentShowOn || "this_device"),
                                                true);
                                        }
                                    }
                                }
                            }

                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2

                                Kit.DishButton {
                                    size: Kit.DishButton.Small
                                    variant: String(page.screenSection.currentShowOn || "none") === "none"
                                             ? Kit.DishButton.Primary : Kit.DishButton.Outline
                                    text: qsTr("Off")
                                    onClicked: App.play.stopScreen(page.connectionId)
                                }

                                Kit.DishButton {
                                    size: Kit.DishButton.Small
                                    variant: String(page.screenSection.currentShowOn || "") === "self"
                                             ? Kit.DishButton.Primary : Kit.DishButton.Outline
                                    text: qsTr("This PC")
                                    onClicked: {
                                        const ms = page.screenSection.multiStream || {};
                                        if (page.screenSection.supportsMultiStream === true
                                            && Boolean(ms.hasOtherViewer)
                                            && page.shellApi
                                            && typeof page.shellApi.openMultiStreamJoin === "function") {
                                            page.shellApi.openMultiStreamJoin(
                                                page.connectionId,
                                                String(page.detail.label || ""), "");
                                        } else {
                                            App.play.showScreenHere(page.connectionId);
                                        }
                                    }
                                }

                                Repeater {
                                    model: page.screenSection.targets || []
                                    delegate: Kit.DishButton {
                                        id: tvBtn
                                        required property var modelData
                                        size: Kit.DishButton.Small
                                        variant: String(page.screenSection.currentShowOn || "")
                                                 === String(tvBtn.modelData.id || "")
                                                 ? Kit.DishButton.Primary : Kit.DishButton.Outline
                                        text: String(tvBtn.modelData.name || "")
                                        onClicked: App.play.showScreenOn(
                                                       page.connectionId,
                                                       String(tvBtn.modelData.id || ""))
                                    }
                                }

                                Label {
                                    visible: String(page.screenSection.currentShowOn || "") === "other"
                                    text: qsTr("On another device")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textDetail
                                    verticalAlignment: Text.AlignVCenter
                                }

                                Label {
                                    visible: page.screenSection.scanningTargets !== true
                                             && (page.screenSection.targets || []).length === 0
                                    text: qsTr("No TVs found")
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }

                        // 4. Sound route selector (when Allowed)
                        ColumnLayout {
                            visible: page.screenSection.allowed === true
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Label {
                                text: qsTr("Sound")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                font.weight: Font.DemiBold
                            }

                            Label {
                                visible: page.screenSection.soundSupported !== true
                                Layout.fillWidth: true
                                text: qsTr("Sound not supported · Open Settings in Satellite on the PC to see why.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }

                            Flow {
                                visible: page.screenSection.soundSupported === true
                                Layout.fillWidth: true
                                spacing: Tokens.s2

                                Kit.DishButton {
                                    size: Kit.DishButton.Small
                                    variant: String(page.screenSection.currentSound || "picture") === "picture"
                                             ? Kit.DishButton.Primary : Kit.DishButton.Outline
                                    text: qsTr("With the screen")
                                    onClicked: App.play.setScreenSoundRoute(page.connectionId, "picture")
                                }

                                Kit.DishButton {
                                    visible: page.screenSection.offerSoundHere === true
                                    size: Kit.DishButton.Small
                                    variant: String(page.screenSection.currentSound || "") === "self"
                                             ? Kit.DishButton.Primary : Kit.DishButton.Outline
                                    text: qsTr("This PC")
                                    onClicked: App.play.setScreenSoundRoute(page.connectionId, "self")
                                }

                                Kit.DishButton {
                                    visible: page.screenSection.offerSoundOff === true
                                    size: Kit.DishButton.Small
                                    variant: String(page.screenSection.currentSound || "") === "none"
                                             ? Kit.DishButton.Primary : Kit.DishButton.Outline
                                    text: qsTr("Off")
                                    onClicked: App.play.setScreenSoundRoute(page.connectionId, "none")
                                }

                                Label {
                                    visible: String(page.screenSection.currentSound || "") === "other"
                                    text: qsTr("On another device")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textDetail
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }

                        // 5. Host pipeline (D-95, read-only; omitted on older Satellites)
                        ColumnLayout {
                            visible: page.screenSection.allowed === true
                                     && page.screenSection.hostPipelineVisible === true
                                     && page.hostPipelineSummary().length > 0
                            Layout.fillWidth: true
                            spacing: Tokens.s1

                            GridLayout {
                                Layout.fillWidth: true
                                columns: page.compactRows ? 1 : 2
                                columnSpacing: Tokens.s4
                                rowSpacing: Tokens.s1

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Host pipeline")
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                }
                                Label {
                                    Layout.fillWidth: page.compactRows
                                    text: page.hostPipelineSummary()
                                    color: Theme.muted
                                    font.pixelSize: Tokens.textDetail
                                    wrapMode: Text.WordWrap
                                }
                            }

                            Label {
                                visible: page.screenSection.hostPipelineSoftwareEncoder === true
                                Layout.fillWidth: true
                                text: qsTr("Using software encoding on the PC.")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }

                        // 6. Picture stats while showing locally
                        GridLayout {
                            visible: page.screenSection.showingHere === true
                                     && String(page.screenSection.pictureStats || "").length > 0
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Picture")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: String(page.screenSection.pictureStats || "")
                                color: Theme.muted
                                font: Tokens.monoTabularFont
                            }
                        }
                    }
                }
            }

            // ── Host Capabilities ────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { label: qsTr("Host capabilities") }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        GridLayout {
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Mouse control")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                wrapMode: Text.WordWrap
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: page.mouseCapabilityText()
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }

                        GridLayout {
                            visible: !page.isMoonlight
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Controller audio (mic & speaker)")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                wrapMode: Text.WordWrap
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: (page.detail.hostMicAvailable || page.detail.hostSpeakerAvailable)
                                      ? qsTr("Supported")
                                      : qsTr("Not advertised")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }

                        GridLayout {
                            visible: !page.isMoonlight
                            Layout.fillWidth: true
                            columns: page.compactRows ? 1 : 2
                            columnSpacing: Tokens.s4
                            rowSpacing: Tokens.s1
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Haptic audio")
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                wrapMode: Text.WordWrap
                            }
                            Label {
                                Layout.fillWidth: page.compactRows
                                text: page.detail.hapticAudioAvailable
                                      ? qsTr("Supported")
                                      : qsTr("Not advertised")
                                color: Theme.muted
                                font.pixelSize: Tokens.textDetail
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }
            }

            // ── Moonlight Apps (Moonlight PCs only) ──────────────────────────
            ColumnLayout {
                visible: page.isMoonlight && page.detail.paired
                Layout.fillWidth: true
                spacing: Tokens.s4

                GridLayout {
                    Layout.fillWidth: true
                    columns: page.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s3

                    Kit.SectionHeader {
                        label: qsTr("Moonlight app")
                        Layout.fillWidth: true
                    }
                    Flow {
                        spacing: Tokens.s3
                        Layout.fillWidth: page.compactRows
                        Layout.alignment: page.compactRows ? Qt.AlignLeft : Qt.AlignRight

                        Kit.CapabilityChip {
                            visible: page.hasPcStreamOverrides
                            text: qsTr("Custom")
                            tone: Kit.CapabilityChip.Ok
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Stream quality")
                            onClicked: if (page.shellApi) page.shellApi.openPcStreamSettings(page.connectionId, page.detail.label)
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("All apps")
                            onClicked: if (page.shellApi) page.shellApi.openAppLibrary(page.connectionId, page.detail.label, true)
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Refresh apps")
                            onClicked: App.connections.refreshMoonlightApps(page.connectionId)
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            visible: Boolean(page.detail.appName && page.detail.appName.length > 0)
                            text: qsTr("Quit running app")
                            onClicked: App.connections.quitMoonlightApp(page.connectionId)
                        }
                    }
                }

                Kit.Card {
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Tokens.s3

                        Label {
                            Layout.fillWidth: true
                            text: page.detail.appName && page.detail.appName.length > 0
                                  ? qsTr("Selected app: %1").arg(page.detail.appName)
                                  : qsTr("No app selected yet.")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                        }

                        ListView {
                            id: appsList
                            visible: appsModel.count > 0
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.min(appsList.contentHeight,
                                                             Tokens.cardWidth)
                            clip: true
                            spacing: Tokens.s2
                            boundsBehavior: Flickable.StopAtBounds
                            model: appsModel
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                            delegate: RowLayout {
                                id: appRow
                                required property string appId
                                required property string appTitle
                                width: appsList.width
                                spacing: Tokens.s2

                                Kit.RowButton {
                                    Layout.fillWidth: true
                                    title: appRow.appTitle
                                    subtitle: appRow.appId === page.detail.appId
                                              ? qsTr("Selected for next session") : ""
                                    onClicked: App.connections.setMoonlightApp(page.connectionId,
                                                                   appRow.appId,
                                                                   appRow.appTitle)
                                }
                                Kit.KitButton {
                                    size: Kit.DishButton.Small
                                    text: qsTr("Play")
                                    onClicked: App.play.playMoonlightApp(page.connectionId,
                                                                    appRow.appId,
                                                                    appRow.appTitle)
                                }
                            }
                        }
                    }
                }
            }

            // ── Danger Zone: Forget PC ───────────────────────────────────────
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
                        forgetConfirm.pads = names;
                        forgetConfirm.open();
                    }
                }
            }
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        eyebrow: qsTr("Screen and sound")
        heading: qsTr("Close %1?").arg(page.pendingCloseAppName)
        bodyText: {
            const ms = page.screenSection.multiStream || {};
            const vc = Number(ms.activeViewerCount || 0);
            if (vc > 1)
                return qsTr("Closes %1 for all %n viewers. Unsaved progress may be lost.", "", vc)
                    .arg(page.pendingCloseAppName);
            return qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
                   + (page.pendingCloseAppCurrent
                      ? "\n" + qsTr("The picture stops on every device when it has closed.")
                      : "");
        }
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (page.pendingCloseAppId.length > 0)
                App.play.closeScreenApp(page.connectionId, page.pendingCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseAppConfirm
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(page.pendingForceCloseAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(page.pendingForceCloseAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseAppConfirm.close();
            if (page.pendingForceCloseAppId.length > 0)
                App.play.forceCloseScreenApp(page.connectionId, page.pendingForceCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forgetConfirm
        property var pads: []
        eyebrow: qsTr("Forget PC")
        heading: qsTr("Forget %1?").arg(page.detail.label || "")
        bodyText: qsTr("Its pairing key is deleted. You’ll need to pair again.")
                  + (!page.isMoonlight && page.screenSection.castSentBySelf === true
                     && String(page.screenSection.castName || "").length > 0
                     ? "\n" + qsTr("Also stops the screen on %1.")
                              .arg(String(page.screenSection.castName || ""))
                     : "")
                  + (forgetConfirm.pads.length > 0
                     ? "\n" + qsTr("%n binding(s) ride on this PC and will be removed:", "", forgetConfirm.pads.length)
                     : "")
        bulletLines: forgetConfirm.pads
        acceptText: qsTr("Forget")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forgetConfirm.close();
            if (page.isMoonlight)
                App.connections.forgetMoonlight(page.connectionId);
            else
                App.connections.forgetConnection(page.connectionId);
            if (page.shellView)
                page.shellView.pop();
        }
    }

    Kit.ContentDialog {
        id: editAddressDialog
        eyebrow: qsTr("Connection")
        heading: qsTr("Edit address")
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: App.connections.cancelEditConnectionAddress()

        ColumnLayout {
            width: parent ? parent.width : 0
            spacing: Tokens.s4

            Kit.ErrorBanner {
                Layout.fillWidth: true
                text: App.connections.editAddressError
                showRetry: false
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Label {
                    text: qsTr("Address or hostname")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                }

                Kit.KitTextField {
                    id: editAddressField
                    Layout.fillWidth: true
                    placeholderText: page.isMoonlight
                                     ? qsTr("e.g. 192.168.1.40 or desktop.local")
                                     : qsTr("e.g. 192.168.1.40 or gaming-pc.ts.net")
                    enabled: !App.connections.editAddressBusy
                    onAccepted: page.submitEditAddress()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s2

                Label {
                    text: qsTr("Display name")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                }

                Kit.KitTextField {
                    id: editNameField
                    Layout.fillWidth: true
                    placeholderText: qsTr("Optional")
                    enabled: !App.connections.editAddressBusy
                    onAccepted: page.submitEditAddress()
                }
            }

            ColumnLayout {
                visible: !page.isMoonlight
                Layout.fillWidth: true
                spacing: Tokens.s2

                Label {
                    text: qsTr("UDP port")
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                }

                Kit.KitTextField {
                    id: editUdpPortField
                    Layout.fillWidth: true
                    placeholderText: qsTr("9876")
                    enabled: !App.connections.editAddressBusy
                    onAccepted: page.submitEditAddress()
                }
            }

            Kit.DishProgressBar {
                visible: App.connections.editAddressBusy
                indeterminate: true
                Layout.fillWidth: true
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                Item { Layout.fillWidth: true }

                Kit.OutlineButton {
                    text: qsTr("Cancel")
                    onClicked: editAddressDialog.close()
                }

                Kit.KitButton {
                    text: App.connections.editAddressBusy ? qsTr("Saving…") : qsTr("Save")
                    enabled: !App.connections.editAddressBusy && editAddressField.text.trim().length > 0
                    onClicked: page.submitEditAddress()
                }
            }
        }
    }

    function statusSummary() {
        if (page.isMoonlight) {
            if (page.detail.live)
                return qsTr("Streaming via Moonlight");
            if (page.detail.linkState === "connecting")
                return qsTr("Starting Moonlight session…");
            if (page.moonlightPairingForThisHost)
                return qsTr("Pairing in progress");
            if (!page.detail.paired)
                return qsTr("Not paired");
            return qsTr("Paired and ready");
        }
        if (page.satelliteReversePairingActive)
            return qsTr("Pairing in progress");
        if (page.detail.sessionFailure === "busy")
            return qsTr("PC is busy");
        if (page.detail.sessionFailure === "identityChanged")
            return qsTr("Host identity changed");
        if (page.detail.sessionFailure === "versionMismatch")
            return qsTr("Satellite update required");
        if (page.isUnpairedSatellite)
            return qsTr("Found on network · Not paired");
        if (page.detail.chip === "needsPairing" || page.detail.sessionFailure === "authRejected")
            return qsTr("Pairing required");
        if (page.detail.chip === "driverUnavailable")
            return qsTranslate("ConnectionsPage", "Driver unavailable");
        if (page.detail.live)
            return page.detail.latencyText && page.detail.latencyText.length > 0
                   ? qsTr("Connected · %1").arg(page.detail.latencyText)
                   : qsTr("Connected");
        if (page.detail.linkState === "connecting")
            return qsTr("Connecting…");
        if (page.detail.linkState === "stale")
            return qsTr("Disconnected");
        return qsTr("Offline");
    }

    function identityMetaLine() {
        let parts = [];
        if (page.detail.address)
            parts.push(page.detail.address);
        if (page.detail.serverVersion && page.detail.serverVersion.length > 0)
            parts.push(qsTr("Satellite %1").arg(page.detail.serverVersion));
        if (page.detail.settledProtocolVersion && page.detail.settledProtocolVersion > 0)
            parts.push(qsTr("Protocol v%1").arg(page.detail.settledProtocolVersion));
        if (page.detail.backendId && page.detail.backendId.length > 0)
            parts.push(page.detail.backendId);
        return parts.join(" · ");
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

    function telemetryCountersText() {
        const parts = [];
        const active = page.detail.activeControllers !== undefined
                       ? Number(page.detail.activeControllers) : -1;
        if (active >= 0)
            parts.push(qsTr("%n active", "", active));
        const missed = page.detail.missedAcks !== undefined
                       ? Number(page.detail.missedAcks) : 0;
        parts.push(qsTr("%n missed ack(s)", "", missed));
        const applied = page.detail.appliedEpoch !== undefined
                        ? Number(page.detail.appliedEpoch) : -1;
        const hostEp = page.detail.hostEpoch !== undefined
                       ? Number(page.detail.hostEpoch) : -1;
        if (applied >= 0 && hostEp >= 0)
            parts.push(qsTr("epoch %1/%2").arg(applied).arg(hostEp));
        return parts.join(" · ");
    }

    function hostPipelineSummary() {
        const parts = [];
        const disp = String(page.screenSection.hostPipelineDisplay || "");
        if (disp === "virtualDisplay")
            parts.push(qsTr("Virtual display"));
        else if (disp === "physicalMonitor")
            parts.push(qsTr("Physical monitor"));
        const hdr = String(page.screenSection.hostPipelineHdr || "");
        if (hdr === "hdr10")
            parts.push(qsTr("HDR10"));
        else if (hdr === "sdr")
            parts.push(qsTr("SDR"));
        const snd = String(page.screenSection.hostPipelineSound || "");
        if (snd === "virtualSound")
            parts.push(qsTr("Virtual sound"));
        else if (snd === "sharedSpeakers")
            parts.push(qsTr("Shared speakers"));
        return parts.join(" · ");
    }

    function mouseCapabilityText() {
        if (page.isMoonlight)
            return qsTr("Not supported on Moonlight");
        if (page.detail.pointerRefused)
            return qsTr("Paused (elevated window)");
        if (page.detail.mouseControlState === "granted")
            return qsTr("Allowed on this PC");
        if (page.detail.mouseControlState === "disabledByHost")
            return qsTr("Turned off on this PC");
        if (page.detail.mouseControlState === "notSupported")
            return qsTr("Not supported by this Satellite");
        return qsTr("Connect to check");
    }
}
