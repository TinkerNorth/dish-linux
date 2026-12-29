// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The app shell: a reactive collapsible 4-place left rail over a content column
// with a per-page header, multi-PC session pill, and StackView (D-63, D-65, D-69).
// Overlays are IN-SCENE — dialogs are popups over a scrim and transient errors
// land in the one toast host below, never an extra OS window.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome

Item {
    id: shell

    readonly property var destinations: [
        { key: "home",        label: qsTr("Home"),        glyph: "dish-logo", source: "pages/HomePage.qml" },
        { key: "controllers", label: qsTr("Controllers"), glyph: "pad",       source: "pages/ControllersPage.qml" },
        { key: "connections", label: qsTr("Connections"), glyph: "satellite", source: "pages/ConnectionsPage.qml" },
        { key: "settings",    label: qsTr("Settings"),    glyph: "gear",      source: "pages/SettingsPage.qml" }
    ]

    property int currentIndex: 0
    readonly property bool handheldMode: App.handheldMode
    readonly property bool autoCollapsed:
        Tokens.textScale > 0 && Tokens.shouldCollapseRail(Math.round(shell.width))
    readonly property bool collapsed: shell.autoCollapsed || App.railCollapsed
    readonly property real contentWidth: Math.max(0, shell.width - (shell.handheldMode ? 0 : rail.Layout.preferredWidth))
    readonly property bool compactHeader: shell.contentWidth < Tokens.windowMedium
                                          || Tokens.textScale >= 1.5

    property string currentTitle: destinations[0].label
    property var sessionEntries: []

    readonly property bool pairingDialogOpen: shellDialogs.pairingDialogOpen
    readonly property bool modalDialogOpen: shellDialogs.modalDialogOpen
    readonly property string activePairingServerId: shellDialogs.activePairingServerId

    property var visitedTabs: ({ 0: true, 1: false, 2: false, 3: false })
    property var preferredPlayTargets: ({})
    property var _focusStack: []

    readonly property bool shellShortcutsEnabled: !App.play.playSurfaceOpen && !shell.modalDialogOpen

    signal pairingDialogClosed(string serverId, bool approved)

    function openPlayDestinationSheet(pcId, pcName, currentTarget, isMove) {
        if (!pcId || pcId.length === 0)
            return;
        const cur = currentTarget || shell.preferredDestinationTarget(pcId);
        shellDialogs.openDestinationSheet(String(pcId), String(pcName || ""), String(cur), Boolean(isMove));
    }

    function preferredDestinationLabel(pcId) {
        const entry = shell.preferredPlayTargets[String(pcId || "")];
        return (entry && entry.label && entry.label.length > 0) ? String(entry.label) : qsTr("This device");
    }

    function preferredDestinationTarget(pcId) {
        const entry = shell.preferredPlayTargets[String(pcId || "")];
        return (entry && entry.target && entry.target.length > 0) ? String(entry.target) : "this_device";
    }

    function openMultiStreamJoin(pcId, pcName, appId) {
        if (pcId && pcId.length > 0)
            shellDialogs.openMultiStreamJoin(String(pcId), String(pcName || ""), String(appId || ""));
    }

    function openSatellitePairing(serverId, serverName) {
        if (serverId && serverId.length > 0)
            shellDialogs.openSatellitePairing(serverId, serverName || serverId);
    }

    function openMoonlightPairing(hostId, hostName) {
        if (hostId && hostId.length > 0)
            shellDialogs.openMoonlightPairing(hostId, hostName || hostId);
    }

    function openAppLibrary(connectionId, pcName, isMoonlight) {
        if (!connectionId || connectionId.length === 0)
            return;
        shell.pushDetail("pages/AppLibraryPage.qml", qsTr("All apps"), {
            connectionId: String(connectionId),
            pcName: String(pcName || ""),
            isMoonlight: Boolean(isMoonlight)
        });
    }

    function openStreamQuickSettings() { shellDialogs.openStreamQuickSettings(); }

    function openPcStreamSettings(connectionId, pcName) {
        if (!connectionId || connectionId.length === 0)
            shellDialogs.openStreamQuickSettings();
        else
            shellDialogs.openPcStreamSettings(String(connectionId), String(pcName || ""));
    }

    function sessionEntriesEqual(a, b) {
        if (!a || !b || a.length !== b.length)
            return false;
        for (let i = 0; i < a.length; ++i) {
            if (a[i].connectionId !== b[i].connectionId || a[i].kind !== b[i].kind
                    || a[i].label !== b[i].label || a[i].linkState !== b[i].linkState
                    || a[i].live !== b[i].live || a[i].sessionFailure !== b[i].sessionFailure
                    || a[i].yourSlots !== b[i].yourSlots) {
                return false;
            }
        }
        return true;
    }

    function refreshSessions() {
        const next = App.connections.liveSessionEntries();
        if (!shell.sessionEntriesEqual(shell.sessionEntries, next))
            shell.sessionEntries = next;
    }

    function ensureTabLoaded(index) {
        if (index === 1 && !tabControllersStack.loaded) {
            tabControllersStack.loaded = true;
            tabControllersStack.push(Qt.resolvedUrl(shell.destinations[1].source), {}, StackView.Immediate);
        } else if (index === 2 && !tabConnectionsStack.loaded) {
            tabConnectionsStack.loaded = true;
            tabConnectionsStack.push(Qt.resolvedUrl(shell.destinations[2].source), {}, StackView.Immediate);
        } else if (index === 3 && !tabSettingsStack.loaded) {
            tabSettingsStack.loaded = true;
            tabSettingsStack.push(Qt.resolvedUrl(shell.destinations[3].source), {}, StackView.Immediate);
        }
    }

    function selectDestination(index) {
        if (index === shell.currentIndex && contentStack.depth <= 1)
            return;
        shell.ensureTabLoaded(index);
        shell.currentIndex = index;
        shell.currentTitle = shell.destinations[index].label;
        if (contentStack.depth > 1)
            contentStack.pop(null, StackView.Immediate);
    }

    function pushDetail(url, title, props) {
        const savedFocus = shell.Window ? shell.Window.activeFocusItem : null;
        shell._focusStack = shell._focusStack.concat([savedFocus]);
        shell.currentTitle = title;
        contentStack.push(Qt.resolvedUrl(url), props || {});
    }

    function openSetupWizard(slotId) {
        shell.pushDetail("wizard/SetupWizardPage.qml", qsTr("Set up Dish"),
                         { seedSlotId: slotId || "" });
    }

    function requestNavigation(action) {
        const cur = shell._cur;
        if (cur && cur.blocksLeave === true && typeof cur.requestLeave === "function")
            cur.requestLeave(action);
        else
            action();
    }

    function navigateBack() {
        if (contentStack.depth > 1) {
            contentStack.pop();
            if (shell._focusStack.length > 0) {
                const nextStack = shell._focusStack.slice();
                const restoreItem = nextStack.pop();
                shell._focusStack = nextStack;
                if (restoreItem && restoreItem.visible && restoreItem.enabled)
                    Qt.callLater(function () { restoreItem.forceActiveFocus(Qt.BacktabFocusReason); });
            }
        }
    }

    function closeTopOverlayPopup() {
        if (shellHeader.closeSessionPopover())
            return true;
        return shellDialogs.closeTopPopup();
    }

    function handleBack() {
        if (shell.closeTopOverlayPopup())
            return true;
        const cur = shell._cur;
        if (cur && typeof cur.handleGamepadBack === "function" && cur.handleGamepadBack())
            return true;
        if (shell.backVisible) {
            shell.requestNavigation(function () { shell.navigateBack(); });
            return true;
        }
        return false;
    }

    function handleDeepLink(route) {
        if (!route || !route.target)
            return;
        const target = String(route.target);
        if (target.length === 0)
            return;
        shell.requestNavigation(function () {
            if (target === "home") {
                shell.selectDestination(0);
            } else if (target === "binding") {
                const bindId = String(route.id || "");
                const det = bindId.length > 0 ? App.controllers.slotDetail(bindId) : ({ exists: false });
                shell.selectDestination(0);
                if (det.exists === true && det.slotId) {
                    const label = det.bound === true ? qsTr("Edit binding") : qsTr("Add a binding");
                    shell.pushDetail("pages/EditBindingPage.qml", label,
                                     { slotId: String(det.slotId), slotName: String(det.name || "") });
                } else {
                    shell.toast(qsTr("That binding wasn’t found."), "warning");
                }
            } else if (target === "controllers") {
                shell.selectDestination(1);
            } else if (target === "controller") {
                const rawId = String(route.id || "");
                const det = rawId.length > 0 ? App.controllers.slotDetail(rawId) : ({ exists: false });
                shell.selectDestination(1);
                if (det.exists === true && det.slotId) {
                    const label = det.name && String(det.name).length > 0
                        ? String(det.name) : qsTr("Controller");
                    shell.pushDetail("pages/ControllerPage.qml", label, { slotId: String(det.slotId) });
                } else {
                    shell.toast(qsTr("That controller isn’t connected."), "warning");
                }
            } else if (target === "connections") {
                shell.selectDestination(2);
            } else if (target === "pc") {
                const pcId = String(route.id || "");
                const det = pcId.length > 0 ? App.connections.connectionDetail(pcId) : ({ exists: false });
                shell.selectDestination(2);
                if (det.exists === true && det.connectionId) {
                    const label = det.label && String(det.label).length > 0
                        ? String(det.label) : qsTr("PC");
                    shell.pushDetail("pages/PcDetailPage.qml", label, { connectionId: String(det.connectionId) });
                } else {
                    shell.toast(qsTr("That PC wasn’t found."), "warning");
                }
            } else if (target === "settings") {
                shell.selectDestination(3);
            } else if (target === "diagnostics") {
                shell.selectDestination(3);
                shell.pushDetail("pages/DiagnosticsPage.qml", qsTr("Diagnostics"));
            } else if (target === "setup") {
                shell.openSetupWizard(String(route.id || ""));
            } else if (target === "scan") {
                shell.selectDestination(2);
                App.connections.rescanAll();
            } else if (target === "customConnection" || target === "pairRelay") {
                shell.selectDestination(2);
                shellDialogs.openCustomPrefilled(String(route.address || ""),
                                                 String(route.transport || "auto"),
                                                 String(route.name || ""),
                                                 Number(route.udpPort || 0));
            }
        });
    }

    function toast(message, severity, actionLabel, actionCallback) {
        shellDialogs.toast(message, severity, actionLabel, actionCallback);
    }

    readonly property var currentTabItem: shell.currentIndex === 0 ? tabHomeStack.currentItem
                                        : shell.currentIndex === 1 ? tabControllersStack.currentItem
                                        : shell.currentIndex === 2 ? tabConnectionsStack.currentItem
                                        : tabSettingsStack.currentItem
    readonly property var _cur: contentStack.depth > 1 ? contentStack.currentItem : shell.currentTabItem
    readonly property bool currentPageBlocksLeave: Boolean(shell._cur && shell._cur.blocksLeave === true)
    readonly property bool pageWantsTelemetry: Boolean(shell._cur && shell._cur.wantsTelemetry === true)
    onPageWantsTelemetryChanged: App.diagnostics.setTelemetryActive(shell.pageWantsTelemetry)
    readonly property bool pageWantsDiscovery: Boolean(shell._cur && shell._cur.wantsDiscovery === true)
    onPageWantsDiscoveryChanged: App.connections.setDiscoverySurfaceActive(shell.pageWantsDiscovery)
    Component.onCompleted: {
        App.diagnostics.setTelemetryActive(shell.pageWantsTelemetry);
        App.connections.setDiscoverySurfaceActive(shell.pageWantsDiscovery);
        shell.refreshSessions();
    }
    readonly property string headerTitle: _cur && _cur.headerTitle !== undefined ? _cur.headerTitle : currentTitle
    readonly property string headerSub: _cur && _cur.headerSub !== undefined ? _cur.headerSub : ""
    readonly property string headerProgress: _cur && _cur.headerProgress !== undefined ? _cur.headerProgress : ""
    readonly property string headerDot: _cur && _cur.headerDot !== undefined ? _cur.headerDot : ""

    readonly property bool hasSessions: shell.sessionEntries.length > 0
    property bool sessionCompact: false
    onHasSessionsChanged: if (!shell.hasSessions) shell.sessionCompact = false

    readonly property bool backVisible: contentStack.depth > 1 && !(_cur && _cur.suppressBack === true)
    readonly property bool updateBadgeVisible: !App.settings.runningInFlatpak
                                               && App.updates.updatePhase === "available"
    readonly property var activeFocusTarget: shell.Window.activeFocusItem
    readonly property bool textInputFocused: {
        const item = shell.activeFocusTarget;
        if (!item)
            return false;
        const kCursor = "cursorPosition";
        const kReadOnly = "readOnly";
        return item[kCursor] !== undefined && item[kReadOnly] !== true;
    }
    readonly property bool focusInShell: {
        const item = shell.activeFocusTarget;
        if (!item)
            return true;
        let cur = item;
        while (cur) {
            if (cur === shell)
                return true;
            cur = cur.parent;
        }
        return false;
    }

    function cyclePane(direction) {
        const panes = [];
        if (!shell.handheldMode)
            panes.push(rail.firstFocusTarget());
        const headerTarget = shellHeader.firstFocusTarget();
        const headerIdx = headerTarget ? panes.length : -1;
        if (headerTarget)
            panes.push(headerTarget);
        const contentTarget = shell._cur || contentStack.currentItem;
        const contentIdx = contentTarget ? panes.length : -1;
        if (contentTarget)
            panes.push(contentTarget);
        if (panes.length === 0)
            return;

        let curIdx = contentIdx >= 0 ? contentIdx : 0;
        if (!shell.handheldMode && rail.railFocused)
            curIdx = 0;
        else if (shellHeader.headerFocused && headerIdx >= 0)
            curIdx = headerIdx;

        const nextIdx = (curIdx + direction + panes.length) % panes.length;
        panes[nextIdx].forceActiveFocus(Qt.TabFocusReason);
    }

    Connections {
        target: App
        function onStateChanged() {
            shell.refreshSessions();
            if (App.connections.pairingActive) {
                const name = App.connections.pairingServerName;
                const id = App.connections.pairingServerId;
                App.connections.clearPairingTarget();
                shell.openSatellitePairing(id, name);
            }
        }
        function onGamepadPrevTab() {
            if (!shell.handheldMode || App.play.playSurfaceOpen || shell.modalDialogOpen)
                return;
            const prev = (shell.currentIndex - 1 + shell.destinations.length) % shell.destinations.length;
            shell.requestNavigation(function () { shell.selectDestination(prev); });
        }
        function onGamepadNextTab() {
            if (!shell.handheldMode || App.play.playSurfaceOpen || shell.modalDialogOpen)
                return;
            const next = (shell.currentIndex + 1) % shell.destinations.length;
            shell.requestNavigation(function () { shell.selectDestination(next); });
        }
        function onGamepadBack() {
            if (!shell.handheldMode || App.play.playSurfaceOpen)
                return;
            shell.handleBack();
        }
    }
    Connections { target: App.connections; function onMoonlightChanged() { shell.refreshSessions(); } }
    Connections { target: App.connections.connectionModel; function onNonLatencyChanged() { shell.refreshSessions(); } }

    Shortcut { sequence: "F6"; enabled: shell.shellShortcutsEnabled && shell.focusInShell; onActivated: shell.cyclePane(1) }
    Shortcut { sequence: "Shift+F6"; enabled: shell.shellShortcutsEnabled && shell.focusInShell; onActivated: shell.cyclePane(-1) }
    Shortcut { sequence: "Ctrl+1"; enabled: shell.shellShortcutsEnabled; onActivated: shell.requestNavigation(function () { shell.selectDestination(0); }) }
    Shortcut { sequence: "Ctrl+2"; enabled: shell.shellShortcutsEnabled; onActivated: shell.requestNavigation(function () { shell.selectDestination(1); }) }
    Shortcut { sequence: "Ctrl+3"; enabled: shell.shellShortcutsEnabled; onActivated: shell.requestNavigation(function () { shell.selectDestination(2); }) }
    Shortcut { sequence: "Ctrl+4"; enabled: shell.shellShortcutsEnabled; onActivated: shell.requestNavigation(function () { shell.selectDestination(3); }) }
    Shortcut { sequence: "Ctrl+,"; enabled: shell.shellShortcutsEnabled; onActivated: shell.requestNavigation(function () { shell.selectDestination(3); }) }
    Shortcut { sequence: "Ctrl+N"; enabled: shell.shellShortcutsEnabled; onActivated: shell.requestNavigation(function () { shell.openSetupWizard(""); }) }
    Shortcut { sequence: "F5"; enabled: shell.shellShortcutsEnabled && shell.focusInShell; onActivated: App.connections.rescanAll() }
    Shortcut { sequence: "Ctrl+R"; enabled: shell.shellShortcutsEnabled && shell.focusInShell; onActivated: App.connections.rescanAll() }
    Shortcut {
        sequence: "Alt+Left"
        enabled: !App.play.playSurfaceOpen && shell.focusInShell && (shell.backVisible || shell.modalDialogOpen)
        onActivated: shell.handleBack()
    }
    Shortcut {
        sequence: "Backspace"
        enabled: !App.play.playSurfaceOpen && !shell.textInputFocused && shell.focusInShell
                 && (shell.backVisible || shell.modalDialogOpen)
        onActivated: shell.handleBack()
    }

    RowLayout {
        anchors.fill: parent
        spacing: Tokens.s0

        AppShellRail {
            id: rail
            destinations: shell.destinations
            currentIndex: shell.currentIndex
            handheldMode: shell.handheldMode
            autoCollapsed: shell.autoCollapsed
            collapsed: shell.collapsed
            updateBadgeVisible: shell.updateBadgeVisible
            onDestinationRequested: function (index) {
                shell.requestNavigation(function () { shell.selectDestination(index); });
            }
            onAddControllerRequested: shell.requestNavigation(function () { shell.openSetupWizard(""); })
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Tokens.s0

            AppShellHeader {
                id: shellHeader
                Layout.fillWidth: true
                destinations: shell.destinations
                currentIndex: shell.currentIndex
                handheldMode: shell.handheldMode
                backVisible: shell.backVisible
                compactHeader: shell.compactHeader
                contentWidth: shell.contentWidth
                headerTitle: shell.headerTitle
                headerSub: shell.headerSub
                headerProgress: shell.headerProgress
                headerDot: shell.headerDot
                headerAddBinding: shell._cur && shell._cur.headerAddBinding !== undefined
                                  ? shell._cur.headerAddBinding : ""
                sessionEntries: shell.sessionEntries
                sessionCompact: shell.sessionCompact
                onDestinationRequested: function (index) {
                    shell.requestNavigation(function () { shell.selectDestination(index); });
                }
                onBackRequested: shell.requestNavigation(function () { contentStack.pop(); })
                onOpenSetupWizardRequested: shell.openSetupWizard("")
                onToggleSessionCompactRequested: shell.sessionCompact = !shell.sessionCompact
                onOpenPcRequested: function (connectionId, label) {
                    shell.requestNavigation(function () {
                        shell.pushDetail("pages/PcDetailPage.qml", label, { connectionId: connectionId });
                    });
                }
                onOpenPowerSettingsRequested: shell.requestNavigation(function () { shell.selectDestination(3); })
            }

            StackView {
                id: contentStack
                Layout.fillWidth: true
                Layout.fillHeight: true
                background: null
                readonly property var shellApi: shell
                clip: true

                pushEnter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Tokens.reducedMotion ? 0 : Tokens.durFast; easing.type: Easing.OutCubic } }
                pushExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Tokens.reducedMotion ? 0 : Tokens.durFast; easing.type: Easing.OutCubic } }
                popEnter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Tokens.reducedMotion ? 0 : Tokens.durFast; easing.type: Easing.OutCubic } }
                popExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Tokens.reducedMotion ? 0 : Tokens.durFast; easing.type: Easing.OutCubic } }
                replaceEnter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Tokens.reducedMotion ? 0 : Tokens.durFast; easing.type: Easing.OutCubic } }
                replaceExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Tokens.reducedMotion ? 0 : Tokens.durFast; easing.type: Easing.OutCubic } }

                onDepthChanged: {
                    if (contentStack.depth <= 1)
                        shell.currentTitle = shell.destinations[shell.currentIndex].label;
                }

                initialItem: StackLayout {
                    id: rootTabs
                    currentIndex: shell.currentIndex

                    StackView {
                        id: tabHomeStack
                        readonly property var shellApi: shell
                        background: null
                        initialItem: Qt.resolvedUrl(shell.destinations[0].source)
                    }
                    StackView { id: tabControllersStack; readonly property var shellApi: shell; property bool loaded: false; background: null }
                    StackView { id: tabConnectionsStack; readonly property var shellApi: shell; property bool loaded: false; background: null }
                    StackView { id: tabSettingsStack; readonly property var shellApi: shell; property bool loaded: false; background: null }
                }
            }

            HandheldPromptBar {
                id: handheldPromptBar
                objectName: "handheldPromptBar"
                visible: shell.handheldMode
                Layout.fillWidth: true
                confirmLabel: (shell._cur && shell._cur.promptConfirmLabel !== undefined)
                              ? String(shell._cur.promptConfirmLabel) : qsTr("Select")
                secondaryLabel: (shell._cur && shell._cur.promptSecondaryLabel !== undefined)
                                ? String(shell._cur.promptSecondaryLabel) : ""
                tertiaryLabel: (shell._cur && shell._cur.promptTertiaryLabel !== undefined)
                               ? String(shell._cur.promptTertiaryLabel) : ""
                backLabel: (shell._cur && shell._cur.promptBackLabel !== undefined)
                           ? String(shell._cur.promptBackLabel) : (shell.backVisible ? qsTr("Back") : "")
                showTabSwitch: contentStack.depth <= 1
            }
        }
    }

    AppShellDialogs {
        id: shellDialogs
        anchors.fill: parent
        handheldMode: shell.handheldMode
        currentPage: shell._cur
        onPairingDialogClosed: function (serverId, approved) { shell.pairingDialogClosed(serverId, approved); }
        onDestinationChosen: function (pcId, target, label) {
            const next = Object.assign({}, shell.preferredPlayTargets);
            next[pcId] = { target: target, label: label };
            shell.preferredPlayTargets = next;
        }
    }
}
