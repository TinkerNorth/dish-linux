// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Place 1: Home (D-88 Final 4-Object IA) — Pure Bindings ONLY.
// Displays active bindings in fixed-box Kit.BindingCards (340 x 242 px at 1.00x)
// plus a calm N-1 readiness pill when connected unbound controllers wait to bind.
// Clicking any binding card or "Edit binding" opens EditBindingPage.qml.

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
    readonly property string headerSub: {
        if (App.boundSlotCount === 0 && App.slotCount === 0 && App.connectionCount === 0)
            return qsTr("Connect a controller to a PC to start playing");
        if (App.streamingSlotCount > 0) {
            return qsTr("%n binding(s) streaming", "", App.streamingSlotCount)
                   + (App.onlineCount > 0
                      ? " · " + qsTr("%n PC(s) online", "", App.onlineCount) : "");
        }
        if (App.boundSlotCount > 0)
            return qsTr("%n binding(s)", "", App.boundSlotCount) + " · " + qsTr("Idle");
        return qsTr("Idle");
    }
    readonly property string headerDot: {
        if (App.streamingSlotCount > 0)
            return "success";
        if (App.readyPcCount > 0)
            return "primary";
        return "muted";
    }

    readonly property var shellStack: StackView.view
    readonly property var shellApi: page.shellStack ? page.shellStack.shellApi : null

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

        // Calm N-1 readiness pill when 1+ connected unbound physical pads exist.
        AbstractButton {
            id: readyControllersPill
            visible: App.unboundBindableSlotCount > 0
            Layout.alignment: Qt.AlignLeft
            leftPadding: Tokens.s5
            rightPadding: Tokens.s5
            implicitWidth: readyPillRow.implicitWidth + readyControllersPill.leftPadding
                           + readyControllersPill.rightPadding
            implicitHeight: Math.max(Tokens.cardControlHeight,
                                     readyPillRow.implicitHeight + Tokens.s3)
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus

            Accessible.role: Accessible.Button
            Accessible.name: qsTr("%n controller(s) ready to bind", "", App.unboundBindableSlotCount)

            onClicked: if (page.shellApi) page.shellApi.selectDestination(1)

            background: Rectangle {
                radius: Tokens.radiusPill
                color: readyControllersPill.down ? Theme.pressWash
                     : readyControllersPill.hovered ? Theme.hoverWash
                     : Theme.surface
                border.width: readyControllersPill.visualFocus ? 2 : 1
                border.color: readyControllersPill.visualFocus ? Theme.focusRing
                            : Theme.highContrast ? Theme.outlineStrong
                            : Theme.outlineSubtle

                HoverHandler { cursorShape: Qt.PointingHandCursor }
            }

            contentItem: RowLayout {
                id: readyPillRow
                spacing: Tokens.s3

                Kit.BrandGlyph {
                    Layout.preferredWidth: Tokens.glyphSm
                    Layout.preferredHeight: Tokens.glyphSm
                    Layout.alignment: Qt.AlignVCenter
                    glyph: "pad"
                }

                Label {
                    text: qsTr("%n controller(s) ready to bind", "", App.unboundBindableSlotCount)
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.Medium
                }

                Label {
                    text: "›"
                    font.family: Tokens.sansFamily
                    font.pixelSize: Tokens.textBase
                    color: Theme.muted
                    Accessible.ignored: true
                }
            }
        }

        // ── Bindings (the sole card grid on Home) ────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            GridLayout {
                Layout.fillWidth: true
                columns: bodyColumn.compactHeader ? 1 : 2
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Kit.SectionHeader {
                    glyph: "link"
                    label: qsTr("Bindings")
                    Layout.fillWidth: true
                }

                RowLayout {
                    visible: App.boundSlotCount > 0
                    Layout.alignment: bodyColumn.compactHeader ? Qt.AlignLeft : Qt.AlignRight
                    spacing: Tokens.s4

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTr("+ Add a binding")
                        onClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
                    }
                }
            }

            Kit.CardGrid {
                id: bindingFlow
                Layout.fillWidth: true

                // B0 empty binding card in exact 340 x 242 box when 0 bindings exist.
                Kit.BindingCard {
                    visible: App.boundSlotCount === 0
                    empty: true
                    width: bindingFlow.width > 0
                           ? Math.min(Tokens.cardWidth, bindingFlow.width) : Tokens.cardWidth
                    onPrimaryActionClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
                }

                Repeater {
                    model: App.bindingModel
                    delegate: Item {
                        id: bindCell
                        required property string slotId
                        required property string name
                        required property bool bound
                        required property string boundConnectionId
                        required property string boundLabel
                        required property bool live
                        required property bool registering
                        required property bool bluetooth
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
                        required property string satLatencyText
                        required property int satLatencySamples
                        required property bool verifiedModel
                        required property bool isMoonlightBinding
                        required property int bindingSlotOrdinal
                        required property int bindingHostCapacity
                        required property int satMaxControllers
                        required property string satSessionFailure
                        required property string bindingFailure

                        readonly property var statusInfo: page.bindingStatus(bindCell)
                        readonly property var slotInfo: page.bindingSlotInfo(bindCell)
                        readonly property var ratesInfo: page.bindingRatesInfo(bindCell)

                        width: bindingFlow.width > 0
                               ? Math.min(Tokens.cardWidth, bindingFlow.width) : Tokens.cardWidth
                        height: bindCard.height

                        Kit.BindingCard {
                            id: bindCard
                            width: parent.width
                            name: bindCell.name
                            routeDetail: qsTr("→ %1").arg(bindCell.boundLabel)
                            batteryText: bindCell.batteryKnown
                                         && !(bindCell.bluetooth && bindCell.batteryStatus === 4)
                                         ? page.shortBatteryText(bindCell.batteryLevel, bindCell.batteryStatus)
                                         : ""
                            batteryLow: bindCell.batteryLow
                            statusTone: bindCell.statusInfo.tone
                            statusText: bindCell.statusInfo.text
                            fixText: bindCell.statusInfo.fix
                            emulateAsText: bindCell.emulateName.length > 0
                                           ? bindCell.emulateName : qsTr("Default")
                            slotText: bindCell.slotInfo.text
                            slotMuted: bindCell.slotInfo.muted
                            ratesText: bindCell.ratesInfo.text
                            ratesPaused: bindCell.ratesInfo.paused
                            recoveryActionText: bindCell.statusInfo.recovery
                            recoveryActionFilled: bindCell.statusInfo.recoveryFilled

                            onCardActivated: page.openEditBinding(bindCell.slotId, bindCell.name)
                            onEditClicked: page.openEditBinding(bindCell.slotId, bindCell.name)
                            onFixClicked: page.runBindingFix(bindCell)
                            onPrimaryActionClicked: page.runBindingPrimary(bindCell)
                            onContextMenuRequested: function (menuX, menuY) {
                                bindingContextMenu.openFor(bindCard, menuX, menuY, {
                                    slotId: bindCell.slotId,
                                    name: bindCell.name,
                                    fixText: bindCell.statusInfo.fix,
                                    fixKind: bindCell.statusInfo.fixKind,
                                    primaryText: bindCell.statusInfo.recovery,
                                    recoveryKind: bindCell.statusInfo.recoveryKind,
                                    boundConnectionId: bindCell.boundConnectionId,
                                    boundLabel: bindCell.boundLabel,
                                    isMoonlightBinding: bindCell.isMoonlightBinding
                                });
                            }
                        }
                    }
                }
            }
        }
    }

    BindingContextMenu {
        id: bindingContextMenu
        shellApi: page.shellApi
        onFixRequested: function (bindingData) {
            page.runBindingFixAction(bindingData);
        }
        onPrimaryRequested: function (bindingData) {
            page.runBindingPrimaryAction(bindingData);
        }
    }

    PairingDialog { id: pairDialog }
    MoonlightPairingDialog { id: moonPairDialog }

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

    function openEditBinding(slotId, name) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("EditBindingPage.qml"),
                                 qsTr("Edit binding"),
                                 { slotId: slotId, slotName: name });
    }

    function openController(slotId, name) {
        if (!page.shellApi)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("ControllerPage.qml"),
                                 name.length > 0 ? name : qsTr("Controller"),
                                 { slotId: slotId, slotName: name });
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

    function effectiveCapacity(row) {
        if (row.isMoonlightBinding)
            return 4;
        if (row.satMaxControllers > 0)
            return row.satMaxControllers;
        return row.bindingHostCapacity > 0 ? row.bindingHostCapacity : 16;
    }

    function bindingSlotInfo(row) {
        const cap = page.effectiveCapacity(row);
        if (row.satSessionFailure === "busy" || row.bindingFailure === "busy") {
            return {
                text: qsTr("PC full · %1 of %2").arg(cap).arg(cap),
                muted: false
            };
        }
        if (row.live && row.bindingSlotOrdinal > 0) {
            return {
                text: qsTr("%1 of %2").arg(row.bindingSlotOrdinal).arg(cap),
                muted: false
            };
        }
        return { text: qsTr("Waiting"), muted: true };
    }

    function bindingRatesInfo(row) {
        if (!row.live)
            return { text: qsTr("Paused"), paused: true };
        let parts = [];
        if (row.pollHzShown && row.pollHz > 0 && row.pathPhase === "direct") {
            parts.push(qsTr("%1 Hz").arg(row.pollHz));
        } else if (row.gamepadHzShown) {
            const g = rateFormat.rateText(row.gamepadHz, row.gamepadHzLive);
            if (g.length > 0)
                parts.push(g);
        }
        if (row.satLatencySamples > 0 && row.satLatencyText.length > 0)
            parts.push(row.satLatencyText);
        return {
            text: parts.length > 0 ? parts.join(" · ") : qsTr("Live"),
            paused: false
        };
    }

    function bindingStatus(row) {
        if (row.registering)
            return { tone: "primary", text: qsTr("Checking…"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (row.claimInProgress)
            return { tone: "primary", text: qsTr("Switching to Direct…"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (row.directFailure === "permissionDenied") {
            return {
                tone: "error",
                text: qsTr("Can’t read controller"),
                fix: qsTr("Allow"),
                fixKind: "openController",
                recovery: qsTr("Try again"),
                recoveryFilled: false,
                recoveryKind: "retryDirect"
            };
        }
        if (row.directFailure.length > 0) {
            return {
                tone: "error",
                text: qsTr("Can’t read controller"),
                fix: qsTr("See why"),
                fixKind: "openController",
                recovery: qsTr("Try again"),
                recoveryFilled: false,
                recoveryKind: "retryDirect"
            };
        }
        if (row.satChip === "needsPairing" || row.satSessionFailure === "authRejected") {
            return {
                tone: "error",
                text: qsTr("Needs pairing"),
                fix: qsTr("Pair"),
                fixKind: "pair",
                recovery: qsTr("Bind elsewhere"),
                recoveryFilled: false,
                recoveryKind: "editBinding"
            };
        }
        if (row.satSessionFailure === "busy" || row.bindingFailure === "busy") {
            return {
                tone: "error",
                text: qsTr("PC full"),
                fix: qsTr("See why"),
                fixKind: "openPc",
                recovery: qsTr("Bind elsewhere"),
                recoveryFilled: true,
                recoveryKind: "editBinding"
            };
        }
        if (row.satSessionFailure.length > 0) {
            return {
                tone: "error",
                text: qsTr("Failed"),
                fix: qsTr("See why"),
                fixKind: "openPc",
                recovery: qsTr("Try again"),
                recoveryFilled: false,
                recoveryKind: "reconnect"
            };
        }
        if (row.bindingFailure.length > 0) {
            return {
                tone: "error",
                text: qsTr("Failed"),
                fix: qsTr("See why"),
                fixKind: "editBinding",
                recovery: qsTr("Try again"),
                recoveryFilled: false,
                recoveryKind: "retryBinding"
            };
        }
        if (row.satLinkState === "unstable") {
            return {
                tone: "warning",
                text: qsTr("Stopped responding"),
                fix: qsTr("Reconnect"),
                fixKind: "reconnect",
                recovery: "",
                recoveryFilled: false,
                recoveryKind: ""
            };
        }
        if (row.waitingForController)
            return { tone: "muted", text: qsTr("Waiting for controller"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (row.satLinkState === "connecting")
            return { tone: "muted", text: qsTr("Checking…"), fix: "", fixKind: "", recovery: "", recoveryFilled: false, recoveryKind: "" };
        if (!row.live) {
            return {
                tone: "muted",
                text: qsTr("Waiting for PC"),
                fix: row.isMoonlightBinding ? "" : qsTr("Reconnect"),
                fixKind: row.isMoonlightBinding ? "" : "reconnect",
                recovery: "",
                recoveryFilled: false,
                recoveryKind: ""
            };
        }
        if (row.pathPhase === "direct" && !row.verifiedModel) {
            return {
                tone: "warning",
                text: qsTr("Layout guessed"),
                fix: qsTr("See why"),
                fixKind: "openController",
                recovery: "",
                recoveryFilled: false,
                recoveryKind: ""
            };
        }
        return {
            tone: "success",
            text: qsTr("Streaming"),
            fix: "",
            fixKind: "",
            recovery: "",
            recoveryFilled: false,
            recoveryKind: ""
        };
    }

    function runBindingFix(row) {
        page.runBindingFixAction({
            slotId: row.slotId,
            name: row.name,
            fixKind: row.statusInfo.fixKind,
            boundConnectionId: row.boundConnectionId,
            boundLabel: row.boundLabel,
            isMoonlightBinding: row.isMoonlightBinding
        });
    }

    function runBindingPrimary(row) {
        page.runBindingPrimaryAction({
            slotId: row.slotId,
            name: row.name,
            recoveryKind: row.statusInfo.recoveryKind,
            boundConnectionId: row.boundConnectionId
        });
    }

    function runBindingFixAction(data) {
        if (!data)
            return;
        const slotId = String(data.slotId || "");
        const name = String(data.name || "");
        const fixKind = String(data.fixKind || "");
        const connId = String(data.boundConnectionId || "");
        const boundLabel = String(data.boundLabel || "");
        const isMoonlight = data.isMoonlightBinding === true;
        if (fixKind === "pair") {
            if (isMoonlight)
                moonPairDialog.openFor(connId, boundLabel);
            else
                pairDialog.openFor(connId, boundLabel);
            return;
        }
        if (fixKind === "reconnect") {
            if (connId.length > 0)
                App.reconnectConnection(connId);
            return;
        }
        if (fixKind === "openPc") {
            if (page.shellApi && connId.length > 0) {
                page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                         boundLabel,
                                         { connectionId: connId });
            }
            return;
        }
        if (fixKind === "openController") {
            page.openController(slotId, name);
            return;
        }
        page.openEditBinding(slotId, name);
    }

    function runBindingPrimaryAction(data) {
        if (!data)
            return;
        const slotId = String(data.slotId || "");
        const name = String(data.name || "");
        const recoveryKind = String(data.recoveryKind || "");
        const connId = String(data.boundConnectionId || "");
        if (recoveryKind === "retryDirect") {
            App.setSlotPath(slotId, "direct");
            return;
        }
        if (recoveryKind === "retryBinding") {
            const slot = App.slotDetail(slotId);
            if (slot.exists && slot.boundConnectionId === connId && slot.bindingFailure)
                App.bindSlot(slot.slotId, connId);
            return;
        }
        if (recoveryKind === "reconnect") {
            if (connId.length > 0)
                App.reconnectConnection(connId);
            return;
        }
        page.openEditBinding(slotId, name);
    }
}
