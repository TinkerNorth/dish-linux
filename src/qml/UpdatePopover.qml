// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The panel behind the update pill. It NEVER opens by itself and never takes
// focus: an update is an offer, not an interruption, and the app must stay
// usable with it on screen. Every action here is also reachable from Settings,
// so dismissing it costs the user nothing.

import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

Popup {
    id: popover

    readonly property real maxPopoverWidth:
        Overlay.overlay
        ? Math.max(240, Math.min(Tokens.sheetMaxWidth, Overlay.overlay.width - 2 * Tokens.s4))
        : Tokens.sheetMaxWidth
    readonly property real maxPopoverHeight:
        Overlay.overlay && Overlay.overlay.height > 64 ? Overlay.overlay.height - 64 : 0

    width: Math.min(Math.round(320 * Tokens.textScale), popover.maxPopoverWidth)
    implicitHeight: popover.maxPopoverHeight > 0
                    ? Math.min(popoverCol.implicitHeight + popover.topPadding + popover.bottomPadding,
                               popover.maxPopoverHeight)
                    : popoverCol.implicitHeight + popover.topPadding + popover.bottomPadding
    margins: Tokens.s4
    padding: Tokens.s7

    modal: false
    dim: false
    focus: false
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        radius: Tokens.radiusDialog
        color: Theme.surface
        border.width: 1
        border.color: Theme.highContrast ? Theme.outlineStrong : Theme.outline
        layer.enabled: true
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowBlur: Math.min(1.0, Math.max(0.0, Theme.shadowOverlayBlur / 32.0))
            shadowVerticalOffset: Theme.shadowOverlayY
            shadowColor: Theme.shadowOverlayColor
        }
    }

    contentItem: ColumnLayout {
        id: popoverCol
        spacing: Tokens.s4

        Label {
            Layout.fillWidth: true
            text: qsTr("Update available")
            color: Theme.onSurface
            font.pixelSize: Tokens.textHeading
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
        }

        ScrollView {
            id: bodyScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: bodyCol.implicitHeight
            Layout.maximumHeight: bodyCol.implicitHeight
            contentWidth: availableWidth
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
                id: bodyCol
                width: bodyScroll.availableWidth
                spacing: Tokens.s4

                // The offer's one fact, in the mono voice the app uses for every
                // machine reading.
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Dish %1").arg(App.updates.updateVersion)
                    color: Theme.muted
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Dish is installed by your package manager, so it updates itself there. The release page has the packages and the notes.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textSummary
                    wrapMode: Text.WordWrap
                }

                Kit.Callout {
                    Layout.fillWidth: true
                    visible: App.updates.updateRequired
                    tone: Kit.Callout.Warning
                    text: qsTr("This version is no longer supported.")
                }
            }
        }

        Flow {
            Layout.fillWidth: true
            Layout.topMargin: Tokens.s2
            spacing: Tokens.s3

            Kit.KitButton {
                text: qsTr("Open release page")
                onClicked: {
                    popover.close();
                    App.updates.openReleaseNotes();
                }
            }

            // Hidden while the update is required: there is nothing to skip to.
            Kit.OutlineButton {
                visible: !App.updates.updateRequired
                size: Kit.DishButton.Small
                text: qsTr("Skip this version")
                onClicked: {
                    popover.close();
                    App.updates.skipUpdate();
                }
            }
        }
    }
}
