// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// AppLibraryPage — Virtualized full-page Offline Rich Game Library backed by
// C++ AppLibraryModel (top-level GridView, O(viewport) delegate memory, 32 ms
// coalesced surgical art updates, deterministic FNV-1a 8-stop fallback tiles,
// Favorites filter, High Contrast art suppression, offline WoL banner,
// ConfirmDialog-gated Close/Force Close, and Shared.StreamSettingsEditor drawer).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

FocusScope {
    id: page

    property string connectionId: ""
    property string pcName: ""
    property bool isMoonlight: false

    property int settingsRevision: 0
    property int stateRevision: 0

    property string focusedAppId: ""
    property string focusedAppName: ""
    property bool detailOpen: false
    property string selectedAppId: ""

    property string pendingCloseAppId: ""
    property string pendingCloseAppName: ""

    readonly property var connDetail: {
        void page.stateRevision;
        return page.connectionId.length > 0 ? App.connections.connectionDetail(page.connectionId) : ({});
    }
    readonly property bool pcOffline: page.connectionId.length > 0
                                      && (page.isMoonlight
                                          ? (!Boolean(page.connDetail.live) && !Boolean(page.connDetail.discovered))
                                          : (!Boolean(page.connDetail.live)
                                             && String(page.connDetail.linkState || "") !== "connected"
                                             && String(page.connDetail.linkState || "") !== "connecting"))
    readonly property bool canWakeThisPc: {
        void page.stateRevision;
        return page.pcOffline && App.connections.canWakePc(page.connectionId);
    }

    readonly property int totalAppCount: App.library.appLibraryModel.totalCount
    readonly property string headerTitle: qsTr("All apps")
    readonly property string headerSub: {
        void page.stateRevision;
        const total = page.totalAppCount;
        const pc = page.pcName.length > 0 ? page.pcName : qsTr("PC");
        if (App.library.isAppLibraryScanning(page.connectionId))
            return qsTr("%1 · Scanning library…").arg(pc);
        if (page.pcOffline)
            return total > 0 ? qsTr("%1 · Offline · %n app(s)", "", total).arg(pc) : qsTr("%1 · Offline").arg(pc);
        return total > 0 ? qsTr("%1 · %n app(s)", "", total).arg(pc) : pc;
    }

    readonly property string promptConfirmLabel: page.detailOpen ? qsTr("Select") : qsTr("Play")
    readonly property string promptSecondaryLabel: page.detailOpen ? "" : qsTr("Game settings")
    readonly property string promptTertiaryLabel: page.detailOpen ? "" : qsTr("Filter")
    readonly property string promptBackLabel: qsTr("Back")

    readonly property var shellView: StackView.view
    readonly property var shellApi: page.shellView ? page.shellView.shellApi : null

    readonly property var sortOptions: [
        { token: "default",  label: qsTr("Default") },
        { token: "recent",   label: qsTr("Recently played") },
        { token: "playtime", label: qsTr("Most played") },
        { token: "name",     label: qsTr("Name (A to Z)") }
    ]

    readonly property var filterChips: [
        { token: "all",       label: qsTr("All") },
        { token: "favorites", label: qsTr("Favorites") },
        { token: "installed", label: qsTr("Installed") },
        { token: "running",   label: qsTr("Running") },
        { token: "custom",    label: qsTr("Custom settings") }
    ]

    readonly property var selectedApp: {
        void page.stateRevision;
        const target = page.selectedAppId;
        if (target.length === 0 || page.connectionId.length === 0)
            return null;
        const src = App.library.allAppsFor(page.connectionId);
        for (let i = 0; i < src.length; ++i) {
            if (String(src[i].appId || "") === target)
                return src[i];
        }
        return null;
    }

    readonly property var selectedGameSettings: {
        void page.settingsRevision;
        if (!page.selectedApp || page.connectionId.length === 0)
            return ({});
        return App.streamSettings.gameStreamSettings(page.connectionId, String(page.selectedApp.appId || ""));
    }
    readonly property bool selectedHasOverrides: Boolean(page.selectedGameSettings.hasOverrides)
    readonly property var msState: {
        void page.stateRevision;
        return !page.isMoonlight && page.connectionId.length > 0
               ? App.play.multiStreamStateFor(page.connectionId) : ({});
    }
    readonly property int activeViewerCount: Number(page.msState && page.msState.activeViewerCount
                                                    ? page.msState.activeViewerCount : 0)
    readonly property bool selectedIsFavorite: {
        void page.stateRevision;
        return page.selectedAppId.length > 0
               && App.library.isAppFavorite(page.connectionId, page.selectedAppId);
    }

    function sourceDisplayName(srcToken) {
        const s = String(srcToken || "").toLowerCase();
        if (s === "steam") return qsTr("Steam");
        if (s === "heroic") return qsTr("Heroic");
        if (s === "lutris") return qsTr("Lutris");
        if (s === "playnite") return qsTr("Playnite");
        if (s === "epic") return qsTr("Epic");
        if (s === "gog") return qsTr("GOG");
        if (s === "xbox") return qsTr("Xbox");
        if (s === "custom") return qsTr("Custom");
        if (s === "system") return qsTr("System");
        if (s === "moonlight") return qsTr("Moonlight");
        return s.length > 0 ? (s.charAt(0).toUpperCase() + s.slice(1)) : "";
    }

    function sortLabels() {
        const out = [];
        for (let i = 0; i < page.sortOptions.length; ++i)
            out.push(page.sortOptions[i].label);
        return out;
    }

    function currentSortLabel() {
        const cur = App.library.appLibraryModel.sortMode;
        for (let i = 0; i < page.sortOptions.length; ++i) {
            if (page.sortOptions[i].token === cur)
                return page.sortOptions[i].label;
        }
        return qsTr("Default");
    }

    function sortTokenForLabel(label) {
        for (let i = 0; i < page.sortOptions.length; ++i) {
            if (page.sortOptions[i].label === label)
                return page.sortOptions[i].token;
        }
        return "default";
    }

    function applyFilterMode(mode) {
        App.library.appLibraryModel.filterMode = mode;
        App.library.appLaunchersModel.filterMode = mode;
    }

    function applySearchQuery(q) {
        App.library.appLibraryModel.searchQuery = q;
        App.library.appLaunchersModel.searchQuery = q;
    }

    function applySortMode(mode) {
        App.library.appLibraryModel.sortMode = mode;
        App.library.appLaunchersModel.sortMode = mode;
    }

    function bindPc() {
        if (page.connectionId.length === 0)
            return;
        App.library.bindAppLibraryPc(page.connectionId);
        ++page.stateRevision;
        ++page.settingsRevision;
    }

    function launchAppById(appId, appName) {
        const id = String(appId || "");
        const title = String(appName || "");
        if (id.length === 0 || page.connectionId.length === 0)
            return;
        if (page.pcOffline && page.canWakeThisPc) {
            App.connections.wakePc(page.connectionId, id);
            return;
        }
        if (page.isMoonlight) {
            App.play.playMoonlightApp(page.connectionId, id, title);
            return;
        }
        if (App.play.supportsMultiStream(page.connectionId)) {
            const ms = App.play.multiStreamStateFor(page.connectionId);
            if (ms && Boolean(ms.hasOtherViewer) && page.shellApi) {
                page.shellApi.openMultiStreamJoin(page.connectionId, page.pcName, id);
                return;
            }
        }
        App.play.playScreenApp(page.connectionId, id);
    }

    function openDetailForId(appId) {
        const id = String(appId || "");
        if (id.length === 0)
            return;
        page.selectedAppId = id;
        page.detailOpen = true;
        ++page.settingsRevision;
        ++page.stateRevision;
        if (!page.isMoonlight && page.connectionId.length > 0) {
            App.library.requestAppArt(page.connectionId, id, "hero");
            App.library.requestAppArt(page.connectionId, id, "logo");
        }
        detailDrawer.focusPlayButton();
    }

    function closeDetail() { page.detailOpen = false; }

    function requestCloseAppConfirm(appId, appName) {
        page.pendingCloseAppId = String(appId || "");
        page.pendingCloseAppName = String(appName || "");
        if (page.pendingCloseAppId.length > 0)
            libraryDialogs.openCloseConfirm();
    }

    function requestForceCloseAppConfirm(appId, appName) {
        page.pendingCloseAppId = String(appId || "");
        page.pendingCloseAppName = String(appName || "");
        if (page.pendingCloseAppId.length > 0)
            libraryDialogs.openForceCloseConfirm();
    }

    function handleGamepadBack() {
        if (libraryDialogs.closeOpenDialog())
            return true;
        if (page.detailOpen) {
            page.closeDetail();
            return true;
        }
        return false;
    }

    function updateSelectedGameSetting(patch) {
        if (page.selectedAppId.length === 0 || page.connectionId.length === 0)
            return;
        App.streamSettings.setGameStreamSettings(page.connectionId, page.selectedAppId, patch);
        ++page.settingsRevision;
    }

    function resetSelectedGameField(key) {
        const patch = {};
        patch[key] = "__inherit__";
        page.updateSelectedGameSetting(patch);
    }

    function resetSelectedGameAll() {
        if (page.selectedAppId.length === 0 || page.connectionId.length === 0)
            return;
        App.streamSettings.resetGameStreamSettings(page.connectionId, page.selectedAppId);
        ++page.settingsRevision;
    }

    signal focusSearchRequested()

    onConnectionIdChanged: {
        page.bindPc();
        if (page.connectionId.length > 0)
            App.library.refreshAppLibrary(page.connectionId);
    }

    Component.onCompleted: {
        page.applySearchQuery("");
        page.applyFilterMode("all");
        page.applySortMode("default");
        page.bindPc();
        if (page.connectionId.length > 0)
            App.library.refreshAppLibrary(page.connectionId);
    }

    Connections { target: App.play; function onScreenStateChanged() { ++page.stateRevision; } }
    Connections {
        target: App
        function onStateChanged() { ++page.stateRevision; }
        function onGamepadSecondary() {
            if (!page.visible || App.play.playSurfaceOpen)
                return;
            if (page.detailOpen) {
                page.closeDetail();
                return;
            }
            const targetId = page.focusedAppId.length > 0
                ? page.focusedAppId
                : (App.library.appLibraryModel.firstAppId().length > 0
                   ? App.library.appLibraryModel.firstAppId()
                   : App.library.appLaunchersModel.firstAppId());
            if (targetId.length > 0)
                page.openDetailForId(targetId);
        }
        function onGamepadTertiary() {
            if (!page.visible || App.play.playSurfaceOpen)
                return;
            if (page.detailOpen)
                page.closeDetail();
            page.focusSearchRequested();
        }
    }
    Connections {
        target: App.connections
        function onStateChanged() { ++page.stateRevision; }
        function onMoonlightChanged() { if (page.isMoonlight) ++page.stateRevision; }
        function onMoonlightAppsChanged(uuid) { if (uuid === page.connectionId) page.bindPc(); }
    }
    Connections {
        target: App.streamSettings
        function onStreamSettingsChanged() { ++page.settingsRevision; }
        function onDisplayCapabilitiesChanged() { ++page.settingsRevision; }
    }

    Keys.onEscapePressed: function (event) {
        if (page.detailOpen) {
            page.closeDetail();
            event.accepted = true;
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: Tokens.s0

        GridView {
            id: posterGrid
            objectName: "appLibraryPosterGrid"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            leftMargin: Tokens.pagePadding
            rightMargin: Tokens.pagePadding
            topMargin: Tokens.s4
            bottomMargin: Tokens.pagePadding
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            readonly property int availW: Math.min(
                Tokens.contentMaxGrid,
                Math.max(Tokens.posterCardMinWidth, posterGrid.width - 2 * Tokens.pagePadding))
            readonly property int cols: Math.max(
                1,
                Math.floor((posterGrid.availW + Tokens.cardGap)
                           / (Tokens.posterCardMinWidth + Tokens.cardGap)))
            readonly property int cardW: Math.max(
                Tokens.posterCardMinWidth,
                Math.floor((posterGrid.availW - (posterGrid.cols - 1) * Tokens.cardGap)
                           / posterGrid.cols))
            readonly property int cardH: Math.round(posterGrid.cardW * 3 / 2)

            cellWidth: posterGrid.cardW + Tokens.cardGap
            cellHeight: posterGrid.cardH + Tokens.cardGap
            cacheBuffer: posterGrid.cellHeight * 2

            model: App.library.appLibraryModel

            header: Item {
                id: headerWrap
                width: posterGrid.availW
                height: headerCol.implicitHeight + Tokens.s4

                Connections {
                    target: page
                    function onFocusSearchRequested() { headerBar.focusSearch(); }
                }

                ColumnLayout {
                    id: headerCol
                    width: parent.width
                    spacing: Tokens.sectionGap

                    AppLibraryHeaderBar {
                        id: headerBar
                        Layout.fillWidth: true
                        connectionId: page.connectionId
                        pcName: page.pcName
                        pcOffline: page.pcOffline
                        canWakeThisPc: page.canWakeThisPc
                        waking: page.connDetail.waking === true
                        wakeStillWaiting: page.connDetail.wakeStillWaiting === true
                        wakeTimedOut: page.connDetail.wakeTimedOut === true
                        totalAppCount: page.totalAppCount
                        sortLabelsList: page.sortLabels()
                        currentSortLabel: page.currentSortLabel()
                        filterChips: page.filterChips
                        onSearchChanged: function (q) { page.applySearchQuery(q); }
                        onSortLabelPicked: function (label) { page.applySortMode(page.sortTokenForLabel(label)); }
                        onFilterPicked: function (token) { page.applyFilterMode(token); }
                        onClearFiltersRequested: {
                            page.applySearchQuery("");
                            page.applyFilterMode("all");
                        }
                    }

                    AppLibraryLauncherRow {
                        Layout.fillWidth: true
                        connectionId: page.connectionId
                        settingsRevision: page.settingsRevision
                        onAppFocused: function (appId, appName) {
                            page.focusedAppId = appId;
                            page.focusedAppName = appName;
                        }
                        onLaunchRequested: function (appId, appName) { page.launchAppById(appId, appName); }
                        onDetailRequested: function (appId) { page.openDetailForId(appId); }
                        onContextMenuRequested: function (targetItem, menuX, menuY, data) {
                            libraryDialogs.openContextMenu(targetItem, menuX, menuY, data);
                        }
                    }

                    Kit.SectionHeader {
                        visible: App.library.appLibraryModel.count > 0
                        label: qsTr("Games")
                        Layout.fillWidth: true
                    }
                }
            }

            delegate: Item {
                id: cellHost
                required property string appId
                required property string name
                required property string monogram
                required property int fallbackPaletteIdx
                required property string source
                required property string artUrl
                required property bool hasArt
                required property bool artAvailable
                required property bool running
                required property bool closable
                required property bool favorite
                required property bool hdrSupported
                required property bool hasCustomSettings

                width: posterGrid.cellWidth
                height: posterGrid.cellHeight

                AppLibraryPosterCard {
                    width: posterGrid.cardW
                    height: posterGrid.cardH
                    connectionId: page.connectionId
                    settingsRevision: page.settingsRevision
                    appId: cellHost.appId
                    name: cellHost.name
                    monogram: cellHost.monogram
                    fallbackPaletteIdx: cellHost.fallbackPaletteIdx
                    sourceName: page.sourceDisplayName(cellHost.source)
                    artUrl: cellHost.artUrl
                    hasArt: cellHost.hasArt
                    artAvailable: cellHost.artAvailable
                    running: cellHost.running
                    closable: cellHost.closable
                    favorite: cellHost.favorite
                    hdrSupported: cellHost.hdrSupported
                    hasCustomSettings: cellHost.hasCustomSettings
                    onAppFocused: function (appId, appName) {
                        page.focusedAppId = appId;
                        page.focusedAppName = appName;
                    }
                    onLaunchRequested: function (appId, appName) { page.launchAppById(appId, appName); }
                    onDetailRequested: function (appId) { page.openDetailForId(appId); }
                    onContextMenuRequested: function (targetItem, menuX, menuY, data) {
                        libraryDialogs.openContextMenu(targetItem, menuX, menuY, data);
                    }
                }
            }
        }

        AppLibraryDetailDrawer {
            id: detailDrawer
            detailOpen: page.detailOpen
            selectedApp: page.selectedApp
            selectedSourceName: page.selectedApp ? page.sourceDisplayName(page.selectedApp.source) : ""
            pcOffline: page.pcOffline
            canWakeThisPc: page.canWakeThisPc
            msState: page.msState
            selectedIsFavorite: page.selectedIsFavorite
            selectedHasOverrides: page.selectedHasOverrides
            selectedGameSettings: page.selectedGameSettings
            onCloseRequested: page.closeDetail()
            onLaunchRequested: function (appId, appName) { page.launchAppById(appId, appName); }
            onToggleFavoriteRequested: {
                App.library.toggleAppFavorite(page.connectionId, page.selectedAppId);
                ++page.stateRevision;
            }
            onCloseAppRequested: function (appId, appName) { page.requestCloseAppConfirm(appId, appName); }
            onResetAllRequested: page.resetSelectedGameAll()
            onSettingChanged: function (patch) { page.updateSelectedGameSetting(patch); }
            onFieldReset: function (fieldKey) { page.resetSelectedGameField(fieldKey); }
        }
    }

    AppLibraryDialogs {
        id: libraryDialogs
        connectionId: page.connectionId
        pendingCloseAppId: page.pendingCloseAppId
        pendingCloseAppName: page.pendingCloseAppName
        activeViewerCount: page.activeViewerCount
        onLaunchRequested: function (appId, appName) { page.launchAppById(appId, appName); }
        onDetailRequested: function (appId) { page.openDetailForId(appId); }
        onFavoriteToggled: function (appId) {
            App.library.toggleAppFavorite(page.connectionId, appId);
            ++page.stateRevision;
        }
        onCloseConfirmRequested: function (appId, appName) { page.requestCloseAppConfirm(appId, appName); }
        onForceCloseConfirmRequested: function (appId, appName) { page.requestForceCloseAppConfirm(appId, appName); }
    }
}
