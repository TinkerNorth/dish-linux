// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import "../kit" as Kit
import Dish.Chrome

ColumnLayout {
    id: launcherSec

    required property string connectionId
    required property int settingsRevision

    signal appFocused(string appId, string appName)
    signal launchRequested(string appId, string appName)
    signal detailRequested(string appId)
    signal contextMenuRequested(var targetItem, real menuX, real menuY, var data)

    visible: App.library.appLaunchersModel.count > 0
    spacing: Tokens.s4

    Kit.SectionHeader {
        label: qsTranslate("AppLibraryPage", "Desktop and launchers")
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
                    launcherCard.heroArtUrl.length > 0 ? launcherCard.heroArtUrl : launcherCard.artUrl
                readonly property bool hasCustom: launcherCard.hasCustomSettings
                    || (launcherSec.settingsRevision >= 0
                        && App.streamSettings.hasGameStreamOverrides(launcherSec.connectionId, launcherCard.appId))
                readonly property bool hasArtReady: !Theme.highContrast && launcherImg.status === Image.Ready

                width: launcherFlow.lCardW
                height: Math.round(launcherCard.width * 9 / 16)
                padding: Tokens.s0
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus
                scale: (App.handheldMode && launcherCard.activeFocus) ? Tokens.handheldFocusScale : 1.0

                Behavior on scale {
                    NumberAnimation {
                        duration: Tokens.reducedMotion ? 0 : Tokens.durFast
                        easing.type: Easing.OutCubic
                    }
                }

                Accessible.role: Accessible.Button
                Accessible.name: launcherCard.name

                onActiveFocusChanged: {
                    if (launcherCard.activeFocus)
                        launcherSec.appFocused(launcherCard.appId, launcherCard.name);
                }
                onClicked: launcherSec.launchRequested(launcherCard.appId, launcherCard.name)

                Keys.onPressed: function (event) {
                    if (event.key === Qt.Key_Menu
                        || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
                        launcherSec.contextMenuRequested(launcherCard, launcherCard.width / 2,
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
                        launcherSec.contextMenuRequested(launcherCard,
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
                                  ? Image.PreserveAspectFit : Image.PreserveAspectCrop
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

                            Kit.StatusMark { visible: launcherCard.running; token: "success" }
                            Label {
                                text: launcherCard.running
                                      ? qsTranslate("AppLibraryPage", "Running")
                                      : qsTranslate("AppLibraryPage", "Custom")
                                font.pixelSize: Tokens.textCaption
                                font.weight: Font.DemiBold
                                color: Theme.artOnScrim
                            }
                        }
                    }

                    AbstractButton {
                        id: launcherGearBtn
                        visible: launcherCard.hovered || launcherGearBtn.hovered || launcherCard.activeFocus
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: Tokens.s2
                        implicitWidth: Tokens.minTouch
                        implicitHeight: Tokens.minTouch
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTranslate("AppLibraryPage", "Game settings")
                        onClicked: launcherSec.detailRequested(launcherCard.appId)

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
                            text: qsTranslate("AppLibraryPage", "Play")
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
