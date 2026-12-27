// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// AppLibraryPage: D-104 full-page Offline Rich Game Library + D-103 per-game
// settings inspector drawer (340 px). Replaces the cramped modal dialog with:
//   - Instant "Search library" filter, sort selector, and source/state chips
//   - Pinned 16:9 widescreen launcher row (Desktop, Steam Big Picture, Playnite)
//   - Responsive 2:3 portrait poster grid (Tokens.posterCardMinWidth = 156 px)
//     with deterministic typographic fallback tiles when no artwork is cached
//   - Desktop hover quick-Play, 32x32 Game settings gear, and 3-group context menu
//   - SteamOS / Handheld controller-first navigation (A Play · X Game settings · Y Filter · B Back)

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: page

    property string connectionId: ""
    property string pcName: ""
    property bool isMoonlight: false

    property string searchQuery: ""
    property string activeFilter: "all" // "all" | "installed" | "running" | "custom" | "source:<id>"
    property string sortMode: "default" // "default" | "recentlyPlayed" | "mostPlayed" | "name"
    property var allApps: []
    property int settingsRevision: 0

    // Focused card tracking for gamepad X ("Game settings")
    property var focusedApp: null
    // Trailing 340 px Game Detail & Settings Drawer state
    property bool detailOpen: false
    property string selectedAppId: ""

    readonly property string headerTitle: qsTr("All apps")
    readonly property string headerSub: {
        const total = (page.allApps || []).length;
        const pc = page.pcName.length > 0 ? page.pcName : qsTr("PC");
        if (App.isAppLibraryScanning(page.connectionId))
            return qsTr("%1 · Scanning library…").arg(pc);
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
        { token: "default",        label: qsTr("Default") },
        { token: "recentlyPlayed", label: qsTr("Recently played") },
        { token: "mostPlayed",     label: qsTr("Most played") },
        { token: "name",           label: qsTr("Name (A to Z)") }
    ]

    readonly property var availableSources: {
        const seen = {};
        const list = [];
        const src = page.allApps || [];
        for (let i = 0; i < src.length; ++i) {
            const s = String(src[i].source || "").toLowerCase();
            if (s.length === 0 || s === "system" || s === "moonlight" || seen[s])
                continue;
            seen[s] = true;
            list.push(s);
        }
        return list;
    }

    readonly property bool multiSourceLibrary: page.availableSources.length > 1

    readonly property var filterChips: {
        const chips = [
            { token: "all",       label: qsTr("All") },
            { token: "installed", label: qsTr("Installed") },
            { token: "running",   label: qsTr("Running") }
        ];
        const sources = page.availableSources;
        for (let i = 0; i < sources.length; ++i) {
            chips.push({
                token: "source:" + sources[i],
                label: page.sourceDisplayName(sources[i])
            });
        }
        chips.push({ token: "custom", label: qsTr("Custom settings") });
        return chips;
    }

    readonly property var filteredAndSorted: {
        void page.settingsRevision;
        const src = page.allApps || [];
        const q = page.searchQuery.trim().toLowerCase();
        const filt = page.activeFilter;
        const launchers = [];
        const games = [];

        for (let i = 0; i < src.length; ++i) {
            const item = src[i];
            if (Boolean(item.hidden))
                continue;

            const isRunning = Boolean(item.running);
            const isInstalled = item.installed !== false;
            const hasCustom = Boolean(item.hasCustomSettings)
                              || App.hasGameStreamOverrides(page.connectionId, String(item.appId || ""));
            const itemSrc = String(item.source || "").toLowerCase();

            if (filt === "installed" && !isInstalled)
                continue;
            if (filt === "running" && !isRunning)
                continue;
            if (filt === "custom" && !hasCustom)
                continue;
            if (filt.indexOf("source:") === 0 && itemSrc !== filt.slice(7))
                continue;

            if (q.length > 0) {
                const nameL = String(item.name || "").toLowerCase();
                const sortL = String(item.sortTitle || "").toLowerCase();
                if (nameL.indexOf(q) < 0 && sortL.indexOf(q) < 0 && itemSrc.indexOf(q) < 0)
                    continue;
            }

            const cat = String(item.category || "");
            const kind = String(item.kind || "");
            const id = String(item.appId || "");
            const isLauncher = id === "desktop" || kind === "desktop" || cat === "desktop"
                               || cat === "launcher" || kind === "steamBigPicture"
                               || kind === "bigPicture" || kind === "playnite" || kind === "library";
            if (isLauncher)
                launchers.push(item);
            else
                games.push(item);
        }

        const mode = page.sortMode;
        games.sort(function (a, b) {
            const sa = String(a.sortTitle || a.name || "").toLowerCase();
            const sb = String(b.sortTitle || b.name || "").toLowerCase();
            if (mode === "name")
                return sa < sb ? -1 : (sa > sb ? 1 : 0);
            if (mode === "recentlyPlayed") {
                const da = Number(a.lastPlayed || 0);
                const db = Number(b.lastPlayed || 0);
                if (da !== db)
                    return db - da;
                return sa < sb ? -1 : (sa > sb ? 1 : 0);
            }
            if (mode === "mostPlayed") {
                const pa = Number(a.playtimeMinutes || 0);
                const pb = Number(b.playtimeMinutes || 0);
                if (pa !== pb)
                    return pb - pa;
                return sa < sb ? -1 : (sa > sb ? 1 : 0);
            }
            // Default D-104 order: Running desc -> Recently played desc -> Most played desc -> Name asc
            const ra = Boolean(a.running) ? 1 : 0;
            const rb = Boolean(b.running) ? 1 : 0;
            if (ra !== rb)
                return rb - ra;
            const la = Number(a.lastPlayed || 0);
            const lb = Number(b.lastPlayed || 0);
            if (la !== lb)
                return lb - la;
            const ma = Number(a.playtimeMinutes || 0);
            const mb = Number(b.playtimeMinutes || 0);
            if (ma !== mb)
                return mb - ma;
            return sa < sb ? -1 : (sa > sb ? 1 : 0);
        });

        return { launchers: launchers, games: games };
    }

    readonly property var selectedApp: {
        const target = page.selectedAppId;
        if (target.length === 0)
            return null;
        const src = page.allApps || [];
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
        return App.gameStreamSettings(page.connectionId, String(page.selectedApp.appId || ""));
    }

    readonly property var selectedCustomFields: page.selectedGameSettings.customFields || ({})
    readonly property var selectedHostCaps: page.selectedGameSettings.hostCapabilities || ({})
    readonly property bool selectedHasOverrides: Boolean(page.selectedGameSettings.hasOverrides)

    // Resolution/refresh/etc. choice tables for Game Detail & Settings Drawer
    readonly property var resolutionOptions: [
        { label: qsTr("Auto"),   value: "auto" },
        { label: qsTr("720p"),   value: "720p" },
        { label: qsTr("1080p"),  value: "1080p" },
        { label: qsTr("1440p"),  value: "1440p" },
        { label: qsTr("4K"),     value: "4k" },
        { label: qsTr("Native"), value: "native" }
    ]
    readonly property var refreshOptions: [
        { label: qsTr("Auto"),   fps: 0 },
        { label: qsTr("30 Hz"),  fps: 30 },
        { label: qsTr("60 Hz"),  fps: 60 },
        { label: qsTr("90 Hz"),  fps: 90 },
        { label: qsTr("120 Hz"), fps: 120 },
        { label: qsTr("144 Hz"), fps: 144 },
        { label: qsTr("165 Hz"), fps: 165 },
        { label: qsTr("240 Hz"), fps: 240 }
    ]
    readonly property var hdrOptions: [
        { label: qsTr("Auto"),       value: "auto" },
        { label: qsTr("On (HDR10)"), value: "on" },
        { label: qsTr("Off (SDR)"),  value: "off" }
    ]
    readonly property var bitrateOptions: [
        { label: qsTr("Auto"),     kbps: 0 },
        { label: qsTr("10 Mbps"),  kbps: 10000 },
        { label: qsTr("25 Mbps"),  kbps: 25000 },
        { label: qsTr("50 Mbps"),  kbps: 50000 },
        { label: qsTr("100 Mbps"), kbps: 100000 },
        { label: qsTr("150 Mbps"), kbps: 150000 },
        { label: qsTr("250 Mbps"), kbps: 250000 }
    ]
    readonly property var pacingOptions: [
        { label: qsTr("Lowest latency"), value: "lowest_latency" },
        { label: qsTr("Balanced"),       value: "balanced" },
        { label: qsTr("Smooth"),         value: "smooth" }
    ]
    function resolutionAllowed(value) {
        if (value === "auto" || value === "native")
            return true;
        const hc = page.selectedHostCaps;
        if (!hc || !Boolean(hc.known))
            return true;
        const strat = String(page.selectedGameSettings.displayStrategy || "auto");
        const vMaxW = Number(hc.virtualDisplayMaxWidth || 0);
        const vMaxH = Number(hc.virtualDisplayMaxHeight || 0);
        const eMaxW = Number(hc.maxEncoderWidth || 0);
        const eMaxH = Number(hc.maxEncoderHeight || 0);
        let maxW = eMaxW;
        let maxH = eMaxH;
        if (strat !== "physical" && vMaxW > 0 && vMaxH > 0) {
            maxW = maxW > 0 ? Math.min(maxW, vMaxW) : vMaxW;
            maxH = maxH > 0 ? Math.min(maxH, vMaxH) : vMaxH;
        }
        if (maxW <= 0 || maxH <= 0)
            return true;
        let w = 0;
        let h = 0;
        if (value === "720p") { w = 1280; h = 720; }
        else if (value === "1080p") { w = 1920; h = 1080; }
        else if (value === "1440p") { w = 2560; h = 1440; }
        else if (value === "4k") { w = 3840; h = 2160; }
        return w <= maxW && h <= maxH;
    }

    function refreshAllowed(fps) {
        if (fps <= 0)
            return true;
        const hc = page.selectedHostCaps;
        if (!hc || !Boolean(hc.known))
            return true;
        const strat = String(page.selectedGameSettings.displayStrategy || "auto");
        const vHz = Number(hc.virtualDisplayMaxRefreshHz || 0);
        const pHz = Number(hc.physicalMaxRefreshHz || 0);
        let maxHz = 0;
        if (strat === "virtual")
            maxHz = vHz;
        else if (strat === "physical")
            maxHz = pHz;
        else
            maxHz = Math.max(vHz, pHz);
        return maxHz <= 0 || fps <= maxHz;
    }

    function hdrAllowed(value) {
        if (value !== "on")
            return true;
        const hc = page.selectedHostCaps;
        if (hc && Boolean(hc.known) && hc.hdr10Supported === false)
            return false;
        return true;
    }

    function pacingAllowed(value) {
        const hc = page.selectedHostCaps;
        if (!hc || !Boolean(hc.known) || !hc.pacingModes || hc.pacingModes.length === 0)
            return true;
        return hc.pacingModes.indexOf(value) >= 0;
    }

    function codecAllowed(value) {
        if (value === "auto")
            return true;
        const caps = App.displayCapabilities || ({});
        if (value === "pyrowave") {
            const hc = page.selectedHostCaps;
            return Boolean(caps.pyrowaveSupported)
                   && (!hc || !Boolean(hc.known) || Boolean(hc.pyrowave));
        }
        if (value === "av1" && caps.av1Supported === false)
            return false;
        if (value === "hevc" && caps.hevcSupported === false)
            return false;
        const hc = page.selectedHostCaps;
        if (hc && Boolean(hc.known) && hc.codecs && hc.codecs.length > 0)
            return hc.codecs.indexOf(value) >= 0;
        return true;
    }

    function chromaAllowed(value) {
        if (value !== "444")
            return true;
        const caps = App.displayCapabilities || ({});
        if (!Boolean(caps.chroma444Supported))
            return false;
        const hc = page.selectedHostCaps;
        if (hc && Boolean(hc.known) && !Boolean(hc.chroma444))
            return false;
        return true;
    }

    readonly property var codecOptions: {
        const list = [
            { label: qsTr("Auto"),  value: "auto" },
            { label: qsTr("AV1"),   value: "av1" },
            { label: qsTr("HEVC"),  value: "hevc" },
            { label: qsTr("H.264"), value: "h264" }
        ];
        if (Boolean((App.displayCapabilities || ({})).pyrowaveSupported))
            list.push({ label: qsTr("PyroWave"), value: "pyrowave" });
        return list;
    }
    readonly property var chromaOptions: [
        { label: qsTr("4:2:0"), value: "420" },
        { label: qsTr("4:4:4"), value: "444" }
    ]
    readonly property var soundFormatOptions: [
        { label: qsTr("Auto"),         ch: 0 },
        { label: qsTr("Stereo"),       ch: 2 },
        { label: qsTr("5.1 surround"), ch: 6 },
        { label: qsTr("7.1 surround"), ch: 8 }
    ]
    readonly property var displayStrategyOptions: [
        { label: qsTr("Auto"),             value: "auto" },
        { label: qsTr("Virtual display"),  value: "virtual" },
        { label: qsTr("Physical monitor"), value: "physical" }
    ]
    readonly property var sessionModeOptions: [
        { label: qsTr("Auto"),    value: "auto" },
        { label: qsTr("Game"),    value: "game" },
        { label: qsTr("Desktop"), value: "desktop" }
    ]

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
        for (let i = 0; i < page.sortOptions.length; ++i) {
            if (page.sortOptions[i].token === page.sortMode)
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

    function refreshList() {
        if (page.connectionId.length === 0)
            return;
        page.allApps = App.allAppsFor(page.connectionId);
        ++page.settingsRevision;
    }

    function launchApp(appItem) {
        if (!appItem || page.connectionId.length === 0)
            return;
        const id = String(appItem.appId || "");
        const title = String(appItem.name || "");
        if (page.isMoonlight)
            App.playMoonlightApp(page.connectionId, id, title);
        else
            App.playScreenApp(page.connectionId, id);
    }

    function openDetailFor(appItem) {
        if (!appItem)
            return;
        const id = String(appItem.appId || "");
        if (id.length === 0)
            return;
        page.selectedAppId = id;
        page.detailOpen = true;
        ++page.settingsRevision;
        if (!page.isMoonlight) {
            if (Boolean(appItem.heroArtAvailable) && !Boolean(appItem.hasHeroArt))
                App.requestAppArt(page.connectionId, id, "hero");
            if (Boolean(appItem.logoArtAvailable) && !Boolean(appItem.hasLogoArt))
                App.requestAppArt(page.connectionId, id, "logo");
        }
        drawerPlayBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function closeDetail() {
        page.detailOpen = false;
    }

    function handleGamepadBack() {
        if (page.detailOpen) {
            page.closeDetail();
            return true;
        }
        return false;
    }

    function updateSelectedGameSetting(patch) {
        if (!page.selectedApp || page.connectionId.length === 0)
            return;
        App.setGameStreamSettings(page.connectionId, String(page.selectedApp.appId || ""), patch);
        ++page.settingsRevision;
    }

    function resetSelectedGameField(key) {
        const patch = {};
        patch[key] = "__inherit__";
        page.updateSelectedGameSetting(patch);
    }

    function resetSelectedGameAll() {
        if (!page.selectedApp || page.connectionId.length === 0)
            return;
        App.resetGameStreamSettings(page.connectionId, String(page.selectedApp.appId || ""));
        ++page.settingsRevision;
    }

    Component.onCompleted: {
        page.refreshList();
        if (page.connectionId.length > 0)
            App.refreshAppLibrary(page.connectionId);
    }

    Connections {
        target: App
        function onScreenStateChanged() { page.refreshList(); }
        function onMoonlightChanged() {
            if (page.isMoonlight)
                page.refreshList();
        }
        function onMoonlightAppsChanged(uuid) {
            if (uuid === page.connectionId)
                page.refreshList();
        }
        function onStreamQuickSettingsChanged() { ++page.settingsRevision; }
        function onDisplayCapabilitiesChanged() { ++page.settingsRevision; }
        function onGamepadSecondary() {
            if (!page.visible || App.playSurfaceOpen)
                return;
            if (page.detailOpen) {
                page.closeDetail();
                return;
            }
            const candidate = page.focusedApp
                || (page.filteredAndSorted.games.length > 0 ? page.filteredAndSorted.games[0]
                    : (page.filteredAndSorted.launchers.length > 0 ? page.filteredAndSorted.launchers[0] : null));
            if (candidate)
                page.openDetailFor(candidate);
        }
        function onGamepadTertiary() {
            if (!page.visible || App.playSurfaceOpen)
                return;
            if (page.detailOpen)
                page.closeDetail();
            searchField.forceActiveFocus(Qt.TabFocusReason);
        }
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

    component GameKnobHeader: RowLayout {
        id: gkh
        required property string label
        required property string fieldKey
        readonly property bool isCustom: Boolean(page.selectedCustomFields[gkh.fieldKey])
        Layout.fillWidth: true
        spacing: Tokens.s2

        Label {
            text: gkh.label
            font.pixelSize: Tokens.textDetail
            font.weight: Font.DemiBold
            color: Theme.onSurface
            Layout.fillWidth: true
        }
        Label {
            text: gkh.isCustom ? qsTr("Custom") : qsTr("Default")
            font.pixelSize: Tokens.textCaption
            font.weight: gkh.isCustom ? Font.DemiBold : Font.Normal
            color: gkh.isCustom ? Theme.primary : Theme.muted
        }
        AbstractButton {
            visible: gkh.isCustom
            implicitHeight: Tokens.glyphMd
            leftPadding: Tokens.s2
            rightPadding: Tokens.s2
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Reset to default")
            onClicked: page.resetSelectedGameField(gkh.fieldKey)
            contentItem: Label {
                text: qsTr("Reset")
                font.pixelSize: Tokens.textCaption
                color: Theme.muted
                verticalAlignment: Text.AlignVCenter
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: Tokens.s0

        // ── Main scrollable library column ───────────────────────────────────
        Flickable {
            id: libraryFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: libraryCol.implicitHeight + Tokens.pagePadding * 2
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            ColumnLayout {
                id: libraryCol
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.topMargin: Tokens.s4
                anchors.leftMargin: Tokens.pagePadding
                anchors.rightMargin: Tokens.pagePadding
                width: Math.min(Tokens.contentMaxGrid,
                                Math.max(0, libraryFlick.width - 2 * Tokens.pagePadding))
                spacing: Tokens.sectionGap

                // ── Top search, sort, refresh, and filter bar ────────────────
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s3

                    Flow {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.KitTextField {
                            id: searchField
                            objectName: "appLibrarySearchField"
                            width: Math.min(Tokens.cardWidth, Math.max(Tokens.posterCardMinWidth, libraryCol.width))
                            placeholderText: qsTr("Search library")
                            Accessible.name: qsTr("Search library")
                            text: page.searchQuery
                            onTextChanged: page.searchQuery = text
                        }

                        Kit.ComboButton {
                            id: sortCombo
                            objectName: "appLibrarySortCombo"
                            options: page.sortLabels()
                            value: page.currentSortLabel()
                            onPicked: function (label) {
                                page.sortMode = page.sortTokenForLabel(label);
                            }
                        }

                        Kit.OutlineButton {
                            objectName: "appLibraryRefreshButton"
                            size: Kit.DishButton.Small
                            enabled: !App.isAppLibraryScanning(page.connectionId)
                            text: App.isAppLibraryScanning(page.connectionId)
                                  ? qsTr("Scanning library…")
                                  : qsTr("Refresh library")
                            onClicked: App.refreshAppLibrary(page.connectionId)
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
                                activeState: page.activeFilter === String(modelData.token || "all")
                                onClicked: page.activeFilter = String(modelData.token || "all")
                            }
                        }
                    }
                }

                // ── Empty state ──────────────────────────────────────────────
                Kit.EmptyState {
                    visible: page.filteredAndSorted.launchers.length === 0
                             && page.filteredAndSorted.games.length === 0
                    Layout.fillWidth: true
                    glyph: "apps"
                    title: (page.allApps || []).length === 0
                           ? qsTr("No apps reported yet")
                           : qsTr("No matching games")
                    body: (page.allApps || []).length === 0
                          ? qsTr("Connect to this PC or refresh the library to load installed games and launchers.")
                          : qsTr("Try clearing your search or choosing another filter.")
                    actionText: (page.allApps || []).length === 0
                                ? qsTr("Refresh library")
                                : qsTr("Show all")
                    showAction: true
                    onActionRequested: {
                        if ((page.allApps || []).length === 0) {
                            App.refreshAppLibrary(page.connectionId);
                        } else {
                            page.searchQuery = "";
                            page.activeFilter = "all";
                        }
                    }
                }

                // ── Pinned 16:9 widescreen launcher row (Desktop, Big Picture, Playnite)
                ColumnLayout {
                    visible: page.filteredAndSorted.launchers.length > 0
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

                        readonly property int cardW: Math.min(
                            Tokens.cardMinWidth,
                            Math.max(Tokens.posterCardMinWidth,
                                     Math.floor((launcherFlow.width - Tokens.cardGap) / 2)))

                        Repeater {
                            model: page.filteredAndSorted.launchers
                            delegate: AbstractButton {
                                id: launcherCard
                                required property var modelData
                                readonly property string appId: String(launcherCard.modelData.appId || "")
                                readonly property string appName: String(launcherCard.modelData.name || "")
                                readonly property string artUrl: String(launcherCard.modelData.heroArtUrl
                                                                        || launcherCard.modelData.artUrl || "")
                                readonly property bool isRunning: Boolean(launcherCard.modelData.running)
                                readonly property bool hasCustom: Boolean(launcherCard.modelData.hasCustomSettings)
                                    || (page.settingsRevision >= 0
                                        && App.hasGameStreamOverrides(page.connectionId, launcherCard.appId))
                                readonly property bool hasArtReady: launcherImg.status === Image.Ready

                                width: launcherFlow.cardW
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
                                Accessible.name: launcherCard.appName

                                onActiveFocusChanged: {
                                    if (launcherCard.activeFocus)
                                        page.focusedApp = launcherCard.modelData;
                                }
                                onClicked: page.launchApp(launcherCard.modelData)

                                TapHandler {
                                    acceptedButtons: Qt.RightButton
                                    onTapped: function (eventPoint) {
                                        cardContextMenu.openFor(launcherCard,
                                                                eventPoint.position.x,
                                                                eventPoint.position.y,
                                                                launcherCard.modelData);
                                    }
                                }

                                background: Rectangle {
                                    radius: Tokens.radiusTile
                                    color: Theme.surfaceDim
                                    border.width: launcherCard.visualFocus ? 2 : 1
                                    border.color: launcherCard.visualFocus ? Theme.focusRing
                                                : launcherCard.isRunning ? Theme.primary
                                                : Theme.outlineSubtle
                                    clip: true

                                    Image {
                                        id: launcherImg
                                        anchors.fill: parent
                                        source: launcherCard.artUrl
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        cache: true
                                        visible: status === Image.Ready
                                    }

                                    Rectangle {
                                        visible: launcherCard.hasArtReady
                                        anchors.fill: parent
                                        gradient: Gradient {
                                            GradientStop { position: 0.0; color: "transparent" }
                                            GradientStop { position: 0.45; color: Theme.alpha(Tokens.artScrim, 0.55) }
                                            GradientStop { position: 1.0; color: Tokens.artScrim }
                                        }
                                    }

                                    Kit.BrandGlyph {
                                        visible: !launcherCard.hasArtReady
                                        anchors.centerIn: parent
                                        anchors.verticalCenterOffset: -Tokens.s4
                                        width: Tokens.glyphLg
                                        height: Tokens.glyphLg
                                        glyph: String(launcherCard.modelData.glyph || "app-desktop")
                                        tintColor: Theme.glyph
                                    }

                                    // Top-left status badge (Running or Custom)
                                    Rectangle {
                                        visible: launcherCard.isRunning || launcherCard.hasCustom
                                        anchors.top: parent.top
                                        anchors.left: parent.left
                                        anchors.margins: Tokens.s3
                                        implicitWidth: lBadgeRow.implicitWidth + Tokens.s4
                                        implicitHeight: lBadgeRow.implicitHeight + Tokens.s2
                                        radius: Tokens.radiusPill
                                        color: Tokens.artScrim

                                        RowLayout {
                                            id: lBadgeRow
                                            anchors.centerIn: parent
                                            spacing: Tokens.s2

                                            Rectangle {
                                                visible: launcherCard.isRunning
                                                Layout.preferredWidth: Tokens.dotSize
                                                Layout.preferredHeight: Tokens.dotSize
                                                radius: Tokens.radiusPill
                                                color: Theme.success
                                            }
                                            Label {
                                                text: launcherCard.isRunning ? qsTr("Running") : qsTr("Custom")
                                                font.pixelSize: Tokens.textCaption
                                                font.weight: Font.DemiBold
                                                color: Tokens.artOnScrim
                                            }
                                        }
                                    }

                                    // Desktop hover 32x32 Game settings gear button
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
                                        onClicked: page.openDetailFor(launcherCard.modelData)

                                        background: Rectangle {
                                            radius: Tokens.radiusButton
                                            color: launcherGearBtn.hovered ? Theme.primaryFill : Tokens.artScrim
                                            border.width: 1
                                            border.color: launcherGearBtn.visualFocus ? Theme.focusRing : Theme.outline
                                        }
                                        contentItem: Item {
                                            Kit.BrandGlyph {
                                                anchors.centerIn: parent
                                                width: Tokens.glyphSm
                                                height: Tokens.glyphSm
                                                glyph: "gear"
                                                tintColor: Tokens.artOnScrim
                                            }
                                        }
                                    }

                                    // Bottom caption bar
                                    RowLayout {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: Tokens.s4
                                        spacing: Tokens.s2

                                        Label {
                                            Layout.fillWidth: true
                                            text: launcherCard.appName
                                            color: launcherCard.hasArtReady ? Tokens.artOnScrim : Theme.onSurface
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

                // ── Responsive 2:3 Portrait Poster Grid (Games) ──────────────
                ColumnLayout {
                    visible: page.filteredAndSorted.games.length > 0
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.SectionHeader {
                        label: qsTr("Games")
                        Layout.fillWidth: true
                    }

                    GridLayout {
                        id: posterGrid
                        objectName: "appLibraryPosterGrid"
                        Layout.fillWidth: true
                        readonly property int cols: Math.max(
                            1,
                            Math.floor((posterGrid.width + Tokens.cardGap)
                                       / (Tokens.posterCardMinWidth + Tokens.cardGap)))
                        readonly property int cellWidth: Math.max(
                            Tokens.posterCardMinWidth,
                            Math.floor((posterGrid.width - (posterGrid.cols - 1) * Tokens.cardGap)
                                       / posterGrid.cols))
                        readonly property int cellHeight: Math.round(posterGrid.cellWidth * 3 / 2)

                        columns: posterGrid.cols
                        columnSpacing: Tokens.cardGap
                        rowSpacing: Tokens.cardGap

                        Repeater {
                            model: page.filteredAndSorted.games
                            delegate: AbstractButton {
                                id: posterCard
                                required property var modelData
                                readonly property string appId: String(posterCard.modelData.appId || "")
                                readonly property string appName: String(posterCard.modelData.name || "")
                                readonly property string monogram: String(posterCard.modelData.monogram || "G")
                                readonly property string sourceName: page.sourceDisplayName(posterCard.modelData.source)
                                readonly property string artUrl: String(posterCard.modelData.artUrl || "")
                                readonly property bool isRunning: Boolean(posterCard.modelData.running)
                                readonly property bool isHdr: Boolean(posterCard.modelData.hdrSupported)
                                readonly property bool hasCustom: Boolean(posterCard.modelData.hasCustomSettings)
                                    || (page.settingsRevision >= 0
                                        && App.hasGameStreamOverrides(page.connectionId, posterCard.appId))
                                readonly property bool hasArtReady: coverImg.status === Image.Ready

                                Layout.preferredWidth: posterGrid.cellWidth
                                Layout.preferredHeight: posterGrid.cellHeight
                                padding: Tokens.s0
                                hoverEnabled: true
                                focusPolicy: Qt.StrongFocus
                                scale: (App.handheldMode && posterCard.activeFocus)
                                       ? Tokens.handheldFocusScale : 1.0

                                Behavior on scale {
                                    NumberAnimation {
                                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                                        easing.type: Easing.OutCubic
                                    }
                                }

                                Accessible.role: Accessible.Button
                                Accessible.name: posterCard.appName

                                Component.onCompleted: {
                                    if (Boolean(posterCard.modelData.artAvailable)
                                        && !Boolean(posterCard.modelData.hasArt)
                                        && page.connectionId.length > 0
                                        && posterCard.appId.length > 0) {
                                        App.requestAppArt(page.connectionId, posterCard.appId, "cover");
                                    }
                                }

                                onActiveFocusChanged: {
                                    if (posterCard.activeFocus)
                                        page.focusedApp = posterCard.modelData;
                                }
                                onClicked: page.launchApp(posterCard.modelData)

                                TapHandler {
                                    acceptedButtons: Qt.RightButton
                                    onTapped: function (eventPoint) {
                                        cardContextMenu.openFor(posterCard,
                                                                eventPoint.position.x,
                                                                eventPoint.position.y,
                                                                posterCard.modelData);
                                    }
                                }

                                background: Rectangle {
                                    radius: Tokens.radiusTile
                                    color: Theme.surfaceDim
                                    border.width: posterCard.visualFocus ? 2 : 1
                                    border.color: posterCard.visualFocus ? Theme.focusRing
                                                : posterCard.isRunning ? Theme.primary
                                                : Theme.outlineSubtle
                                    clip: true

                                    // 2:3 Portrait box art
                                    Image {
                                        id: coverImg
                                        anchors.fill: parent
                                        source: posterCard.artUrl
                                        sourceSize.width: posterGrid.cellWidth * 2
                                        sourceSize.height: posterGrid.cellHeight * 2
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        cache: true
                                        visible: status === Image.Ready
                                    }

                                    // Scrim gradient for guaranteed contrast over poster art
                                    Rectangle {
                                        visible: posterCard.hasArtReady
                                        anchors.fill: parent
                                        gradient: Gradient {
                                            GradientStop { position: 0.0; color: "transparent" }
                                            GradientStop { position: 0.55; color: Theme.alpha(Tokens.artScrim, 0.45) }
                                            GradientStop { position: 1.0; color: Tokens.artScrim }
                                        }
                                    }

                                    // Deterministic typographic fallback tile when no art exists
                                    ColumnLayout {
                                        visible: !posterCard.hasArtReady
                                        anchors.centerIn: parent
                                        anchors.verticalCenterOffset: -Tokens.s6
                                        spacing: Tokens.s2

                                        Rectangle {
                                            Layout.alignment: Qt.AlignHCenter
                                            Layout.preferredWidth: Tokens.glyphXl + Tokens.s4
                                            Layout.preferredHeight: Tokens.glyphXl + Tokens.s4
                                            radius: Tokens.radiusCard
                                            color: Theme.surface
                                            border.width: 1
                                            border.color: Theme.outlineSubtle

                                            Text {
                                                anchors.centerIn: parent
                                                text: posterCard.monogram
                                                font.pixelSize: Tokens.textTitle
                                                font.weight: Font.DemiBold
                                                color: Theme.primary
                                            }
                                        }
                                    }

                                    // Pill 1 (top-left): Running > Custom > HDR
                                    Rectangle {
                                        visible: posterCard.isRunning || posterCard.hasCustom || posterCard.isHdr
                                        anchors.top: parent.top
                                        anchors.left: parent.left
                                        anchors.margins: Tokens.s2
                                        implicitWidth: pLeftRow.implicitWidth + Tokens.s4
                                        implicitHeight: pLeftRow.implicitHeight + Tokens.s2
                                        radius: Tokens.radiusPill
                                        color: Tokens.artScrim

                                        RowLayout {
                                            id: pLeftRow
                                            anchors.centerIn: parent
                                            spacing: Tokens.s2

                                            Rectangle {
                                                visible: posterCard.isRunning
                                                Layout.preferredWidth: Tokens.dotSize
                                                Layout.preferredHeight: Tokens.dotSize
                                                radius: Tokens.radiusPill
                                                color: Theme.success
                                            }
                                            Label {
                                                text: posterCard.isRunning ? qsTr("Running")
                                                    : posterCard.hasCustom ? qsTr("Custom")
                                                    : qsTr("HDR")
                                                font.pixelSize: Tokens.textCaption
                                                font.weight: Font.DemiBold
                                                color: Tokens.artOnScrim
                                            }
                                        }
                                    }

                                    // Pill 2 (top-right): Source store pill (when multi-source) OR hover gear
                                    Rectangle {
                                        visible: page.multiSourceLibrary
                                                 && posterCard.sourceName.length > 0
                                                 && !(posterCard.hovered || posterGearBtn.hovered || posterCard.activeFocus)
                                        anchors.top: parent.top
                                        anchors.right: parent.right
                                        anchors.margins: Tokens.s2
                                        implicitWidth: srcPillLabel.implicitWidth + Tokens.s4
                                        implicitHeight: srcPillLabel.implicitHeight + Tokens.s2
                                        radius: Tokens.radiusPill
                                        color: Tokens.artScrim

                                        Label {
                                            id: srcPillLabel
                                            anchors.centerIn: parent
                                            text: posterCard.sourceName
                                            font.pixelSize: Tokens.textCaption
                                            color: Tokens.artOnScrim
                                        }
                                    }

                                    // Desktop hover / focus 32x32 Game settings gear button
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
                                        onClicked: page.openDetailFor(posterCard.modelData)

                                        background: Rectangle {
                                            radius: Tokens.radiusButton
                                            color: posterGearBtn.hovered ? Theme.primaryFill : Tokens.artScrim
                                            border.width: 1
                                            border.color: posterGearBtn.visualFocus ? Theme.focusRing : Theme.outline
                                        }
                                        contentItem: Item {
                                            Kit.BrandGlyph {
                                                anchors.centerIn: parent
                                                width: Tokens.glyphSm
                                                height: Tokens.glyphSm
                                                glyph: "gear"
                                                tintColor: Tokens.artOnScrim
                                            }
                                        }
                                    }

                                    // Bottom caption + hover quick-Play CTA
                                    ColumnLayout {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: Tokens.s3
                                        spacing: Tokens.s2

                                        Label {
                                            Layout.fillWidth: true
                                            text: posterCard.appName
                                            color: posterCard.hasArtReady ? Tokens.artOnScrim : Theme.onSurface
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
                                                color: Theme.muted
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
                }
            }
        }

        // ── Trailing 340 px Game Detail & Settings Drawer (D-103 + D-104) ────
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

                // 16:9 Hero banner with artScrim fade + logo/title + Close button
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.round(Tokens.desktopInspectorWidth * 9 / 16)
                    color: Theme.surfaceDim
                    clip: true

                    Image {
                        id: heroImg
                        anchors.fill: parent
                        source: page.selectedApp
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
                            GradientStop { position: 0.0; color: Theme.alpha(Tokens.artScrim, 0.25) }
                            GradientStop { position: 1.0; color: Tokens.artScrim }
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
                            color: closeDrawerBtn.hovered ? Theme.primaryFill : Tokens.artScrim
                            border.width: closeDrawerBtn.visualFocus ? 2 : 1
                            border.color: closeDrawerBtn.visualFocus ? Theme.focusRing : Theme.outline
                        }
                        contentItem: Text {
                            text: "×"
                            font.pixelSize: Tokens.textHeading
                            color: Tokens.artOnScrim
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: Tokens.s4
                        spacing: Tokens.s2

                        Image {
                            id: logoImg
                            source: page.selectedApp ? String(page.selectedApp.logoArtUrl || "") : ""
                            visible: status === Image.Ready
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            cache: true
                            Layout.maximumWidth: Tokens.desktopInspectorWidth - Tokens.s11
                            Layout.maximumHeight: Tokens.glyphXl + Tokens.s4
                        }

                        Label {
                            visible: logoImg.status !== Image.Ready
                            Layout.fillWidth: true
                            text: page.selectedApp ? String(page.selectedApp.name || "") : ""
                            color: Tokens.artOnScrim
                            font.pixelSize: Tokens.textHeading
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                    }
                }

                // Scrollable actions, metadata strip, and D-103 Game settings
                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: width
                    contentHeight: drawerBodyCol.implicitHeight + Tokens.s8
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    ColumnLayout {
                        id: drawerBodyCol
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: Tokens.s5
                        spacing: Tokens.s5

                        // Primary CTA row: Play + Close app / Force close when running
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s3

                            Kit.KitButton {
                                id: drawerPlayBtn
                                objectName: "appLibraryDrawerPlayButton"
                                Layout.fillWidth: true
                                text: qsTr("Play")
                                onClicked: page.launchApp(page.selectedApp)
                            }

                            Kit.DishButton {
                                visible: page.selectedApp !== null
                                         && Boolean(page.selectedApp.running)
                                         && Boolean(page.selectedApp.closable)
                                variant: Boolean(page.selectedApp && page.selectedApp.stillRunning)
                                         ? Kit.DishButton.Destructive
                                         : Kit.DishButton.Outline
                                text: Boolean(page.selectedApp && page.selectedApp.stillRunning)
                                      ? qsTr("Force close")
                                      : qsTr("Close app")
                                onClicked: {
                                    if (!page.selectedApp)
                                        return;
                                    const id = String(page.selectedApp.appId || "");
                                    if (Boolean(page.selectedApp.stillRunning))
                                        App.forceCloseScreenApp(page.connectionId, id);
                                    else
                                        App.closeScreenApp(page.connectionId, id);
                                }
                            }
                        }

                        // Metadata strip (Last played, Playtime, Release year, Genres, Install size, Source)
                        ColumnLayout {
                            id: metadataStrip
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            readonly property string lastPlayedStr: page.selectedApp
                                ? page.formatLastPlayed(page.selectedApp.lastPlayed) : ""
                            readonly property string playtimeStr: page.selectedApp
                                ? page.formatPlaytime(page.selectedApp.playtimeMinutes) : ""
                            readonly property string sizeStr: page.selectedApp
                                ? page.formatInstallSize(page.selectedApp.sizeOnDiskBytes) : ""
                            readonly property string yearStr: (page.selectedApp && Number(page.selectedApp.releaseYear || 0) > 0)
                                ? String(page.selectedApp.releaseYear) : ""
                            readonly property string genresStr: (page.selectedApp && page.selectedApp.genres && page.selectedApp.genres.length > 0)
                                ? page.selectedApp.genres.join(", ") : ""
                            readonly property string sourceStr: page.selectedApp
                                ? page.sourceDisplayName(page.selectedApp.source) : ""

                            RowLayout {
                                visible: metadataStrip.lastPlayedStr.length > 0
                                Layout.fillWidth: true
                                Label { text: qsTr("Last played"); color: Theme.muted; font.pixelSize: Tokens.textDetail; Layout.fillWidth: true }
                                Label { text: metadataStrip.lastPlayedStr; color: Theme.onSurface; font.pixelSize: Tokens.textDetail }
                            }
                            RowLayout {
                                visible: metadataStrip.playtimeStr.length > 0
                                Layout.fillWidth: true
                                Label { text: qsTr("Playtime"); color: Theme.muted; font.pixelSize: Tokens.textDetail; Layout.fillWidth: true }
                                Label { text: metadataStrip.playtimeStr; color: Theme.onSurface; font.pixelSize: Tokens.textDetail }
                            }
                            RowLayout {
                                visible: metadataStrip.yearStr.length > 0
                                Layout.fillWidth: true
                                Label { text: qsTr("Release year"); color: Theme.muted; font.pixelSize: Tokens.textDetail; Layout.fillWidth: true }
                                Label { text: metadataStrip.yearStr; color: Theme.onSurface; font.pixelSize: Tokens.textDetail }
                            }
                            RowLayout {
                                visible: metadataStrip.genresStr.length > 0
                                Layout.fillWidth: true
                                Label { text: qsTr("Genres"); color: Theme.muted; font.pixelSize: Tokens.textDetail }
                                Label {
                                    text: metadataStrip.genresStr
                                    color: Theme.onSurface
                                    font.pixelSize: Tokens.textDetail
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }
                            RowLayout {
                                visible: metadataStrip.sizeStr.length > 0
                                Layout.fillWidth: true
                                Label { text: qsTr("Install size"); color: Theme.muted; font.pixelSize: Tokens.textDetail; Layout.fillWidth: true }
                                Label { text: metadataStrip.sizeStr; color: Theme.onSurface; font.pixelSize: Tokens.textDetail }
                            }
                            RowLayout {
                                visible: metadataStrip.sourceStr.length > 0
                                Layout.fillWidth: true
                                Label { text: qsTr("Source"); color: Theme.muted; font.pixelSize: Tokens.textDetail; Layout.fillWidth: true }
                                Label { text: metadataStrip.sourceStr; color: Theme.onSurface; font.pixelSize: Tokens.textDetail }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.outlineSubtle
                        }

                        // ── D-103 Per-Game Stream Settings ───────────────────
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2

                            Label {
                                text: qsTr("Game settings")
                                font.pixelSize: Tokens.textBase
                                font.weight: Font.DemiBold
                                color: Theme.onSurface
                                Layout.fillWidth: true
                            }

                            Kit.OutlineButton {
                                objectName: "appLibraryResetGameSettingsButton"
                                visible: page.selectedHasOverrides
                                size: Kit.DishButton.Small
                                text: qsTr("Reset to default")
                                onClicked: page.resetSelectedGameAll()
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            text: App.resolvedAutoDisplaySummary
                            font.pixelSize: Tokens.textCaption
                            color: Theme.muted
                            wrapMode: Text.WordWrap
                        }

                        // 1. Resolution
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Resolution"); fieldKey: "resolution" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.resolutionOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        enabled: page.resolutionAllowed(modelData.value)
                                        activeState: String(page.selectedGameSettings.resolution || "auto") === modelData.value
                                        onClicked: page.updateSelectedGameSetting({ resolution: modelData.value })
                                    }
                                }
                            }
                        }

                        // 2. Refresh rate
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Refresh rate"); fieldKey: "maxFps" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.refreshOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        enabled: page.refreshAllowed(modelData.fps)
                                        activeState: Number(page.selectedGameSettings.maxFps || 0) === modelData.fps
                                        onClicked: page.updateSelectedGameSetting({ maxFps: modelData.fps })
                                    }
                                }
                            }
                        }

                        // 3. HDR
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("HDR"); fieldKey: "hdr" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.hdrOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        enabled: page.hdrAllowed(modelData.value)
                                        activeState: String(page.selectedGameSettings.hdr || "auto") === modelData.value
                                        onClicked: page.updateSelectedGameSetting({ hdr: modelData.value })
                                    }
                                }
                            }
                        }

                        // 4. Bitrate
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Bitrate"); fieldKey: "maxBitrateKbps" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.bitrateOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        activeState: Number(page.selectedGameSettings.maxBitrateKbps || 0) === modelData.kbps
                                        onClicked: page.updateSelectedGameSetting({ maxBitrateKbps: modelData.kbps })
                                    }
                                }
                            }
                        }

                        // 5. Frame pacing
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Frame pacing"); fieldKey: "pacing" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.pacingOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        enabled: page.pacingAllowed(modelData.value)
                                        activeState: String(page.selectedGameSettings.pacing || "balanced") === modelData.value
                                        onClicked: page.updateSelectedGameSetting({ pacing: modelData.value })
                                    }
                                }
                            }
                        }

                        // 6. Codec
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Codec"); fieldKey: "codec" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.codecOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        enabled: page.codecAllowed(modelData.value)
                                        activeState: String(page.selectedGameSettings.codec || "auto") === modelData.value
                                        onClicked: page.updateSelectedGameSetting({ codec: modelData.value })
                                    }
                                }
                            }
                        }

                        // 7. Color
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Color"); fieldKey: "chroma" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.chromaOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        enabled: page.chromaAllowed(modelData.value)
                                        activeState: String(page.selectedGameSettings.chroma || "420") === modelData.value
                                        onClicked: page.updateSelectedGameSetting({ chroma: modelData.value })
                                    }
                                }
                            }
                        }

                        // 8. Sound format
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Sound format"); fieldKey: "audioChannels" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.soundFormatOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        activeState: Number(page.selectedGameSettings.audioChannels || 0) === modelData.ch
                                        onClicked: page.updateSelectedGameSetting({ audioChannels: modelData.ch })
                                    }
                                }
                            }
                        }

                        // 9. Display strategy
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Display strategy"); fieldKey: "displayStrategy" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.displayStrategyOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        activeState: String(page.selectedGameSettings.displayStrategy || "auto") === modelData.value
                                        onClicked: page.updateSelectedGameSetting({ displayStrategy: modelData.value })
                                    }
                                }
                            }
                        }

                        // 10. Session mode
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            GameKnobHeader { label: qsTr("Session mode"); fieldKey: "sessionMode" }
                            Flow {
                                Layout.fillWidth: true
                                spacing: Tokens.s2
                                Repeater {
                                    model: page.sessionModeOptions
                                    delegate: DrawerPill {
                                        required property var modelData
                                        text: modelData.label
                                        activeState: String(page.selectedGameSettings.sessionMode || "auto") === modelData.value
                                        onClicked: page.updateSelectedGameSetting({ sessionMode: modelData.value })
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Desktop right-click context menu (Play, Game settings, Close app when running)
    Kit.ContextMenu {
        id: cardContextMenu
        property var appData: ({})

        function openFor(targetItem, menuX, menuY, data) {
            cardContextMenu.appData = data || ({});
            cardContextMenu.popupAt(targetItem, menuX, menuY);
        }

        MenuItem {
            text: qsTr("Play")
            onTriggered: page.launchApp(cardContextMenu.appData)
        }
        MenuItem {
            text: qsTr("Game settings")
            onTriggered: page.openDetailFor(cardContextMenu.appData)
        }
        MenuItem {
            visible: Boolean(cardContextMenu.appData.running)
                     && Boolean(cardContextMenu.appData.closable)
            height: visible ? implicitHeight : 0
            text: qsTr("Close app")
            onTriggered: App.closeScreenApp(page.connectionId,
                                            String(cardContextMenu.appData.appId || ""))
        }
    }
}
