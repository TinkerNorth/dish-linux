// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayQuickSettingsDrawer: D-103 trailing 340 px Stream Settings drawer.
// Supports all 3 interactive scopes ("live" | "pc" | "game") by embedding the
// shared StreamSettingsEditor (canonical 11-stop bitrate ladder, collapsible
// guide, soundStrategy knob, and per-field provenance/reset).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face
import "shared" as Shared

FocusScope {
    id: drawer

    property bool drawerOpen: false
    // "live" | "pc" | "game"
    property string scope: "live"
    property string targetPcId: ""
    property string targetPcName: ""
    property string targetAppId: ""
    property string targetAppName: ""
    property int settingsRevision: 0
    property string promotedNotice: ""
    property alias bitrateGuideExpanded: settingsEditor.bitrateGuideExpanded

    readonly property var settings: {
        void drawer.settingsRevision;
        if (drawer.scope === "pc" && drawer.targetPcId.length > 0)
            return App.streamSettings.pcStreamSettings(drawer.targetPcId);
        if (drawer.scope === "game" && drawer.targetPcId.length > 0 && drawer.targetAppId.length > 0)
            return App.streamSettings.gameStreamSettings(drawer.targetPcId, drawer.targetAppId);
        return App.streamSettings.liveStreamSettings;
    }

    readonly property bool isAuto: Boolean(drawer.settings.isAuto)
    readonly property bool hasOverrides: drawer.scope === "live"
        ? (drawer.settings.hasLiveVideoOverrides !== undefined
           ? Boolean(drawer.settings.hasLiveVideoOverrides)
           : (Boolean(drawer.settings.hasLiveOverrides) || !drawer.isAuto))
        : Boolean(drawer.settings.hasOverrides)
    readonly property bool canSaveForGame: drawer.scope === "live"
                                           && Boolean(drawer.settings.canSaveForGame)
    readonly property bool canSaveForPc: drawer.scope === "live"
                                         && Boolean(drawer.settings.canSaveForPc)

    readonly property string drawerTitle: {
        if (drawer.scope === "game")
            return qsTr("Game settings");
        if (drawer.scope === "live")
            return qsTr("Video stream");
        return qsTr("Stream quality");
    }

    readonly property string drawerSubtitle: {
        if (drawer.scope === "game") {
            const base = drawer.targetAppName.length > 0 ? drawer.targetAppName : qsTr("Game");
            return drawer.hasOverrides
                ? qsTr("%1 · Custom overrides active").arg(base)
                : qsTr("%1 · Inheriting defaults").arg(base);
        }
        if (drawer.scope === "pc") {
            const pc = drawer.targetPcName.length > 0 ? drawer.targetPcName : qsTr("PC");
            return drawer.hasOverrides
                ? qsTr("%1 · Custom overrides active").arg(pc)
                : qsTr("%1 · Inheriting global defaults").arg(pc);
        }
        return App.streamSettings.resolvedAutoDisplaySummary;
    }

    signal closed()

    function open() {
        drawer.scope = "live";
        drawer.targetPcId = "";
        drawer.targetPcName = "";
        drawer.targetAppId = "";
        drawer.targetAppName = "";
        drawer.promotedNotice = "";
        ++drawer.settingsRevision;
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function openForPc(pcId, pcName) {
        drawer.scope = "pc";
        drawer.targetPcId = String(pcId || "");
        drawer.targetPcName = String(pcName || "");
        drawer.targetAppId = "";
        drawer.targetAppName = "";
        drawer.promotedNotice = "";
        ++drawer.settingsRevision;
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function openForGame(pcId, appId, appName) {
        drawer.scope = "game";
        drawer.targetPcId = String(pcId || "");
        drawer.targetPcName = "";
        drawer.targetAppId = String(appId || "");
        drawer.targetAppName = String(appName || "");
        drawer.promotedNotice = "";
        ++drawer.settingsRevision;
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function close() {
        if (!drawer.drawerOpen)
            return;
        drawer.drawerOpen = false;
        drawer.promotedNotice = "";
        drawer.closed();
    }

    function updateSetting(patch) {
        drawer.promotedNotice = "";
        if (drawer.scope === "pc" && drawer.targetPcId.length > 0)
            App.streamSettings.setPcStreamSettings(drawer.targetPcId, patch);
        else if (drawer.scope === "game" && drawer.targetPcId.length > 0 && drawer.targetAppId.length > 0)
            App.streamSettings.setGameStreamSettings(drawer.targetPcId, drawer.targetAppId, patch);
        else
            App.streamSettings.setLiveVideoSettings(patch);
        ++drawer.settingsRevision;
    }

    function resetAll() {
        drawer.promotedNotice = "";
        if (drawer.scope === "pc" && drawer.targetPcId.length > 0)
            App.streamSettings.resetPcStreamSettings(drawer.targetPcId);
        else if (drawer.scope === "game" && drawer.targetPcId.length > 0 && drawer.targetAppId.length > 0)
            App.streamSettings.resetGameStreamSettings(drawer.targetPcId, drawer.targetAppId);
        else
            App.streamSettings.resetLiveVideoSettings();
        ++drawer.settingsRevision;
    }

    function resetSingleField(key) {
        if (drawer.scope === "live")
            return;
        const patch = {};
        patch[key] = "__inherit__";
        drawer.updateSetting(patch);
    }

    Connections {
        target: App.streamSettings
        function onStreamSettingsChanged() { ++drawer.settingsRevision; }
        function onDisplayCapabilitiesChanged() { ++drawer.settingsRevision; }
    }

    opacity: drawer.drawerOpen ? 1.0 : 0.0
    visible: opacity > 0.0
    enabled: drawer.drawerOpen

    Behavior on opacity {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Keys.onEscapePressed: function (event) {
        drawer.close();
        event.accepted = true;
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        onClicked: drawer.close()
    }

    component PillChoice: AbstractButton {
        id: pill
        property bool activeState: false

        leftPadding: Tokens.s4
        rightPadding: Tokens.s4
        topPadding: Tokens.s2
        bottomPadding: Tokens.s2
        implicitHeight: Math.max(Tokens.minTouch,
                                 pillText.implicitHeight + pill.topPadding + pill.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        opacity: pill.enabled ? 1.0 : Tokens.disabledOpacity

        Accessible.role: Accessible.RadioButton
        Accessible.name: pill.text
        Accessible.checkable: true
        Accessible.checked: pill.activeState

        background: Item {
            Rectangle {
                anchors.fill: parent
                radius: Tokens.radiusButton
                color: pill.activeState ? Theme.playPillActiveFill
                     : pill.hovered ? Theme.playPillHover
                     : "transparent"
                border.width: 1
                border.color: pill.activeState ? Theme.playPillPrimary : Theme.playPillBorder
            }
            Face.FocusFace {
                active: pill.visualFocus
                cornerRadius: Tokens.radiusButton
                ringColor: Theme.playPillPrimary
            }
        }

        contentItem: Text {
            id: pillText
            text: pill.text
            font.pixelSize: Tokens.textDetail
            font.weight: pill.activeState ? Font.DemiBold : Font.Normal
            color: !pill.enabled ? Theme.playPillDisabled
                 : pill.activeState ? Theme.playPillPrimary
                 : Theme.playPillText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    Rectangle {
        id: panel
        objectName: "playQuickSettingsPanel"
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: Math.min(Tokens.desktopInspectorWidth,
                        Math.max(Tokens.cardMinWidth, parent.width - Tokens.s8))
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillBorder

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Tokens.s6
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Text {
                        text: drawer.drawerTitle
                        font.pixelSize: Tokens.textHeading
                        font.weight: Font.DemiBold
                        color: Theme.playPillText
                    }
                    Text {
                        objectName: "playQuickSettingsSubtitle"
                        text: drawer.drawerSubtitle
                        font.pixelSize: Tokens.textDetail
                        color: Theme.playPillMuted
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }

                AbstractButton {
                    id: closeBtn
                    objectName: "playQuickSettingsCloseButton"
                    implicitWidth: Tokens.minTouch
                    implicitHeight: Tokens.minTouch
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Done")
                    onClicked: drawer.close()

                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            radius: Tokens.radiusButton
                            color: closeBtn.hovered ? Theme.playPillHover : "transparent"
                        }
                        Face.FocusFace {
                            active: closeBtn.visualFocus
                            cornerRadius: Tokens.radiusButton
                            ringColor: Theme.playPillPrimary
                        }
                    }

                    contentItem: Text {
                        text: "×"
                        font.pixelSize: Tokens.textHeading
                        color: Theme.playPillText
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            Flickable {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: settingsEditor.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                Shared.StreamSettingsEditor {
                    id: settingsEditor
                    width: parent.width
                    scope: drawer.scope
                    settings: drawer.settings
                    darkOverlay: true
                    onSettingChanged: function (patch) { drawer.updateSetting(patch); }
                    onFieldReset: function (fieldKey) { drawer.resetSingleField(fieldKey); }
                }
            }

            // Scope promotion row (live session only)
            ColumnLayout {
                visible: drawer.scope === "live"
                Layout.fillWidth: true
                spacing: Tokens.s2

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Theme.playPillBorder
                }

                Text {
                    objectName: "playQuickSettingsScopeNote"
                    text: drawer.promotedNotice.length > 0
                          ? drawer.promotedNotice
                          : qsTr("This session · changes apply live")
                    font.pixelSize: Tokens.textCaption
                    color: drawer.promotedNotice.length > 0
                           ? Theme.playPillPrimary
                           : Theme.playPillMuted
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    PillChoice {
                        objectName: "playQuickSettingsSaveGameButton"
                        visible: drawer.canSaveForGame
                        text: qsTr("Save video for this game")
                        onClicked: {
                            if (App.streamSettings.saveLiveVideoForGame())
                                drawer.promotedNotice = qsTr("Saved video settings for this game.");
                            ++drawer.settingsRevision;
                        }
                    }

                    PillChoice {
                        objectName: "playQuickSettingsSavePcButton"
                        visible: drawer.canSaveForPc
                        text: qsTr("Save video for this PC")
                        onClicked: {
                            if (App.streamSettings.saveLiveVideoForPc())
                                drawer.promotedNotice = qsTr("Saved video settings for this PC.");
                            ++drawer.settingsRevision;
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                PillChoice {
                    objectName: "playQuickSettingsResetButton"
                    text: drawer.scope === "live"
                          ? qsTr("Reset video to default")
                          : qsTr("Reset to default")
                    enabled: drawer.hasOverrides
                    onClicked: drawer.resetAll()
                }

                Item { Layout.fillWidth: true }

                PillChoice {
                    text: qsTr("Done")
                    activeState: true
                    onClicked: drawer.close()
                }
            }
        }
    }
}
