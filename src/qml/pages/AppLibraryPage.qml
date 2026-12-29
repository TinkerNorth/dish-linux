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
import QtQuick.Window
import "../kit" as Kit
import "../shared" as Shared
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: page

    property string connectionId: ""
    property string pcName: ""
    property bool isMoonlight: false

    property int settingsRevision: 0
    property int stateRevision: 0

    // Focused card tracking for gamepad X ("Game settings")
    property string focusedAppId: ""
    property string focusedAppName: ""
    // Trailing 340 px Game Detail & Settings Drawer state
    property bool detailOpen: false
    property string selectedAppId: ""

    // Pending ConfirmDialog target for Close / Force Close
    property string pendingCloseAppId: ""
    property string pendingCloseAppName: ""

    readonly property var connDetail: {
        void page.stateRevision;
        return page.connectionId.length > 0 ? App.connections.connectionDetail(page.connectionId) : ({});
    }
    readonly property bool pcOffline: page.connectionId.length > 0
                                      && !Boolean(page.connDetail.live)
                                      && String(page.connDetail.linkState || "") !== "connected"
                                      && String(page.connDetail.linkState || "") !== "connecting"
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

    // Dynamic SteamOS / Handheld prompt bar bindings read by AppShell.qml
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
        if (s === "steam")
            return qsTr("Steam");
        if (s === "heroic")
            return qsTr("Heroic");
        if (s === "lutris")
            return qsTr("Lutris");
        if (s === "playnite")
            return qsTr("Playnite");
        if (s === "epic")
            return qsTr("Epic");
        if (s === "gog")
            return qsTr("GOG");
        if (s === "xbox")
            return qsTr("Xbox");
        if (s === "custom")
            return qsTr("Custom");
        if (s === "system")
            return qsTr("System");
        if (s === "moonlight")
            return qsTr("Moonlight");
        return s.length > 0 ? (s.charAt(0).toUpperCase() + s.slice(1)) : "";
    }

    function formatPlaytime(minutes) {
        const m = Number(minutes || 0);
        if (m <= 0)
            return "";
        if (m < 60)
            return qsTr("%1 min").arg(m);
        const hours = (m / 60.0).toFixed(m >= 600 ? 0 : 1);
        return qsTr("%1 hrs").arg(hours);
    }

    function formatLastPlayed(epochSec) {
        const sec = Number(epochSec || 0);
        if (sec <= 0)
            return "";
        return Qt.formatDate(new Date(sec * 1000), Locale.ShortFormat);
    }

    function formatInstallSize(bytes) {
        const b = Number(bytes || 0);
        if (b <= 0)
            return "";
        const gb = b / (1024 * 1024 * 1024);
        if (gb >= 1.0)
            return qsTr("%1 GB").arg(gb.toFixed(gb >= 10.0 ? 0 : 1));
        const mb = Math.max(1, Math.round(b / (1024 * 1024)));
        return qsTr("%1 MB").arg(mb);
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
        drawerPlayBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function closeDetail() {
        page.detailOpen = false;
    }

    function requestCloseAppConfirm(appId, appName) {
        page.pendingCloseAppId = String(appId || "");
        page.pendingCloseAppName = String(appName || "");
        if (page.pendingCloseAppId.length > 0)
            closeAppConfirm.open();
    }

    function requestForceCloseAppConfirm(appId, appName) {
        page.pendingCloseAppId = String(appId || "");
        page.pendingCloseAppName = String(appName || "");
        if (page.pendingCloseAppId.length > 0)
            forceCloseAppConfirm.open();
    }

    function handleGamepadBack() {
        if (closeAppConfirm.opened) {
            closeAppConfirm.close();
            return true;
        }
        if (forceCloseAppConfirm.opened) {
            forceCloseAppConfirm.close();
            return true;
        }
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
            if (posterGrid.headerItem)
                posterGrid.headerItem.focusSearch();
        }
    }
    Connections {
        target: App.connections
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

    component DrawerPill: AbstractButton {
        id: dp
        property bool activeState: false

        leftPadding: Tokens.s3
        rightPadding: Tokens.s3
        topPadding: Tokens.s1
        bottomPadding: Tokens.s1
        implicitHeight: Math.max(Tokens.minTouch - Tokens.s2,
                                 dpText.implicitHeight + dp.topPadding + dp.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        opacity: dp.enabled ? 1.0 : Tokens.disabledOpacity
        Accessible.role: Accessible.Button
        Accessible.name: dp.text
        Accessible.checkable: true
        Accessible.checked: dp.activeState

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: dp.activeState ? Theme.primaryFill
                     : dp.hovered ? Theme.hoverWash
                     : Theme.surfaceDim
                border.width: 1
                border.color: dp.activeState ? Theme.primary : Theme.outline
            }
            Face.FocusFace {
                active: dp.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: Theme.focusRing
            }
        }

        contentItem: Text {
            id: dpText
            text: dp.text
            font.pixelSize: Tokens.textDetail
            font.weight: dp.activeState ? Font.DemiBold : Font.Normal
            color: dp.activeState ? Theme.onPrimaryFill : Theme.onSurface
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: Tokens.s0

        // ── Top-level virtualized GridView for O(viewport) memory at 500+ games ──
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
                Math.max(Tokens.posterCardMinWidth,
                         posterGrid.width - 2 * Tokens.pagePadding))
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

                function focusSearch() {
                    searchField.forceActiveFocus(Qt.TabFocusReason);
                }

                ColumnLayout {
                    id: headerCol
                    width: parent.width
                    spacing: Tokens.sectionGap

                    // Offline WoL banner so offline cached library stays actionable
                    Kit.Callout {
                        visible: page.pcOffline
                        Layout.fillWidth: true
                        tone: Kit.Callout.Warning
                        text: page.canWakeThisPc
                              ? qsTr("%1 is offline. Pick any game to wake it and start playing.").arg(page.pcName)
                              : qsTr("%1 is offline. Showing your cached library.").arg(page.pcName)

                        Kit.OutlineButton {
                            visible: page.canWakeThisPc
                            size: Kit.DishButton.Small
                            text: qsTr("Wake PC")
                            onClicked: App.connections.wakePc(page.connectionId, "")
                        }
                    }

                    // Search, sort, refresh, and filter bar
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.KitTextField {
                                id: searchField
                                objectName: "appLibrarySearchField"
                                width: Math.min(Tokens.cardWidth,
                                                Math.max(Tokens.posterCardMinWidth, headerCol.width))
                                placeholderText: qsTr("Search library")
                                Accessible.name: qsTr("Search library")
                                text: App.library.appLibraryModel.searchQuery
                                onTextChanged: page.applySearchQuery(text)
                            }

                            Kit.ComboButton {
                                id: sortCombo
                                objectName: "appLibrarySortCombo"
                                options: page.sortLabels()
                                value: page.currentSortLabel()
                                onPicked: function (label) {
                                    page.applySortMode(page.sortTokenForLabel(label));
                                }
                            }

                            Kit.OutlineButton {
                                objectName: "appLibraryRefreshButton"
                                size: Kit.DishButton.Small
                                enabled: !App.library.isAppLibraryScanning(page.connectionId) && !page.pcOffline
                                text: App.library.isAppLibraryScanning(page.connectionId)
                                      ? qsTr("Scanning library…")
                                      : qsTr("Refresh library")
                                onClicked: App.library.refreshAppLibrary(page.connectionId)
                            }
                        }

                        Flow {
                            id: filterChipFlow
                            objectName: "appLibraryFilterChips"
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Repeater {
                                model: page.filterChips
                                delegate: DrawerPill {
                                    required property var modelData
                                    text: String(modelData.label || "")
                                    activeState: App.library.appLibraryModel.filterMode === String(modelData.token || "all")
                                    onClicked: page.applyFilterMode(String(modelData.token || "all"))
                                }
                            }
                        }
                    }

                    // Empty state
                    Kit.EmptyState {
                        visible: App.library.appLaunchersModel.count === 0 && App.library.appLibraryModel.count === 0
                        Layout.fillWidth: true
                        glyph: "apps"
                        title: page.totalAppCount === 0
                               ? qsTr("No apps reported yet")
                               : qsTr("No matching games")
                        body: page.totalAppCount === 0
                              ? qsTr("Connect to this PC or refresh the library to load installed games and launchers.")
                              : qsTr("Try clearing your search or choosing another filter.")
                        actionText: page.totalAppCount === 0
                                    ? qsTr("Refresh library")
                                    : qsTr("Show all")
                        showAction: true
                        onActionRequested: {
                            if (page.totalAppCount === 0) {
                                App.library.refreshAppLibrary(page.connectionId);
                            } else {
                                page.applySearchQuery("");
                                page.applyFilterMode("all");
                            }
                        }
                    }

                    // Pinned 16:9 widescreen launcher row
                    ColumnLayout {
                        visible: App.library.appLaunchersModel.count > 0
                        Layout.fillWidth: true
                        spacing: Tokens.s4

                        Kit.SectionHeader {
                            label: qsTr("Desktop and launchers")
                            Layout.fillWidth: true
                        }

                        Flow {
                            id: launcherFlow
                            objectName: "appLibraryLauncherRow"
                            Layout.fillWidth: true
                            spacing: Tokens.cardGap

                            readonly property int lCardW: Math.min(
                                Tokens.cardMinWidth,
                                Math.max(Tokens.posterCardMinWidth,
                                         Math.floor((launcherFlow.width - Tokens.cardGap) / 2)))

                            Repeater {
                                model: App.library.appLaunchersModel
                                delegate: AbstractButton {
                                    id: launcherCard
                                    required property string appId
                                    required property string name
                                    required property string glyph
                                    required property string artUrl
                                    required property string heroArtUrl
                                    required property string artAspect
                                    required property int fallbackPaletteIdx
                                    required property bool running
                                    required property bool closable
                                    required property bool favorite
                                    required property bool hasCustomSettings

                                    readonly property string effectiveArtUrl:
                                        launcherCard.heroArtUrl.length > 0
                                        ? launcherCard.heroArtUrl
                                        : launcherCard.artUrl
                                    readonly property bool hasCustom: launcherCard.hasCustomSettings
                                        || (page.settingsRevision >= 0
                                            && App.streamSettings.hasGameStreamOverrides(page.connectionId, launcherCard.appId))
                                    readonly property bool hasArtReady: !Theme.highContrast
                                                                        && launcherImg.status === Image.Ready

                                    width: launcherFlow.lCardW
                                    height: Math.round(launcherCard.width * 9 / 16)
                                    padding: Tokens.s0
                                    hoverEnabled: true
                                    focusPolicy: Qt.StrongFocus
                                    scale: (App.handheldMode && launcherCard.activeFocus)
                                           ? Tokens.handheldFocusScale : 1.0

                                    Behavior on scale {
                                        NumberAnimation {
                                            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                            easing.type: Easing.OutCubic
                                        }
                                    }

                                    Accessible.role: Accessible.Button
                                    Accessible.name: launcherCard.name

                                    onActiveFocusChanged: {
                                        if (launcherCard.activeFocus) {
                                            page.focusedAppId = launcherCard.appId;
                                            page.focusedAppName = launcherCard.name;
                                        }
                                    }
                                    onClicked: page.launchAppById(launcherCard.appId, launcherCard.name)

                                    Keys.onPressed: function (event) {
                                        if (event.key === Qt.Key_Menu
                                            || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                                            cardContextMenu.openFor(launcherCard, launcherCard.width / 2,
                                                                    launcherCard.height / 2, {
                                                appId: launcherCard.appId,
                                                name: launcherCard.name,
                                                running: launcherCard.running,
                                                closable: launcherCard.closable,
                                                favorite: launcherCard.favorite
                                            });
                                            event.accepted = true;
                                        }
                                    }

                                    TapHandler {
                                        acceptedButtons: Qt.RightButton
                                        onTapped: function (eventPoint) {
                                            cardContextMenu.openFor(launcherCard,
                                                                    eventPoint.position.x,
                                                                    eventPoint.position.y, {
                                                appId: launcherCard.appId,
                                                name: launcherCard.name,
                                                running: launcherCard.running,
                                                closable: launcherCard.closable,
                                                favorite: launcherCard.favorite
                                            });
                                        }
                                    }

                                    background: Rectangle {
                                        radius: Tokens.radiusTile
                                        gradient: Gradient {
                                            GradientStop {
                                                position: 0.0
                                                color: Theme.highContrast
                                                       ? Theme.surfaceDim
                                                       : Theme.fallbackStopStart(launcherCard.fallbackPaletteIdx)
                                            }
                                            GradientStop {
                                                position: 1.0
                                                color: Theme.highContrast
                                                       ? Theme.surfaceDim
                                                       : Theme.fallbackStopEnd(launcherCard.fallbackPaletteIdx)
                                            }
                                        }
                                        border.width: launcherCard.visualFocus ? 2 : 1
                                        border.color: launcherCard.visualFocus ? Theme.focusRing
                                                    : launcherCard.running ? Theme.primary
                                                    : Theme.outlineSubtle
                                        clip: true

                                        Image {
                                            id: launcherImg
                                            anchors.fill: parent
                                            source: Theme.highContrast ? "" : launcherCard.effectiveArtUrl
                                            sourceSize.width: Math.round(launcherCard.width * Screen.devicePixelRatio)
                                            sourceSize.height: Math.round(launcherCard.height * Screen.devicePixelRatio)
                                            fillMode: launcherCard.artAspect === "2:3"
                                                      ? Image.PreserveAspectFit
                                                      : Image.PreserveAspectCrop
                                            asynchronous: true
                                            cache: true
                                            visible: status === Image.Ready
                                        }

                                        Rectangle {
                                            visible: launcherCard.hasArtReady
                                            anchors.fill: parent
                                            gradient: Gradient {
                                                GradientStop { position: 0.0; color: Theme.artTopScrim }
                                                GradientStop { position: 0.45; color: Theme.alpha(Theme.artScrim, 0.55) }
                                                GradientStop { position: 1.0; color: Theme.artScrim }
                                            }
                                        }

                                        Kit.BrandGlyph {
                                            visible: !launcherCard.hasArtReady
                                            anchors.centerIn: parent
                                            anchors.verticalCenterOffset: -Tokens.s4
                                            width: Tokens.glyphLg
                                            height: Tokens.glyphLg
                                            glyph: launcherCard.glyph || "app-desktop"
                                            tintColor: Theme.highContrast ? Theme.glyph : Theme.artOnScrim
                                        }

                                        Rectangle {
                                            visible: launcherCard.running || launcherCard.hasCustom
                                            anchors.top: parent.top
                                            anchors.left: parent.left
                                            anchors.margins: Tokens.s3
                                            implicitWidth: lBadgeRow.implicitWidth + Tokens.s4
                                            implicitHeight: lBadgeRow.implicitHeight + Tokens.s2
                                            radius: Tokens.radiusPill
                                            color: Theme.artScrim

                                            RowLayout {
                                                id: lBadgeRow
                                                anchors.centerIn: parent
                                                spacing: Tokens.s2

                                                Kit.StatusMark {
                                                    visible: launcherCard.running
                                                    token: "success"
                                                }
                                                Label {
                                                    text: launcherCard.running ? qsTr("Running") : qsTr("Custom")
                                                    font.pixelSize: Tokens.textCaption
                                                    font.weight: Font.DemiBold
                                                    color: Theme.artOnScrim
                                                }
                                            }
                                        }

                                        AbstractButton {
                                            id: launcherGearBtn
                                            visible: launcherCard.hovered || launcherGearBtn.hovered
                                                     || launcherCard.activeFocus
                                            anchors.top: parent.top
                                            anchors.right: parent.right
                                            anchors.margins: Tokens.s2
                                            implicitWidth: Tokens.minTouch
                                            implicitHeight: Tokens.minTouch
                                            hoverEnabled: true
                                            focusPolicy: Qt.StrongFocus
                                            Accessible.role: Accessible.Button
                                            Accessible.name: qsTr("Game settings")
                                            onClicked: page.openDetailForId(launcherCard.appId)

                                            background: Rectangle {
                                                radius: Tokens.radiusButton
                                                color: launcherGearBtn.hovered ? Theme.primaryFill : Theme.artScrim
                                                border.width: 1
                                                border.color: launcherGearBtn.visualFocus ? Theme.focusRing : Theme.outline
                                            }
                                            contentItem: Item {
                                                Kit.BrandGlyph {
                                                    anchors.centerIn: parent
                                                    width: Tokens.glyphSm
                                                    height: Tokens.glyphSm
                                                    glyph: "gear"
                                                    tintColor: Theme.artOnScrim
                                                }
                                            }
                                        }

                                        RowLayout {
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            anchors.margins: Tokens.s4
                                            spacing: Tokens.s2

                                            Label {
                                                Layout.fillWidth: true
                                                text: launcherCard.name
                                                color: Theme.highContrast ? Theme.onSurface : Theme.artOnScrim
                                                font.pixelSize: Tokens.textBase
                                                font.weight: Font.DemiBold
                                                elide: Text.ElideRight
                                            }

                                            Label {
                                                visible: launcherCard.hovered && !App.handheldMode
                                                text: qsTr("Play")
                                                color: Theme.primary
                                                font.pixelSize: Tokens.textDetail
                                                font.weight: Font.DemiBold
                                            }
                                        }
                                    }
                                }
                            }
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

                AbstractButton {
                    id: posterCard
                    width: posterGrid.cardW
                    height: posterGrid.cardH
                    padding: Tokens.s0
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    scale: (App.handheldMode && posterCard.activeFocus)
                           ? Tokens.handheldFocusScale : 1.0

                    readonly property string sourceName: page.sourceDisplayName(cellHost.source)
                    readonly property bool hasCustom: cellHost.hasCustomSettings
                        || (page.settingsRevision >= 0
                            && App.streamSettings.hasGameStreamOverrides(page.connectionId, cellHost.appId))
                    readonly property bool hasArtReady: !Theme.highContrast
                                                        && coverImg.status === Image.Ready

                    Behavior on scale {
                        NumberAnimation {
                            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                            easing.type: Easing.OutCubic
                        }
                    }

                    Accessible.role: Accessible.Button
                    Accessible.name: cellHost.name

                    Component.onCompleted: {
                        if (cellHost.artAvailable && !cellHost.hasArt
                            && page.connectionId.length > 0 && cellHost.appId.length > 0) {
                            App.library.requestAppArt(page.connectionId, cellHost.appId, "cover");
                        }
                    }

                    onActiveFocusChanged: {
                        if (posterCard.activeFocus) {
                            page.focusedAppId = cellHost.appId;
                            page.focusedAppName = cellHost.name;
                        }
                    }
                    onClicked: page.launchAppById(cellHost.appId, cellHost.name)

                    Keys.onPressed: function (event) {
                        if (event.key === Qt.Key_Menu
                            || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                            cardContextMenu.openFor(posterCard, posterCard.width / 2,
                                                    posterCard.height / 2, {
                                appId: cellHost.appId,
                                name: cellHost.name,
                                running: cellHost.running,
                                closable: cellHost.closable,
                                favorite: cellHost.favorite
                            });
                            event.accepted = true;
                        }
                    }

                    TapHandler {
                        acceptedButtons: Qt.RightButton
                        onTapped: function (eventPoint) {
                            cardContextMenu.openFor(posterCard,
                                                    eventPoint.position.x,
                                                    eventPoint.position.y, {
                                appId: cellHost.appId,
                                name: cellHost.name,
                                running: cellHost.running,
                                closable: cellHost.closable,
                                favorite: cellHost.favorite
                            });
                        }
                    }

                    background: Rectangle {
                        radius: Tokens.radiusTile
                        gradient: Gradient {
                            GradientStop {
                                position: 0.0
                                color: Theme.highContrast
                                       ? Theme.surfaceDim
                                       : Theme.fallbackStopStart(cellHost.fallbackPaletteIdx)
                            }
                            GradientStop {
                                position: 1.0
                                color: Theme.highContrast
                                       ? Theme.surfaceDim
                                       : Theme.fallbackStopEnd(cellHost.fallbackPaletteIdx)
                            }
                        }
                        border.width: posterCard.visualFocus ? 2 : 1
                        border.color: posterCard.visualFocus ? Theme.focusRing
                                    : cellHost.running ? Theme.primary
                                    : Theme.outlineSubtle
                        clip: true

                        Image {
                            id: coverImg
                            anchors.fill: parent
                            source: Theme.highContrast ? "" : cellHost.artUrl
                            sourceSize.width: Math.round(posterGrid.cardW * Screen.devicePixelRatio)
                            sourceSize.height: Math.round(posterGrid.cardH * Screen.devicePixelRatio)
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            cache: true
                            visible: status === Image.Ready
                        }

                        Rectangle {
                            visible: posterCard.hasArtReady
                            anchors.fill: parent
                            gradient: Gradient {
                                GradientStop { position: 0.0; color: Theme.artTopScrim }
                                GradientStop { position: 0.55; color: Theme.alpha(Theme.artScrim, 0.45) }
                                GradientStop { position: 1.0; color: Theme.artScrim }
                            }
                        }

                        // Deterministic FNV-1a monogram fallback when no art or HC mode
                        Rectangle {
                            visible: !posterCard.hasArtReady
                            anchors.centerIn: parent
                            anchors.verticalCenterOffset: -Tokens.s6
                            width: Tokens.glyphXl + Tokens.s4
                            height: Tokens.glyphXl + Tokens.s4
                            radius: Tokens.radiusCard
                            color: Theme.highContrast ? Theme.surface : Theme.alpha(Theme.artScrim, 0.5)
                            border.width: 1
                            border.color: Theme.outlineSubtle

                            Text {
                                anchors.centerIn: parent
                                text: cellHost.monogram || "G"
                                font.pixelSize: Tokens.textTitle
                                font.weight: Font.DemiBold
                                color: Theme.highContrast ? Theme.primary : Theme.artOnScrim
                            }
                        }

                        // Top-left badge (Running > Favorite > Custom > HDR)
                        Rectangle {
                            visible: cellHost.running || cellHost.favorite
                                     || posterCard.hasCustom || cellHost.hdrSupported
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: Tokens.s2
                            implicitWidth: pLeftRow.implicitWidth + Tokens.s4
                            implicitHeight: pLeftRow.implicitHeight + Tokens.s2
                            radius: Tokens.radiusPill
                            color: Theme.artScrim

                            RowLayout {
                                id: pLeftRow
                                anchors.centerIn: parent
                                spacing: Tokens.s2

                                Kit.StatusMark {
                                    visible: cellHost.running
                                    token: "success"
                                }
                                Label {
                                    text: cellHost.running ? qsTr("Running")
                                        : cellHost.favorite ? qsTr("Favorite")
                                        : posterCard.hasCustom ? qsTr("Custom")
                                        : qsTr("HDR")
                                    font.pixelSize: Tokens.textCaption
                                    font.weight: Font.DemiBold
                                    color: Theme.artOnScrim
                                }
                            }
                        }

                        AbstractButton {
                            id: posterGearBtn
                            objectName: "posterCardGearButton"
                            visible: posterCard.hovered || posterGearBtn.hovered
                                     || posterCard.activeFocus
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.margins: Tokens.s2
                            implicitWidth: Tokens.minTouch
                            implicitHeight: Tokens.minTouch
                            hoverEnabled: true
                            focusPolicy: Qt.StrongFocus
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("Game settings")
                            onClicked: page.openDetailForId(cellHost.appId)

                            background: Rectangle {
                                radius: Tokens.radiusButton
                                color: posterGearBtn.hovered ? Theme.primaryFill : Theme.artScrim
                                border.width: 1
                                border.color: posterGearBtn.visualFocus ? Theme.focusRing : Theme.outline
                            }
                            contentItem: Item {
                                Kit.BrandGlyph {
                                    anchors.centerIn: parent
                                    width: Tokens.glyphSm
                                    height: Tokens.glyphSm
                                    glyph: "gear"
                                    tintColor: Theme.artOnScrim
                                }
                            }
                        }

                        ColumnLayout {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: Tokens.s3
                            spacing: Tokens.s1

                            Label {
                                Layout.fillWidth: true
                                text: cellHost.name
                                color: Theme.highContrast ? Theme.onSurface : Theme.artOnScrim
                                font.pixelSize: Tokens.textDetail
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                visible: (!posterCard.hasArtReady && posterCard.sourceName.length > 0)
                                         || (posterCard.hovered && !App.handheldMode)
                                spacing: Tokens.s2

                                Label {
                                    Layout.fillWidth: true
                                    visible: !posterCard.hasArtReady && posterCard.sourceName.length > 0
                                    text: posterCard.sourceName
                                    color: Theme.highContrast ? Theme.muted : Theme.artOnScrim
                                    font.pixelSize: Tokens.textCaption
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: posterCard.hovered && !App.handheldMode
                                    text: qsTr("Play")
                                    color: Theme.primary
                                    font.pixelSize: Tokens.textCaption
                                    font.weight: Font.DemiBold
                                }
                            }
                        }
                    }
                }
            }
        }

        // ── Trailing 340 px Game Detail & Settings Drawer ────────────────────
        Rectangle {
            id: detailDrawer
            objectName: "appLibraryDetailDrawer"
            visible: page.detailOpen && page.selectedApp !== null
            Layout.fillHeight: true
            Layout.preferredWidth: detailDrawer.visible ? Tokens.desktopInspectorWidth : 0
            color: Theme.surface
            clip: true

            Rectangle {
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 1
                color: Theme.outline
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: Tokens.s0

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.round(Tokens.desktopInspectorWidth * 9 / 16)
                    color: Theme.surfaceDim
                    clip: true

                    Image {
                        id: heroImg
                        anchors.fill: parent
                        source: !Theme.highContrast && page.selectedApp
                                ? String(page.selectedApp.heroArtUrl || page.selectedApp.artUrl || "")
                                : ""
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        cache: true
                        visible: status === Image.Ready
                    }

                    Rectangle {
                        anchors.fill: parent
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: Theme.artTopScrim }
                            GradientStop { position: 1.0; color: Theme.artScrim }
                        }
                    }

                    AbstractButton {
                        id: closeDrawerBtn
                        objectName: "appLibraryDrawerCloseButton"
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: Tokens.s3
                        implicitWidth: Tokens.minTouch
                        implicitHeight: Tokens.minTouch
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Close")
                        onClicked: page.closeDetail()

                        background: Rectangle {
                            radius: Tokens.radiusButton
                            color: closeDrawerBtn.hovered ? Theme.primaryFill : Theme.artScrim
                            border.width: closeDrawerBtn.visualFocus ? 2 : 1
                            border.color: closeDrawerBtn.visualFocus ? Theme.focusRing : Theme.outline
                        }
                        contentItem: Text {
                            text: "×"
                            font.pixelSize: Tokens.textHeading
                            color: Theme.artOnScrim
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: Tokens.s4
                        spacing: Tokens.s1

                        Label {
                            Layout.fillWidth: true
                            text: page.selectedApp ? String(page.selectedApp.name || "") : ""
                            color: Theme.artOnScrim
                            font.pixelSize: Tokens.textHeading
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }

                        Label {
                            visible: text.length > 0
                            text: {
                                if (!page.selectedApp)
                                    return "";
                                const parts = [];
                                const src = page.sourceDisplayName(page.selectedApp.source);
                                if (src.length > 0)
                                    parts.push(src);
                                const pt = page.formatPlaytime(page.selectedApp.playtimeMinutes);
                                if (pt.length > 0)
                                    parts.push(pt);
                                const sz = page.formatInstallSize(page.selectedApp.sizeOnDiskBytes);
                                if (sz.length > 0)
                                    parts.push(sz);
                                const lp = page.formatLastPlayed(page.selectedApp.lastPlayed);
                                if (lp.length > 0)
                                    parts.push(lp);
                                return parts.join(" · ");
                            }
                            color: Theme.artOnScrim
                            font.pixelSize: Tokens.textCaption
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                }

                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: width
                    contentHeight: drawerCol.implicitHeight + Tokens.s8
                    boundsBehavior: Flickable.StopAtBounds

                    ColumnLayout {
                        id: drawerCol
                        width: parent.width - Tokens.s8
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.top: parent.top
                        anchors.topMargin: Tokens.s4
                        spacing: Tokens.s4

                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Kit.KitButton {
                                id: drawerPlayBtn
                                objectName: "appLibraryDrawerPlayButton"
                                size: Kit.DishButton.Small
                                text: {
                                    if (page.pcOffline && page.canWakeThisPc)
                                        return qsTr("Wake and play");
                                    const cta = String(page.msState && page.msState.primaryCta
                                                       ? page.msState.primaryCta : "play");
                                    if (cta === "returnToStream")
                                        return qsTr("Return to stream");
                                    if (cta === "joinStream")
                                        return qsTr("Join stream");
                                    return qsTr("Play");
                                }
                                onClicked: {
                                    if (page.selectedApp) {
                                        page.launchAppById(String(page.selectedApp.appId || ""),
                                                           String(page.selectedApp.name || ""));
                                    }
                                }
                            }

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: page.selectedIsFavorite ? qsTr("Remove favorite") : qsTr("Favorite")
                                onClicked: {
                                    App.library.toggleAppFavorite(page.connectionId, page.selectedAppId);
                                    ++page.stateRevision;
                                }
                            }

                            Kit.DishButton {
                                visible: Boolean(page.selectedApp && page.selectedApp.running
                                                 && page.selectedApp.closable)
                                size: Kit.DishButton.Small
                                variant: Kit.DishButton.Destructive
                                text: qsTr("Close app")
                                onClicked: page.requestCloseAppConfirm(
                                    String(page.selectedApp.appId || ""),
                                    String(page.selectedApp.name || ""))
                            }

                            Kit.OutlineButton {
                                objectName: "appLibraryResetGameSettingsButton"
                                visible: page.selectedHasOverrides
                                size: Kit.DishButton.Small
                                text: qsTr("Reset to default")
                                onClicked: page.resetSelectedGameAll()
                            }
                        }

                        Shared.StreamSettingsEditor {
                            Layout.fillWidth: true
                            scope: "game"
                            settings: page.selectedGameSettings
                            darkOverlay: false
                            onSettingChanged: function (patch) { page.updateSelectedGameSetting(patch); }
                            onFieldReset: function (fieldKey) { page.resetSelectedGameField(fieldKey); }
                        }
                    }
                }
            }
        }
    }

    Kit.ContextMenu {
        id: cardContextMenu
        property var appData: ({})

        function openFor(targetItem, menuX, menuY, data) {
            cardContextMenu.appData = data || ({});
            cardContextMenu.popupAt(targetItem, menuX, menuY);
        }

        MenuItem {
            text: qsTr("Play")
            onTriggered: page.launchAppById(String(cardContextMenu.appData.appId || ""),
                                            String(cardContextMenu.appData.name || ""))
        }
        MenuItem {
            text: qsTr("Game settings")
            onTriggered: page.openDetailForId(String(cardContextMenu.appData.appId || ""))
        }
        MenuItem {
            text: Boolean(cardContextMenu.appData.favorite)
                  ? qsTr("Remove favorite")
                  : qsTr("Add to favorites")
            onTriggered: {
                App.library.toggleAppFavorite(page.connectionId, String(cardContextMenu.appData.appId || ""));
                ++page.stateRevision;
            }
        }
        MenuItem {
            visible: Boolean(cardContextMenu.appData.running)
                     && Boolean(cardContextMenu.appData.closable)
            height: visible ? implicitHeight : 0
            text: qsTr("Close app")
            onTriggered: page.requestCloseAppConfirm(
                String(cardContextMenu.appData.appId || ""),
                String(cardContextMenu.appData.name || ""))
        }
        MenuItem {
            visible: Boolean(cardContextMenu.appData.running)
                     && Boolean(cardContextMenu.appData.closable)
            height: visible ? implicitHeight : 0
            text: qsTr("Force close")
            onTriggered: page.requestForceCloseAppConfirm(
                String(cardContextMenu.appData.appId || ""),
                String(cardContextMenu.appData.name || ""))
        }
    }

    Kit.ConfirmDialog {
        id: closeAppConfirm
        objectName: "appLibraryCloseConfirm"
        eyebrow: qsTr("Close app")
        heading: qsTr("Close %1?").arg(page.pendingCloseAppName)
        bodyText: page.activeViewerCount > 1
            ? qsTr("Closes %1 for all %n viewers. Unsaved progress may be lost.",
                   "", page.activeViewerCount).arg(page.pendingCloseAppName)
            : qsTr("The PC asks the app to close. Anything not saved in the app may be lost.")
        acceptText: qsTr("Close app")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            closeAppConfirm.close();
            if (page.connectionId.length > 0 && page.pendingCloseAppId.length > 0)
                App.play.closeScreenApp(page.connectionId, page.pendingCloseAppId);
        }
    }

    Kit.ConfirmDialog {
        id: forceCloseAppConfirm
        objectName: "appLibraryForceCloseConfirm"
        eyebrow: qsTr("Force close")
        heading: qsTr("Force close %1?").arg(page.pendingCloseAppName)
        bodyText: qsTr("Unsaved progress in %1 will be lost.").arg(page.pendingCloseAppName)
        acceptText: qsTr("Force close")
        rejectText: qsTr("Cancel")
        destructiveAccept: true
        onAccepted: {
            forceCloseAppConfirm.close();
            if (page.connectionId.length > 0 && page.pendingCloseAppId.length > 0)
                App.play.forceCloseScreenApp(page.connectionId, page.pendingCloseAppId);
        }
    }
}
