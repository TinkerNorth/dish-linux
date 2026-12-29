// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Diagnostics: what the app sees right now. Each satellite session's own account
// of itself, each controller from its path down to the wire, and the flight
// recorder. Read-only: every figure is one the rest of the app already acts on,
// not a second measurement, and the words come from the tokens App vends.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

Kit.Page {
    id: page
    title: qsTr("Diagnostics")

    readonly property string headerTitle: qsTr("Diagnostics")

    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null

    readonly property int keyColumn: Math.round(150 * Math.min(Tokens.textScale, 1.5))
    readonly property bool compactRows: page.availableWidth < Tokens.windowMedium
                                        || Tokens.textScale >= 1.5
    readonly property int shownEvents: 30

    ControllerDbVocabulary { id: dbWords }
    LinkVocabulary { id: linkWords }

    readonly property bool wantsTelemetry: true

    property int hostRevision: 0
    property int stateRevision: 0
    property int recordRevision: 0
    property int dbRevision: 0
    property int logRevision: 0

    ListModel { id: databaseLinesModel }

    function syncFactModel(model, lines) {
        for (let i = 0; i < lines.length; ++i) {
            const key = lines[i].key;
            const value = lines[i].value;
            if (i < model.count) {
                const cur = model.get(i);
                if (cur.factKey !== key)
                    model.set(i, { factKey: key, factValue: value });
                else if (cur.factValue !== value)
                    model.setProperty(i, "factValue", value);
            } else {
                model.append({ factKey: key, factValue: value });
            }
        }
        while (model.count > lines.length)
            model.remove(model.count - 1);
    }

    function syncDatabaseLines() {
        page.syncFactModel(databaseLinesModel, page.databaseLines(App.diagnostics.controllerDb));
    }

    Component.onCompleted: {
        App.setup.refreshBluetoothState();
        page.syncDatabaseLines();
    }

    Connections {
        target: App.diagnostics
        function onTelemetryChanged() { page.recordRevision += 1; }
        function onDiagnosticsHostsChanged() { page.hostRevision += 1; }
        function onDiagnosticsLogChanged() { page.logRevision += 1; }
        function onTestOutcomesChanged() { page.stateRevision += 1; }
        function onControllerDbChanged() {
            page.dbRevision += 1;
            page.syncDatabaseLines();
        }
    }
    Connections { target: App; function onStateChanged() { page.stateRevision += 1; } }

    readonly property var events: page.logRevision >= 0 ? App.diagnostics.diagnosticsLog() : []
    readonly property var recentEvents: page.events.slice(-page.shownEvents).reverse()

    function openInspector(slotId, slotName) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("InputInspectorPage.qml"),
                                 qsTr("Controller inspector"),
                                 { slotId: slotId, slotName: slotName });
    }

    function databaseLines(db) {
        const active = db.source === "cache"
            ? qsTr("%1 · downloaded").arg(qsTr("v%1").arg(db.activeVersion))
            : qsTr("%1 · bundled").arg(qsTr("v%1").arg(db.activeVersion));
        const checked = db.lastCheckAtMs > 0
            ? qsTr("%1 · %2").arg(Qt.formatDateTime(new Date(db.lastCheckAtMs), Locale.ShortFormat))
                             .arg(dbWords.resultText(db.lastCheckResult))
            : qsTr("never");
        return [
            { "key": qsTr("In use"), "value": active },
            { "key": qsTr("Bundled"), "value": qsTr("v%1").arg(db.bundledVersion) },
            { "key": qsTr("Last check"), "value": db.checking ? qsTr("checking…") : checked }
        ];
    }

    function summaryText() {
        const db = App.diagnostics.controllerDb;
        const lines = [qsTr("Dish %1 on %2").arg(App.appVersion).arg(App.diagnostics.machineModel),
                       App.diagnostics.osVersion,
                       qsTr("Controller database: %1").arg(page.databaseLines(db)[0].value)];
        const pads = App.diagnostics.diagnosticsControllers();
        for (let i = 0; i < pads.length; ++i) {
            const recordWord = pads[i].recordId.length > 0
                ? pads[i].recordId + " · " + controllersSection.chipText(pads[i].chip)
                : qsTr("no record");
            lines.push(qsTr("%1: %2 · %3").arg(pads[i].name).arg(recordWord)
                                          .arg(controllersSection.transportText(pads[i])));
        }
        const hosts = App.diagnostics.diagnosticsHosts();
        for (let h = 0; h < hosts.length; ++h) {
            lines.push(qsTr("Host %1: %2").arg(h + 1).arg(linkWords.chipText(hosts[h].chip)));
        }
        lines.push("");
        lines.push(qsTr("The attached file holds this page and its log, each controller's input and output counts, Dish's own view of each session and what each Satellite says about it; it never holds pairing keys, certificate fingerprints, IP addresses, Wi-Fi names or the names of your PCs and devices."));
        return lines.join("\n");
    }

    function openReport(category) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("ReportProblemPage.qml"),
                                 category === "question" ? qsTr("Ask a question")
                                                         : qsTr("Report a problem"),
                                 { category: category, summary: page.summaryText() });
    }

    function saveDiagnostics() {
        const path = App.diagnostics.saveDiagnostics();
        if (!page.shellApi)
            return;
        if (path.length > 0)
            page.shellApi.toast(qsTr("Diagnostics saved. The file manager shows its folder."), "success");
        else
            page.shellApi.toast(qsTr("The diagnostics file could not be written."), "error");
    }

    function adapterText() {
        if (!App.setup.bluetoothPresent)
            return qsTr("Not available");
        return App.setup.bluetoothEnabled ? qsTr("On") : qsTr("Off");
    }

    function padPathText(token) {
        switch (token) {
        case "usbDirect": return qsTr("USB direct");
        case "bluetooth": return qsTr("Bluetooth");
        }
        return qsTr("USB standard");
    }

    function eventText(e) {
        switch (e.kind) {
        case "linkAppeared":
            return qsTr("%1: appeared, %2").arg(e.subject).arg(linkWords.chipText(e.to));
        case "linkChanged":
            return qsTr("%1: %2 → %3").arg(e.subject).arg(linkWords.chipText(e.from))
                                      .arg(linkWords.chipText(e.to));
        case "linkRemoved":
            return qsTr("%1: removed").arg(e.subject);
        case "padAttached":
            return qsTr("%1: attached (%2)").arg(e.subject).arg(page.padPathText(e.path));
        case "padDetached":
            return qsTr("%1: detached").arg(e.subject);
        case "padNeedsReplug":
            return qsTr("%1: needs a replug").arg(e.subject);
        case "padRestoreStuck":
            return qsTr("%1: stuck returning to Standard").arg(e.subject);
        case "padDirectFailed":
            return qsTr("%1: Direct claim failed (%2)").arg(e.subject)
                                                       .arg(controllersSection.failureText(e.failure));
        case "padBound":
            return qsTr("%1: bound to %2").arg(e.subject).arg(e.host);
        case "padUnbound":
            return qsTr("%1: unbound from %2").arg(e.subject).arg(e.host);
        }
        return e.subject;
    }

    function eventLine(e) {
        return Qt.formatTime(new Date(e.atMs), Locale.ShortFormat) + "  " + page.eventText(e);
    }

    function copyEvents() {
        App.copyToClipboard(page.events.map(e => page.eventLine(e)).join("\n"));
        if (page.shellApi)
            page.shellApi.toast(qsTr("Events copied."), "success");
    }

    Component {
        id: factLine

        GridLayout {
            id: line
            required property string factKey
            required property string factValue
            Layout.fillWidth: true
            columns: page.compactRows ? 1 : 2
            columnSpacing: Tokens.s6
            rowSpacing: Tokens.s1

            Label {
                Layout.preferredWidth: page.compactRows ? -1 : page.keyColumn
                Layout.fillWidth: page.compactRows
                Layout.alignment: Qt.AlignTop
                text: line.factKey
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
            }
            Label {
                Layout.fillWidth: true
                text: line.factValue
                color: Theme.onSurface
                font.family: Tokens.monoFamily
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
            }
        }
    }

    ColumnLayout {
        width: Math.min(parent ? parent.width : 0, Tokens.contentMaxReading)
        spacing: Tokens.s8

        DiagnosticsHostsSection {
            Layout.fillWidth: true
            keyColumn: page.keyColumn
            compactRows: page.compactRows
            hostRevision: page.hostRevision
            stateRevision: page.stateRevision
            factLineComponent: factLine
        }

        DiagnosticsControllersSection {
            id: controllersSection
            Layout.fillWidth: true
            compactRows: page.compactRows
            stateRevision: page.stateRevision
            recordRevision: page.recordRevision
            factLineComponent: factLine
            onInspectInputRequested: function (slotId, slotName) {
                page.openInspector(slotId, slotName);
            }
        }

        // ── Controller database ──────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Controller database") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    Repeater { model: databaseLinesModel; delegate: factLine }

                    GridLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s4
                        columns: page.compactRows ? 1 : 2
                        columnSpacing: Tokens.s6
                        rowSpacing: Tokens.s3

                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Check now")
                            enabled: App.diagnostics.controllerDbChecksEnabled && !App.diagnostics.controllerDb.checking
                            onClicked: App.diagnostics.checkControllerDbNow()
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: !App.diagnostics.controllerDbChecksEnabled
                            text: qsTr("Automatic controller checks are off in Settings, so Dish sends no request for the list.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }
        }

        // ── Sharing ──────────────────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Send to support") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s4

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Report a problem writes a file of what this page shows and what each Satellite says about its side, and opens your own mail app addressed to support@tinkernorth.com with the file attached. Nothing is sent until you click Send.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.KitButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Report a problem")
                            onClicked: page.openReport("other")
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Ask a question")
                            onClicked: page.openReport("question")
                        }
                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Save diagnostics")
                            onClicked: page.saveDiagnostics()
                        }
                    }
                }
            }
        }

        // ── Radios ───────────────────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Radios") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Bluetooth")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                        font.weight: Font.DemiBold
                    }
                    GridLayout {
                        Layout.fillWidth: true
                        columns: page.compactRows ? 1 : 2
                        columnSpacing: Tokens.s6
                        rowSpacing: Tokens.s1

                        Label {
                            Layout.preferredWidth: page.compactRows ? -1 : page.keyColumn
                            Layout.fillWidth: page.compactRows
                            Layout.alignment: Qt.AlignTop
                            text: qsTr("Adapter")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                        Label {
                            Layout.fillWidth: true
                            text: page.adapterText()
                            color: Theme.onSurface
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }
        }

        // ── Events ───────────────────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader { label: qsTr("Events") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s2

                    Label {
                        Layout.fillWidth: true
                        visible: page.events.length === 0
                        text: qsTr("No events yet.")
                        color: Theme.muted
                        font.pixelSize: Tokens.textSummary
                    }

                    Repeater {
                        model: page.recentEvents

                        delegate: Label {
                            id: eventRow
                            required property var modelData
                            Layout.fillWidth: true
                            text: page.eventLine(eventRow.modelData)
                            color: Theme.onSurface
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: Tokens.s4
                        columns: page.compactRows ? 1 : 2
                        columnSpacing: Tokens.s6
                        rowSpacing: Tokens.s3

                        Kit.OutlineButton {
                            size: Kit.DishButton.Small
                            text: qsTr("Copy events")
                            enabled: page.events.length > 0
                            onClicked: page.copyEvents()
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Newest first. The log covers this run of Dish and is not saved.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }
        }
    }
}
