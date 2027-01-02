// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import "../kit" as Kit
import Dish.Chrome

AbstractButton {
    id: posterCard

    required property string connectionId
    required property int settingsRevision
    required property string appId
    required property string name
    required property string monogram
    required property int fallbackPaletteIdx
    required property string sourceName
    required property string artUrl
    required property bool hasArt
    required property bool artAvailable
    required property bool running
    required property bool closable
    required property bool favorite
    required property bool hdrSupported
    required property bool hasCustomSettings

    signal appFocused(string appId, string appName)
    signal launchRequested(string appId, string appName)
    signal detailRequested(string appId)
    signal contextMenuRequested(var targetItem, real menuX, real menuY, var data)

    padding: Tokens.s0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    scale: (App.handheldMode && posterCard.activeFocus) ? Tokens.handheldFocusScale : 1.0

    readonly property bool hasCustom: posterCard.hasCustomSettings
        || (posterCard.settingsRevision >= 0
            && App.streamSettings.hasGameStreamOverrides(posterCard.connectionId, posterCard.appId))
    readonly property bool hasArtReady: !Theme.highContrast && coverImg.status === Image.Ready

    Behavior on scale {
        NumberAnimation {
            duration: Tokens.reducedMotion ? 0 : Tokens.durFast
            easing.type: Easing.OutCubic
        }
    }

    Accessible.role: Accessible.Button
    Accessible.name: posterCard.name

    Component.onCompleted: {
        if (posterCard.artAvailable && !posterCard.hasArt
            && posterCard.connectionId.length > 0 && posterCard.appId.length > 0) {
            App.library.requestAppArt(posterCard.connectionId, posterCard.appId, "cover");
        }
    }

    onActiveFocusChanged: {
        if (posterCard.activeFocus)
            posterCard.appFocused(posterCard.appId, posterCard.name);
    }
    onClicked: posterCard.launchRequested(posterCard.appId, posterCard.name)

    Keys.onPressed: function (event) {
        if (event.key === Qt.Key_Menu
            || (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier))) {
            posterCard.contextMenuRequested(posterCard, posterCard.width / 2,
                                            posterCard.height / 2, {
                appId: posterCard.appId,
                name: posterCard.name,
                running: posterCard.running,
                closable: posterCard.closable,
                favorite: posterCard.favorite
            });
            event.accepted = true;
        }
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: function (eventPoint) {
            posterCard.contextMenuRequested(posterCard,
                                            eventPoint.position.x,
                                            eventPoint.position.y, {
                appId: posterCard.appId,
                name: posterCard.name,
                running: posterCard.running,
                closable: posterCard.closable,
                favorite: posterCard.favorite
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
                       : Theme.fallbackStopStart(posterCard.fallbackPaletteIdx)
            }
            GradientStop {
                position: 1.0
                color: Theme.highContrast
                       ? Theme.surfaceDim
                       : Theme.fallbackStopEnd(posterCard.fallbackPaletteIdx)
            }
        }
        border.width: posterCard.visualFocus ? 2 : 1
        border.color: posterCard.visualFocus ? Theme.focusRing
                    : posterCard.running ? Theme.primary
                    : Theme.outlineSubtle
        clip: true

        Image {
            id: coverImg
            anchors.fill: parent
            source: Theme.highContrast ? "" : posterCard.artUrl
            sourceSize.width: Math.round(posterCard.width * Screen.devicePixelRatio)
            sourceSize.height: Math.round(posterCard.height * Screen.devicePixelRatio)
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
                text: posterCard.monogram || "?"
                font.pixelSize: Tokens.textTitle
                font.weight: Font.DemiBold
                color: Theme.highContrast ? Theme.primary : Theme.artOnScrim
            }
        }

        Rectangle {
            visible: posterCard.running || posterCard.favorite
                     || posterCard.hasCustom || posterCard.hdrSupported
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

                Kit.StatusMark { visible: posterCard.running; token: "success" }
                Label {
                    text: posterCard.running ? qsTranslate("AppLibraryPage", "Running")
                        : posterCard.favorite ? qsTranslate("AppLibraryPage", "Favorite")
                        : posterCard.hasCustom ? qsTranslate("AppLibraryPage", "Custom")
                        : qsTranslate("AppLibraryPage", "HDR")
                    font.pixelSize: Tokens.textCaption
                    font.weight: Font.DemiBold
                    color: Theme.artOnScrim
                }
            }
        }

        AbstractButton {
            id: posterGearBtn
            objectName: "posterCardGearButton"
            visible: posterCard.hovered || posterGearBtn.hovered || posterCard.activeFocus
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: Tokens.s2
            implicitWidth: Tokens.minTouch
            implicitHeight: Tokens.minTouch
            hoverEnabled: true
            focusPolicy: Qt.StrongFocus
            Accessible.role: Accessible.Button
            Accessible.name: qsTranslate("AppLibraryPage", "Game settings")
            onClicked: posterCard.detailRequested(posterCard.appId)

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
                text: posterCard.name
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
                    text: qsTranslate("AppLibraryPage", "Play")
                    color: Theme.primary
                    font.pixelSize: Tokens.textCaption
                    font.weight: Font.DemiBold
                }
            }
        }
    }
}
