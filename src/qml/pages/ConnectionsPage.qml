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

    readonly property int totalPcCount: App.connectionCount + App.moonlightHosts.length
    readonly property string headerTitle: qsTr("Connections")
    readonly property string headerSub: page.totalPcCount === 0
        ? qsTr("%n found · nothing saved yet", "", App.foundCount)
        : qsTr("%n online", "", App.onlineCount) + " · "
          + qsTr("%n saved", "", page.totalPcCount)
    readonly property string headerDot: page.totalPcCount === 0 ? "muted"
                                        : App.onlineCount > 0 ? "success" : "warning"

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"
    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null

    LinkVocabulary { id: linkVocab }

    Component.onCompleted: {
        if (!App.scanning)
            App.startDiscovery();
        if (!App.moonlightScanning)
            App.scanMoonlight();
    }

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
        readonly property bool compactRows: bodyColumn.width < Tokens.windowMedium
                                            || Tokens.textScale >= 1.5

        // ── Active Moonlight pairing PIN notice ──────────────────────────────
        Kit.Card {
            visible: App.moonlightPairingActive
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

        // ── Unified Add by address (D-68) ────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: Tokens.contentMaxReading
            spacing: Tokens.s4

            Kit.SectionHeader { glyph: "satellite"; label: qsTr("Add a PC by address") }

            Kit.Card {
                Layout.fillWidth: true
                contentItem: ColumnLayout {
                    spacing: Tokens.s3

                    GridLayout {
                        Layout.fillWidth: true
                        columns: bodyColumn.width < 480 || Tokens.textScale >= 1.75 ? 1 : 2
                        columnSpacing: Tokens.s4
                        rowSpacing: Tokens.s3

                        Kit.KitTextField {
                            id: addressField
                            Layout.fillWidth: true
                            placeholderText: qsTr("192.168.1.50 or hostname[:port]")
                            Accessible.name: qsTr("PC address")
                            onAccepted: page.submitAddress()
                        }

                        Kit.KitButton {
                            text: qsTr("Add")
                            enabled: addressField.text.trim().length > 0
                            onClicked: page.submitAddress()
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Satellite uses IPv4 (default port 9876). Use port 47989 or a bracketed IPv6 address for Moonlight (Sunshine, Apollo, Wolf).")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }

        // ── Saved PCs (unified Satellite + Moonlight) ────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.compactRows ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "satellite"
                    label: qsTr("Saved PCs")
                    Layout.fillWidth: true
                }
                Kit.LiveStat {
                    text: qsTr("%n saved", "", page.totalPcCount)
                    Layout.alignment: bodyColumn.compactRows ? Qt.AlignLeft : Qt.AlignRight
                }
            }

            Flow {
                id: savedFlow
                Layout.fillWidth: true
                spacing: Tokens.cardGap

                Kit.PcCard {
                    visible: page.totalPcCount === 0
                    empty: true
                    width: savedFlow.width > 0
                           ? Math.min(Tokens.cardWidth, savedFlow.width) : Tokens.cardWidth
                    onActionClicked: addressField.forceActiveFocus()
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
                        }
                    }
                }

                Repeater {
                    model: App.moonlightHosts
                    delegate: Item {
                        id: moonCell
                        required property var modelData
                        readonly property string hostLabel:
                            moonCell.modelData.name && moonCell.modelData.name.length > 0
                            ? moonCell.modelData.name : moonCell.modelData.address
                        readonly property int boundYours:
                            page.boundCountFor(moonCell.modelData.uuid, App.boundSlotCount)

                        width: savedFlow.width > 0
                               ? Math.min(Tokens.cardWidth, savedFlow.width) : Tokens.cardWidth
                        height: moonCard.height

                        Kit.PcCard {
                            id: moonCard
                            width: parent.width
                            name: moonCell.hostLabel
                            kindLabel: qsTr("Moonlight")
                            address: moonCell.modelData.address || ""
                            glyphName: "satellite"
                            statusTone: moonCell.modelData.link === "live" ? "success"
                                      : moonCell.modelData.link === "linking" ? "warning"
                                      : moonCell.modelData.link === "failed" ? "error"
                                      : !moonCell.modelData.paired ? "warning"
                                      : "muted"
                            statusText: moonCell.modelData.link === "live" ? qsTr("Streaming")
                                      : moonCell.modelData.link === "linking" ? qsTr("Starting…")
                                      : moonCell.modelData.link === "failed" ? qsTr("Couldn’t connect")
                                      : !moonCell.modelData.paired ? qsTr("Not paired")
                                      : qsTr("Paired")
                            actionText: !moonCell.modelData.paired ? qsTr("Pair") : qsTr("Open")
                            actionFilled: !moonCell.modelData.paired
                            maxSlots: 4
                            yourSlots: moonCell.boundYours
                            otherSlots: 0
                            sessionText: moonCell.modelData.appName && moonCell.modelData.appName.length > 0
                                         ? qsTr("%1 · %2 of 4").arg(moonCell.modelData.appName).arg(moonCell.boundYours)
                                         : qsTr("%1 of 4 slots").arg(moonCell.boundYours)
                            pointerText: qsTr("Mouse control not supported")

                            onCardActivated: page.openPc(moonCell.modelData.uuid, moonCell.hostLabel)
                            onActionClicked: {
                                if (!moonCell.modelData.paired)
                                    App.pairMoonlight(moonCell.modelData.uuid);
                                else
                                    page.openPc(moonCell.modelData.uuid, moonCell.hostLabel);
                            }
                        }
                    }
                }
            }
        }

        // ── Found on network (unpaired Satellite servers) ────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.compactRows ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "satellite"
                    label: qsTr("Found on your network")
                    Layout.fillWidth: true
                }
                Flow {
                    spacing: Tokens.s4
                    Layout.fillWidth: bodyColumn.compactRows
                    Layout.alignment: bodyColumn.compactRows ? Qt.AlignLeft : Qt.AlignRight

                    Kit.LiveStat {
                        live: App.scanning || App.moonlightScanning
                        text: App.scanning || App.moonlightScanning
                              ? qsTr("scanning…")
                              : qsTr("%n found", "", App.foundCount)
                    }
                    Kit.OutlineButton {
                        text: App.scanning ? qsTr("Scanning…") : qsTr("Scan")
                        enabled: !App.scanning
                        onClicked: {
                            App.startDiscovery();
                            App.scanMoonlight();
                        }
                    }
                }
            }

            Kit.DishProgressBar {
                visible: App.scanning || App.moonlightScanning
                indeterminate: true
                Layout.fillWidth: true
            }

            Kit.Card {
                visible: App.foundCount === 0 && !App.scanning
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
                            text: qsTr("No unpaired Satellites found")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Start the free Satellite app on your PC on the same network, or add its address above.")
                            color: Theme.muted
                            font.pixelSize: Tokens.textDetail
                            wrapMode: Text.WordWrap
                        }
                    }

                    Kit.OutlineButton {
                        text: qsTr("Get Satellite ↗")
                        onClicked: App.openExternalUrl(page.satelliteUrl)
                    }
                }
            }

            Repeater {
                model: App.discoveredServers
                delegate: Kit.Card {
                    id: foundRow
                    required property var modelData
                    readonly property string displayName:
                        foundRow.modelData.name.length > 0 ? foundRow.modelData.name
                                                           : foundRow.modelData.ip

                    filled: false
                    dense: true
                    Layout.fillWidth: true

                    contentItem: GridLayout {
                        columns: bodyColumn.compactRows ? 1 : 2
                        columnSpacing: Tokens.s4
                        rowSpacing: Tokens.s3

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Kit.BrandGlyph {
                                glyph: "satellite"
                                Layout.preferredWidth: Tokens.glyphSm
                                Layout.preferredHeight: Tokens.glyphSm
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Kit.StatusDot {
                                token: "muted"
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Label {
                                text: foundRow.displayName
                                color: Theme.onSurface
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                        }

                        Flow {
                            spacing: Tokens.s4
                            Layout.fillWidth: bodyColumn.compactRows
                            Layout.alignment: bodyColumn.compactRows ? Qt.AlignLeft : Qt.AlignRight

                            Kit.LiveStat {
                                text: foundRow.modelData.ip + " · " + foundRow.modelData.source
                                elide: Text.ElideRight
                            }
                            Kit.CapabilityChip {
                                text: linkVocab.tierText(foundRow.modelData.tier)
                                tone: linkVocab.tierTone(foundRow.modelData.tier)
                            }
                            Kit.KitButton {
                                text: qsTr("Pair…")
                                onClicked: pairDialog.openFor(foundRow.modelData.id,
                                                              foundRow.displayName)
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
                text: qsTr("%n saved", "", page.totalPcCount)
            }
        }
    }

    PairingDialog { id: pairDialog }

    function submitAddress() {
        const raw = addressField.text.trim();
        if (raw.length === 0)
            return;
        App.addHostByAddress(raw);
        addressField.clear();
    }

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
