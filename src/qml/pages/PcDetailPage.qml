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

    // Keyed models updated in place so status/latency/state ticks never
    // destroy and recreate bound-controller rows or Moonlight app delegates.
    ListModel { id: carriedModel }
    ListModel { id: appsModel }

    readonly property bool isMoonlight: page.detail.exists && page.detail.kind === "moonlight"
    readonly property string headerTitle: page.detail.exists ? page.detail.label : qsTr("PC")
    readonly property string headerSub: {
        if (!page.detail.exists)
            return qsTr("This PC is no longer saved");
        const kindWord = page.isMoonlight ? qsTr("Moonlight") : qsTr("Satellite");
        const addr = page.detail.address || "";
        return addr.length > 0 ? kindWord + " · " + addr : kindWord;
    }
    readonly property string headerDot: {
        if (!page.detail.exists)
            return "muted";
        if (page.detail.sessionFailure && page.detail.sessionFailure.length > 0)
            return page.detail.sessionFailure === "busy" ? "warning" : "error";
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
        const raw = page.detail.exists ? App.carriedPads(page.connectionId) : [];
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
        const raw = page.isMoonlight ? App.moonlightApps(page.connectionId) : [];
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
        page.detail = App.connectionDetail(page.connectionId);
        page.syncCarried();
        if (includeApps || !page.isMoonlight)
            page.syncApps();
    }

    Component.onCompleted: {
        page.refresh(true);
        if (page.isMoonlight && page.detail.paired) {
            App.probeMoonlightHost(page.connectionId);
            App.refreshMoonlightApps(page.connectionId);
        }
    }

    Connections {
        target: App
        function onStateChanged() { page.refresh(false); }
        function onMoonlightChanged() {
            if (!page.detail.exists || page.isMoonlight)
                page.refresh(true);
        }
        function onMoonlightAppsChanged(uuid) {
            if (uuid === page.connectionId && page.isMoonlight)
                page.syncApps();
        }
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

                                Kit.StatusDot { token: page.headerDot }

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
                                             && (page.detail.chip === "needsPairing"
                                                 || page.detail.sessionFailure === "authRejected")
                                    text: qsTr("Pair")
                                    onClicked: pairDialog.openFor(page.connectionId, page.detail.label)
                                }
                                Kit.KitButton {
                                    visible: page.isMoonlight && !page.detail.paired
                                    text: qsTr("Pair")
                                    onClicked: moonPairDialog.openFor(page.connectionId, page.detail.label)
                                }
                                Kit.OutlineButton {
                                    visible: !page.isMoonlight && page.detail.live
                                    text: qsTr("Disconnect")
                                    onClicked: App.disconnectConnection(page.connectionId)
                                }
                                Kit.OutlineButton {
                                    visible: page.detail.linkState === "connecting"
                                    text: qsTr("Cancel")
                                    onClicked: App.disconnectConnection(page.connectionId)
                                }
                                Kit.OutlineButton {
                                    visible: !page.isMoonlight && !page.detail.live
                                             && page.detail.linkState !== "connecting"
                                             && page.detail.chip !== "needsPairing"
                                             && page.detail.sessionFailure !== "authRejected"
                                    text: page.detail.sessionFailure === "busy"
                                          ? qsTr("Try again")
                                          : qsTr("Connect")
                                    onClicked: App.reconnectConnection(page.connectionId)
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

            // ── Slots & Bound Controllers ────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.SectionHeader { glyph: "pad"; label: qsTr("Controller slots") }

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
                                font.features: ({ "tnum": 1 })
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
                                    page.shellApi.pushDetail(Qt.resolvedUrl("ControllerPage.qml"),
                                                             padRow.padName,
                                                             { slotId: padRow.slotId,
                                                               slotName: padRow.padName });
                                }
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

                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Refresh apps")
                            onClicked: App.refreshMoonlightApps(page.connectionId)
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Quit running app")
                            onClicked: App.quitMoonlightApp(page.connectionId)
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

                            delegate: Kit.RowButton {
                                id: appRow
                                required property string appId
                                required property string appTitle
                                width: appsList.width
                                title: appRow.appTitle
                                subtitle: appRow.appId === page.detail.appId
                                          ? qsTr("Selected for next session") : ""
                                onClicked: App.setMoonlightApp(page.connectionId,
                                                               appRow.appId,
                                                               appRow.appTitle)
                            }
                        }
                    }
                }
            }

            // ── Danger Zone: Forget PC ───────────────────────────────────────
            RowLayout {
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
        id: forgetConfirm
        property var pads: []
        eyebrow: qsTr("Forget PC")
        heading: qsTr("Forget %1?").arg(page.detail.label || "")
        bodyText: qsTr("Its pairing key is deleted — you’ll need to pair again.")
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
                App.forgetMoonlight(page.connectionId);
            else
                App.forgetConnection(page.connectionId);
            if (page.shellView)
                page.shellView.pop();
        }
    }

    PairingDialog { id: pairDialog }
    MoonlightPairingDialog { id: moonPairDialog }

    function statusSummary() {
        if (page.isMoonlight) {
            if (page.detail.live)
                return qsTr("Streaming via Moonlight");
            if (page.detail.linkState === "connecting")
                return qsTr("Starting Moonlight session…");
            if (!page.detail.paired)
                return qsTr("Not paired");
            return qsTr("Paired and ready");
        }
        if (page.detail.sessionFailure === "busy")
            return qsTr("PC is busy");
        if (page.detail.sessionFailure === "identityChanged")
            return qsTr("Host identity changed");
        if (page.detail.sessionFailure === "versionMismatch")
            return qsTr("Satellite update required");
        if (page.detail.chip === "needsPairing" || page.detail.sessionFailure === "authRejected")
            return qsTr("Pairing required");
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
