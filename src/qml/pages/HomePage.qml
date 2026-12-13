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
    readonly property int totalPcCount: App.connectionCount + App.moonlightHosts.length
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

    // Mirrored context-menu state for right-clicked controller card.
    property string menuSlotId: ""
    property string menuSlotName: ""
    property bool menuSlotBound: false
    property bool menuSlotRemappable: false
    property bool menuSlotBindable: true

    Kit.LiveStat { id: rateFormat; visible: false }

    // Park-triggered pairing sheet (e.g. stale key on reconnect).
    Connections {
        target: App
        function onStateChanged() {
            if (App.pairingActive && !pairDialog.visible) {
                const name = App.pairingServerName;
                const id = App.pairingServerId;
                App.clearPairingTarget();
                pairDialog.openFor(id, name);
            }
        }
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

            Flow {
                id: ctrlFlow
                Layout.fillWidth: true
                spacing: Tokens.cardGap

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
                            onPrimaryActionClicked: {
                                if (ctrlCell.bound)
                                    page.openBindingEditor(ctrlCell.slotId);
                                else if (ctrlCell.bindable && page.shellApi)
                                    page.shellApi.openSetupWizard(ctrlCell.slotId);
                                else
                                    page.openController(ctrlCell.slotId, ctrlCell.name);
                            }
                            onFixClicked: page.runControllerFix(ctrlCell)
                            onContextMenuRequested: {
                                page.menuSlotId = ctrlCell.slotId;
                                page.menuSlotName = ctrlCell.name;
                                page.menuSlotBound = ctrlCell.bound;
                                page.menuSlotRemappable = ctrlCell.remappable;
                                page.menuSlotBindable = ctrlCell.bindable;
                                ctrlMenu.popup();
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
                        text: page.totalPcCount > 0
                              ? qsTr("%n online", "", App.onlineCount) + " · "
                                + qsTr("%n saved", "", page.totalPcCount)
                              : qsTr("None saved")
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTr("Add a PC")
                        onClicked: if (page.shellApi) page.shellApi.selectDestination(2)
                    }
                }
            }

            Flow {
                id: pcFlow
                Layout.fillWidth: true
                spacing: Tokens.cardGap

                Kit.PcCard {
                    visible: page.totalPcCount === 0
                    empty: true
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
                        }
                    }
                }

                Repeater {
                    model: App.moonlightHosts
                    delegate: Kit.PcCard {
                        id: moonCard
                        required property var modelData
                        width: pcFlow.width > 0
                               ? Math.min(Tokens.cardWidth, pcFlow.width) : Tokens.cardWidth
                        readonly property string hostLabel:
                            moonCard.modelData.name && moonCard.modelData.name.length > 0
                            ? moonCard.modelData.name : moonCard.modelData.address
                        readonly property int boundYours:
                            page.boundCountFor(moonCard.modelData.uuid, App.boundSlotCount)

                        name: moonCard.hostLabel
                        kindLabel: qsTr("Moonlight")
                        address: moonCard.modelData.address || ""
                        glyphName: "satellite"
                        statusTone: moonCard.modelData.link === "live" ? "success"
                                  : moonCard.modelData.link === "linking" ? "warning"
                                  : moonCard.modelData.link === "failed" ? "error"
                                  : !moonCard.modelData.paired ? "warning"
                                  : "muted"
                        statusText: moonCard.modelData.link === "live" ? qsTr("Streaming")
                                  : moonCard.modelData.link === "linking" ? qsTr("Starting…")
                                  : moonCard.modelData.link === "failed" ? qsTr("Couldn’t connect")
                                  : !moonCard.modelData.paired ? qsTr("Not paired")
                                  : qsTr("Paired")
                        latencyText: ""
                        updateReady: false
                        actionText: !moonCard.modelData.paired ? qsTr("Pair") : qsTr("Open")
                        actionFilled: !moonCard.modelData.paired
                        maxSlots: 4
                        yourSlots: moonCard.boundYours
                        otherSlots: 0
                        sessionText: moonCard.modelData.appName && moonCard.modelData.appName.length > 0
                                     ? qsTr("%1 · %2 of 4").arg(moonCard.modelData.appName).arg(moonCard.boundYours)
                                     : qsTr("%1 of 4 slots").arg(moonCard.boundYours)
                        pointerText: qsTr("Mouse control not supported")

                        onCardActivated: page.openPc(moonCard.modelData.uuid, moonCard.hostLabel)
                        onActionClicked: {
                            if (!moonCard.modelData.paired)
                                App.pairMoonlight(moonCard.modelData.uuid);
                            else
                                page.openPc(moonCard.modelData.uuid, moonCard.hostLabel);
                        }
                    }
                }
            }
        }
    }

    // Context menu for right-clicked controller card
    Menu {
        id: ctrlMenu

        background: Rectangle {
            implicitWidth: Tokens.menuMinWidth
            color: Theme.surface
            border.width: 1
            border.color: Theme.outline
            radius: Tokens.radiusButton
        }

        MenuItem {
            id: openItem
            text: qsTr("Open controller")
            contentItem: Label {
                text: openItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: openItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: page.openController(page.menuSlotId, page.menuSlotName)
        }
        MenuItem {
            id: bindItem
            visible: page.menuSlotBound || page.menuSlotBindable
            height: visible ? implicitHeight : 0
            text: page.menuSlotBound ? qsTr("Configure binding…") : qsTr("Bind…")
            contentItem: Label {
                text: bindItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: bindItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
                if (page.menuSlotBound)
                    page.openBindingEditor(page.menuSlotId);
                else if (page.shellApi)
                    page.shellApi.openSetupWizard(page.menuSlotId);
            }
        }
        MenuItem {
            id: unbindItem
            visible: page.menuSlotBound
            height: visible ? implicitHeight : 0
            text: qsTr("Unbind")
            contentItem: Label {
                text: unbindItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.error
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: unbindItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
                App.unbindSlot(page.menuSlotId);
                if (page.shellApi)
                    page.shellApi.toast(qsTr("Binding removed"), "success");
            }
        }
        MenuItem {
            id: remapItem
            visible: page.menuSlotRemappable
            height: visible ? implicitHeight : 0
            text: qsTr("Configure controls…")
            contentItem: Label {
                text: remapItem.text
                font.pixelSize: Tokens.textDetail
                color: Theme.onSurface
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: remapItem.highlighted ? Theme.primaryHover : "transparent"
                radius: Tokens.radiusChip
            }
            onTriggered: {
                if (page.shellApi)
                    page.shellApi.pushDetail(Qt.resolvedUrl("ControlsRemapPage.qml"),
                                             qsTr("Configure controls"),
                                             { slotId: page.menuSlotId,
                                               slotName: page.menuSlotName });
            }
        }
    }

    PairingDialog { id: pairDialog }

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

    function openBindingEditor(slotId) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("BindingEditorPage.qml"),
                                 qsTr("Configure binding"),
                                 { slotId: slotId });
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
            return { tone: "warning", text: qsTr("Connecting…"), action: "", filled: false };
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
        if (row.liveLink) {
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
