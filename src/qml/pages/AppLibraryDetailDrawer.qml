// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import "../shared" as Shared
import Dish.Chrome

Rectangle {
    id: detailDrawer

    objectName: "appLibraryDetailDrawer"

    required property bool detailOpen
    required property var selectedApp
    required property string selectedSourceName
    required property bool pcOffline
    required property bool canWakeThisPc
    required property var msState
    required property bool selectedIsFavorite
    required property bool selectedHasOverrides
    required property var selectedGameSettings

    signal closeRequested()
    signal launchRequested(string appId, string appName)
    signal toggleFavoriteRequested()
    signal closeAppRequested(string appId, string appName)
    signal resetAllRequested()
    signal settingChanged(var patch)
    signal fieldReset(string fieldKey)

    function focusPlayButton() {
        drawerPlayBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function formatPlaytime(minutes) {
        const m = Number(minutes || 0);
        if (m <= 0)
            return "";
        if (m < 60)
            return qsTranslate("AppLibraryPage", "%1 min").arg(m);
        const hours = (m / 60.0).toFixed(m >= 600 ? 0 : 1);
        return qsTranslate("AppLibraryPage", "%1 hrs").arg(hours);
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
            return qsTranslate("AppLibraryPage", "%1 GB").arg(gb.toFixed(gb >= 10.0 ? 0 : 1));
        const mb = Math.max(1, Math.round(b / (1024 * 1024)));
        return qsTranslate("AppLibraryPage", "%1 MB").arg(mb);
    }

    visible: detailDrawer.detailOpen && detailDrawer.selectedApp !== null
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
                source: !Theme.highContrast && detailDrawer.selectedApp
                        ? String(detailDrawer.selectedApp.heroArtUrl
                                 || detailDrawer.selectedApp.artUrl || "")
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
                Accessible.name: qsTranslate("AppLibraryPage", "Close")
                onClicked: detailDrawer.closeRequested()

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
                    text: detailDrawer.selectedApp ? String(detailDrawer.selectedApp.name || "") : ""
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
                        if (!detailDrawer.selectedApp)
                            return "";
                        const parts = [];
                        if (detailDrawer.selectedSourceName.length > 0)
                            parts.push(detailDrawer.selectedSourceName);
                        const pt = detailDrawer.formatPlaytime(detailDrawer.selectedApp.playtimeMinutes);
                        if (pt.length > 0)
                            parts.push(pt);
                        const sz = detailDrawer.formatInstallSize(detailDrawer.selectedApp.sizeOnDiskBytes);
                        if (sz.length > 0)
                            parts.push(sz);
                        const lp = detailDrawer.formatLastPlayed(detailDrawer.selectedApp.lastPlayed);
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
                            if (detailDrawer.pcOffline && detailDrawer.canWakeThisPc)
                                return qsTranslate("AppLibraryPage", "Wake and play");
                            const cta = String(detailDrawer.msState && detailDrawer.msState.primaryCta
                                               ? detailDrawer.msState.primaryCta : "play");
                            if (cta === "returnToStream")
                                return qsTranslate("AppLibraryPage", "Return to stream");
                            if (cta === "joinStream")
                                return qsTranslate("AppLibraryPage", "Join stream");
                            return qsTranslate("AppLibraryPage", "Play");
                        }
                        onClicked: {
                            if (detailDrawer.selectedApp) {
                                detailDrawer.launchRequested(
                                    String(detailDrawer.selectedApp.appId || ""),
                                    String(detailDrawer.selectedApp.name || ""));
                            }
                        }
                    }

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: detailDrawer.selectedIsFavorite
                              ? qsTranslate("AppLibraryPage", "Remove favorite")
                              : qsTranslate("AppLibraryPage", "Favorite")
                        onClicked: detailDrawer.toggleFavoriteRequested()
                    }

                    Kit.DishButton {
                        visible: Boolean(detailDrawer.selectedApp && detailDrawer.selectedApp.running
                                         && detailDrawer.selectedApp.closable)
                        size: Kit.DishButton.Small
                        variant: Kit.DishButton.Destructive
                        text: qsTranslate("AppLibraryPage", "Close app")
                        onClicked: detailDrawer.closeAppRequested(
                            String(detailDrawer.selectedApp.appId || ""),
                            String(detailDrawer.selectedApp.name || ""))
                    }

                    Kit.OutlineButton {
                        objectName: "appLibraryResetGameSettingsButton"
                        visible: detailDrawer.selectedHasOverrides
                        size: Kit.DishButton.Small
                        text: qsTranslate("AppLibraryPage", "Reset to default")
                        onClicked: detailDrawer.resetAllRequested()
                    }
                }

                Shared.StreamSettingsEditor {
                    Layout.fillWidth: true
                    scope: "game"
                    settings: detailDrawer.selectedGameSettings
                    darkOverlay: false
                    onSettingChanged: function (patch) { detailDrawer.settingChanged(patch); }
                    onFieldReset: function (fieldKey) { detailDrawer.fieldReset(fieldKey); }
                }
            }
        }
    }
}
