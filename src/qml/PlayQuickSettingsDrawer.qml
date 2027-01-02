// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayQuickSettingsDrawer: D-103 trailing 340 px Stream Settings drawer.
// Supports all 3 interactive scopes ("live" | "pc" | "game") by embedding the
// shared StreamSettingsEditor (canonical 11-stop bitrate ladder, collapsible
// guide, soundStrategy knob, and per-field provenance/reset).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit
import "shared" as Shared

Kit.PlaySideDrawer {
    id: drawer

    // "live" | "pc" | "game"
    property string scope: "live"
    property string targetPcId: ""
    property string targetPcName: ""
    property string targetAppId: ""
    property string targetAppName: ""
    property int settingsRevision: 0
    property string promotedNotice: ""
    property alias bitrateGuideExpanded: settingsEditor.bitrateGuideExpanded

    panelObjectName: "playQuickSettingsPanel"
    initialFocusItem: closeBtn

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

    function openLive() {
        drawer.scope = "live";
        drawer.targetPcId = "";
        drawer.targetPcName = "";
        drawer.targetAppId = "";
        drawer.targetAppName = "";
        drawer.promotedNotice = "";
        ++drawer.settingsRevision;
        drawer.drawerOpen = true;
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
    }

    function dismissDrawer() {
        drawer.promotedNotice = "";
        drawer.drawerOpen = false;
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

    onDrawerOpenChanged: {
        if (drawer.drawerOpen) {
            drawer.promotedNotice = "";
            ++drawer.settingsRevision;
        } else {
            drawer.promotedNotice = "";
        }
    }

    Connections {
        target: App.streamSettings
        function onStreamSettingsChanged() { ++drawer.settingsRevision; }
        function onDisplayCapabilitiesChanged() { ++drawer.settingsRevision; }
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

            Kit.DarkCinemaButton {
                id: closeBtn
                objectName: "playQuickSettingsCloseButton"
                surface: "ghost"
                text: "×"
                labelPixelSize: Tokens.textHeading
                boldLabel: false
                leftPadding: Tokens.s0
                rightPadding: Tokens.s0
                implicitWidth: Tokens.minTouch
                implicitHeight: Tokens.minTouch
                Accessible.name: qsTr("Done")
                onClicked: drawer.closeRequested("done")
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

                Kit.DarkCinemaButton {
                    objectName: "playQuickSettingsSaveGameButton"
                    visible: drawer.canSaveForGame
                    text: qsTr("Save video for this game")
                    onClicked: {
                        if (App.streamSettings.saveLiveVideoForGame())
                            drawer.promotedNotice = qsTr("Saved video settings for this game.");
                        ++drawer.settingsRevision;
                    }
                }

                Kit.DarkCinemaButton {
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

            Kit.DarkCinemaButton {
                objectName: "playQuickSettingsResetButton"
                text: drawer.scope === "live"
                      ? qsTr("Reset video to default")
                      : qsTr("Reset to default")
                enabled: drawer.hasOverrides
                onClicked: drawer.resetAll()
            }

            Item { Layout.fillWidth: true }

            Kit.DarkCinemaButton {
                text: qsTr("Done")
                active: true
                onClicked: drawer.closeRequested("done")
            }
        }
    }
}
