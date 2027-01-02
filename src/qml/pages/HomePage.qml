// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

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
    readonly property string headerAddBinding: page.emptyHome ? "" : qsTr("+ Add a binding")
    readonly property string headerSub: {
        if (page.emptyHome)
            return qsTr("Connect a controller to a PC to start playing");
        if (App.controllers.streamingSlotCount > 0) {
            return qsTr("%n binding(s) streaming", "", App.controllers.streamingSlotCount)
                   + (App.connections.onlineCount > 0
                      ? " · " + qsTr("%n PC(s) online", "", App.connections.onlineCount) : "");
        }
        if (App.controllers.boundSlotCount > 0)
            return qsTr("%n binding(s)", "", App.controllers.boundSlotCount) + " · " + qsTr("Idle");
        return qsTr("Idle");
    }
    readonly property string headerDot: {
        if (App.controllers.streamingSlotCount > 0)
            return "success";
        if (App.connections.readyPcCount > 0)
            return "primary";
        return "muted";
    }

    readonly property string satelliteUrl: "https://dish.tinkernorth.com/downloads/satellite"
    readonly property var shellStack: StackView.view
    readonly property var shellApi: page.shellStack ? page.shellStack.shellApi : null

    Connections {
        target: App.controllers
        function onGlobalFeaturesChanged() { ++page.featureRevision; }
        function onLightbarChanged() { ++page.featureRevision; }
    }
    Connections { target: App.setup; function onEmulateStateChanged() { ++page.featureRevision; } }
    Connections { target: App; function onStateChanged() { ++page.featureRevision; } }

    readonly property bool hasActiveCasts: App.play.activeCastSessions.length > 0
    readonly property bool hasPlayCards: App.play.playCards.length > 0
    readonly property bool hasBindings: App.controllers.boundSlotCount > 0
    readonly property bool hasControllers: App.controllers.unboundBindableSlotCount > 0
    readonly property bool emptyHome: !page.hasActiveCasts && !page.hasPlayCards && !page.hasBindings
                                      && !page.hasControllers && savedGrid.count === 0
    property int featureRevision: 0

    Component.onDestruction: {
        for (let i = 0; i < App.play.playCards.length; ++i)
            App.play.cancelPendingPlay(String(App.play.playCards[i].connectionId || ""));
    }

    ColumnLayout {
        id: bodyColumn
        width: Math.min(Tokens.contentMaxGrid, parent ? parent.width : Tokens.contentMaxGrid)
        spacing: Tokens.sectionGap

        // Active TV Cast sessions (Companion Remote + Pull here + Overlay on TV)
        ColumnLayout {
            visible: page.hasActiveCasts
            Layout.fillWidth: true
            spacing: Tokens.s4
            Kit.SectionHeader {
                label: qsTr("Casting now")
                Layout.fillWidth: true
            }

            Repeater {
                model: App.play.activeCastSessions
                delegate: CastingLiveCard {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.maximumWidth: Tokens.cardWidth
                    session: modelData
                    onOpenDestinationPicker: function (pcId, pcName) {
                        if (page.shellApi)
                            page.shellApi.openPlayDestinationSheet(pcId, pcName, "", true);
                    }
                }
            }
        }

        // D-91: Play section sits FIRST on Home whenever any PC grants its screen.
        ColumnLayout {
            visible: page.hasPlayCards
            Layout.fillWidth: true
            spacing: Tokens.s4
            Kit.SectionHeader {
                label: qsTr("Play")
                Layout.fillWidth: true
            }

            Kit.CardGrid {
                id: playFlow
                Layout.fillWidth: true

                Repeater {
                    model: App.play.playCards
                    delegate: Item {
                        id: playCell
                        required property var modelData
                        readonly property string connId: String(playCell.modelData.connectionId || "")
                        readonly property string pcName: String(playCell.modelData.name || "")

                        width: playFlow.width > 0
                               ? Math.min(Tokens.cardWidth, playFlow.width) : Tokens.cardWidth
                        height: playCard.height

                        Kit.PlayCard {
                            id: playCard
                            width: parent.width
                            name: playCell.pcName
                            kindLabel: String(playCell.modelData.kindLabel || "")
                            address: String(playCell.modelData.address || "")
                            glyphName: String(playCell.modelData.glyphName || "satellite")
                            statusText: String(playCell.modelData.statusText || "")
                            statusTone: String(playCell.modelData.statusTone || "muted")
                            statusSpinner: Boolean(playCell.modelData.statusSpinner)
                            tilesEnabled: Boolean(playCell.modelData.tilesEnabled)
                            tiles: playCell.modelData.tiles || []
                            showSoundHere: Boolean(playCell.modelData.showSoundHere)
                            soundHereOn: Boolean(playCell.modelData.soundHereOn)
                            soundHereDisabled: Boolean(playCell.modelData.soundHereDisabled)
                            soundOffEverywhere: Boolean(playCell.modelData.soundOffEverywhere)
                            showStop: Boolean(playCell.modelData.showStop)
                            actionsEnabled: Boolean(playCell.modelData.actionsEnabled)
                            showDestinationPill: !Boolean(playCell.modelData.isMoonlight)
                                                 && playCell.connId.length > 0
                            destinationLabel: page.shellApi
                                              ? page.shellApi.preferredDestinationLabel(playCell.connId)
                                              : qsTr("This device")
                            fixText: String(playCell.modelData.fixText || "")
                            fixFilled: Boolean(playCell.modelData.fixFilled)

                            onCardActivated: page.openPcDetail(playCell.connId, playCell.pcName)
                            onDestinationClicked: {
                                if (page.shellApi)
                                    page.shellApi.openPlayDestinationSheet(playCell.connId, playCell.pcName, "", false);
                            }
                            onAllAppsActivated: {
                                if (page.shellApi) {
                                    page.shellApi.openAppLibrary(
                                        playCell.connId,
                                        playCell.pcName,
                                        Boolean(playCell.modelData.isMoonlight));
                                } else {
                                    page.openPcDetail(playCell.connId, playCell.pcName);
                                }
                            }
                            onAppActivated: function (appId) {
                                if (Boolean(playCell.modelData.isMoonlight)) {
                                    let title = "";
                                    const list = playCell.modelData.tiles || [];
                                    for (let i = 0; i < list.length; ++i) {
                                        if (String(list[i].appId || "") === appId) {
                                            title = String(list[i].name || "");
                                            break;
                                        }
                                    }
                                    App.play.playMoonlightApp(playCell.connId, appId, title);
                                } else if (App.play.supportsMultiStream(playCell.connId)
                                           && Boolean(App.play.multiStreamStateFor(playCell.connId).hasOtherViewer)
                                           && page.shellApi) {
                                    page.shellApi.openMultiStreamJoin(playCell.connId, playCell.pcName, appId);
                                } else {
                                    App.play.playScreenApp(playCell.connId, appId);
                                }
                            }
                            onSoundHereClicked: App.play.toggleSoundHere(playCell.connId)
                            onStopClicked: {
                                if (Boolean(playCell.modelData.showingHere))
                                    App.play.leavePlaySurface();
                                else
                                    App.play.stopScreen(playCell.connId);
                            }
                            onFixClicked: page.runPlayCardFix(playCell.modelData)
                            onContextMenuRequested: function (menuX, menuY) {
                                playContextMenu.openFor(playCard, menuX, menuY, playCell.modelData);
                            }
                        }
                    }
                }
            }
        }

        Kit.BindingCard {
            visible: page.emptyHome
            empty: true
            Layout.fillWidth: true
            Layout.maximumWidth: Math.min(Tokens.cardWidth, bodyColumn.width)
            onPrimaryActionClicked: if (page.shellApi) page.shellApi.openSetupWizard("")
        }

        HomeBindingsSection {
            Layout.fillWidth: true
            hasBindings: page.hasBindings
            featureRevision: page.featureRevision
            onEditBindingRequested: function (slotId, name) { page.openEditBinding(slotId, name); }
            onBindingContextMenuRequested: function (targetItem, menuX, menuY, data) {
                bindingContextMenu.openFor(targetItem, menuX, menuY, data);
            }
        }

        ColumnLayout {
            visible: page.hasControllers
            Layout.fillWidth: true
            spacing: Tokens.s4
            Kit.SectionHeader {
                label: qsTr("Available controllers")
                Layout.fillWidth: true
            }
            ControllerGrid {
                Layout.fillWidth: true
                shellApi: page.shellApi
                availableOnly: true
            }
        }

        ColumnLayout {
            visible: savedGrid.count > 0
            Layout.fillWidth: true
            spacing: Tokens.s4
            Kit.SectionHeader {
                label: qsTr("Available connections")
                Layout.fillWidth: true
            }
            SavedConnectionGrid {
                id: savedGrid
                Layout.fillWidth: true
                shellApi: page.shellApi
                availableOnly: true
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

    Kit.ContextMenu {
        id: playContextMenu
        property var cardData: ({})

        function openFor(targetItem, menuX, menuY, data) {
            playContextMenu.cardData = data || ({});
            playContextMenu.popupAt(targetItem, menuX, menuY);
        }

        MenuItem {
            text: qsTr("Open")
            onTriggered: page.openPcDetail(String(playContextMenu.cardData.connectionId || ""),
                                           String(playContextMenu.cardData.name || ""))
        }
        MenuItem {
            visible: String(playContextMenu.cardData.connectionId || "").length > 0
            height: visible ? implicitHeight : 0
            text: qsTr("All apps")
            onTriggered: {
                if (page.shellApi) {
                    page.shellApi.openAppLibrary(
                        String(playContextMenu.cardData.connectionId || ""),
                        String(playContextMenu.cardData.name || ""),
                        Boolean(playContextMenu.cardData.isMoonlight));
                }
            }
        }
        MenuItem {
            visible: Boolean(playContextMenu.cardData.canWake)
                     && !Boolean(playContextMenu.cardData.waking)
            height: visible ? implicitHeight : 0
            text: qsTr("Wake PC")
            onTriggered: App.connections.wakePc(String(playContextMenu.cardData.connectionId || ""), "")
        }
        MenuItem {
            visible: String(playContextMenu.cardData.fixText || "").length > 0
            height: visible ? implicitHeight : 0
            text: String(playContextMenu.cardData.fixText || "")
            onTriggered: page.runPlayCardFix(playContextMenu.cardData)
        }
        MenuItem {
            visible: Boolean(playContextMenu.cardData.showingHere)
            height: visible ? implicitHeight : 0
            text: qsTr("Show window")
            onTriggered: App.play.raisePlayWindow()
        }
        MenuItem {
            visible: Boolean(playContextMenu.cardData.canShowHere)
            height: visible ? implicitHeight : 0
            text: qsTr("Show here")
            onTriggered: {
                const cid = String(playContextMenu.cardData.connectionId || "");
                if (Boolean(playContextMenu.cardData.supportsMultiStream)
                    && Boolean(playContextMenu.cardData.hasOtherViewer)
                    && page.shellApi
                    && typeof page.shellApi.openMultiStreamJoin === "function") {
                    page.shellApi.openMultiStreamJoin(
                        cid, String(playContextMenu.cardData.name || ""), "");
                } else {
                    App.play.showScreenHere(cid);
                }
            }
        }
        MenuItem {
            visible: Boolean(playContextMenu.cardData.showSoundHere)
                     && !Boolean(playContextMenu.cardData.soundHereDisabled)
                     && Boolean(playContextMenu.cardData.actionsEnabled)
            height: visible ? implicitHeight : 0
            text: qsTr("Sound here")
            onTriggered: App.play.toggleSoundHere(String(playContextMenu.cardData.connectionId || ""))
        }
        MenuItem {
            visible: Boolean(playContextMenu.cardData.canSoundWithScreen)
            height: visible ? implicitHeight : 0
            text: qsTr("Sound with the screen")
            onTriggered: App.play.setScreenSoundRoute(
                             String(playContextMenu.cardData.connectionId || ""), "picture")
        }
        MenuItem {
            visible: Boolean(playContextMenu.cardData.showStop)
                     && Boolean(playContextMenu.cardData.actionsEnabled)
            height: visible ? implicitHeight : 0
            text: qsTr("Stop")
            onTriggered: {
                if (Boolean(playContextMenu.cardData.showingHere))
                    App.play.leavePlaySurface();
                else
                    App.play.stopScreen(String(playContextMenu.cardData.connectionId || ""));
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
                text: qsTr("events/s %1   sends/s %2")
                          .arg(App.diagnostics.eventsPerSec).arg(App.diagnostics.sendsPerSec)
            }
            Kit.LiveStat {
                text: qsTr("total %1").arg(App.diagnostics.totalSent)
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

    function openPcDetail(connId, name) {
        if (!page.shellApi || connId.length === 0)
            return;
        page.shellApi.pushDetail(Qt.resolvedUrl("PcDetailPage.qml"),
                                 name.length > 0 ? name : qsTr("PC"),
                                 { connectionId: connId });
    }

    function runPlayCardFix(data) {
        if (!data)
            return;
        const connId = String(data.connectionId || "");
        const pcName = String(data.name || "");
        const action = String(data.fixAction || "");
        if (action === "pair") {
            if (page.shellApi) {
                if (Boolean(data.isMoonlight))
                    page.shellApi.openMoonlightPairing(connId, pcName);
                else
                    page.shellApi.openSatellitePairing(connId, pcName);
            }
        } else if (action === "wake" && connId.length > 0) {
            App.connections.wakePc(connId, "");
        } else if (action === "cancelWake" && connId.length > 0) {
            App.connections.cancelWakePc(connId);
        } else if (action === "updateSatellite") {
            App.openExternalUrl(page.satelliteUrl);
        } else if (action === "updateDish") {
            App.updates.openReleaseNotes();
        } else if (action === "reconnect" && connId.length > 0) {
            App.connections.reconnectConnection(connId);
        }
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
            if (page.shellApi) {
                if (isMoonlight)
                    page.shellApi.openMoonlightPairing(connId, boundLabel);
                else
                    page.shellApi.openSatellitePairing(connId, boundLabel);
            }
            return;
        }
        if (fixKind === "reconnect") {
            if (connId.length > 0)
                App.connections.reconnectConnection(connId);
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
            App.controllers.setSlotPath(slotId, "direct");
            return;
        }
        if (recoveryKind === "retryBinding") {
            const slot = App.controllers.slotDetail(slotId);
            if (slot.exists && slot.boundConnectionId === connId && slot.bindingFailure)
                App.controllers.bindSlot(slot.slotId, connId);
            return;
        }
        if (recoveryKind === "reconnect") {
            if (connId.length > 0)
                App.connections.reconnectConnection(connId);
            return;
        }
        page.openEditBinding(slotId, name);
    }
}
