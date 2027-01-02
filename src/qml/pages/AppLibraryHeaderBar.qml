// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome
import Dish.Kit.Face as Face

ColumnLayout {
    id: hdrBar

    required property string connectionId
    required property string pcName
    required property bool pcOffline
    required property bool canWakeThisPc
    property bool waking: false
    property bool wakeStillWaiting: false
    property bool wakeTimedOut: false
    required property int totalAppCount
    required property var sortLabelsList
    required property string currentSortLabel
    required property var filterChips

    signal searchChanged(string query)
    signal sortLabelPicked(string label)
    signal filterPicked(string token)
    signal clearFiltersRequested()

    function focusSearch() {
        searchField.forceActiveFocus(Qt.TabFocusReason);
    }

    spacing: Tokens.sectionGap

    component FilterPill: AbstractButton {
        id: dp
        property bool activeState: false

        leftPadding: Tokens.s3; rightPadding: Tokens.s3
        topPadding: Tokens.s1; bottomPadding: Tokens.s1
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
            Face.FocusFace { active: dp.visualFocus; cornerRadius: Tokens.radiusButton; ringColor: Theme.focusRing }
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

    Kit.Callout {
        visible: hdrBar.pcOffline
        Layout.fillWidth: true
        tone: Kit.Callout.Warning
        text: hdrBar.waking
              ? (hdrBar.wakeStillWaiting
                 ? qsTranslate("dish::qml::PlayViewModel", "Still waiting for the PC")
                 : qsTranslate("PcDetailPage", "Waking…"))
              : hdrBar.wakeTimedOut
                ? qsTranslate("dish::qml::PlayViewModel",
                              "%1 didn't wake up. Check Wake-on-LAN in BIOS or Windows network settings.")
                  .arg(hdrBar.pcName)
                : hdrBar.canWakeThisPc
                  ? qsTranslate("AppLibraryPage", "%1 is offline. Pick any game to wake it and start playing.").arg(hdrBar.pcName)
                  : qsTranslate("AppLibraryPage", "%1 is offline. Showing your cached library.").arg(hdrBar.pcName)

        Kit.OutlineButton {
            visible: hdrBar.canWakeThisPc && !hdrBar.waking
            size: Kit.DishButton.Small
            text: hdrBar.wakeTimedOut
                  ? qsTranslate("PcDetailPage", "Try again")
                  : qsTranslate("AppLibraryPage", "Wake PC")
            onClicked: App.connections.wakePc(hdrBar.connectionId, "")
        }
        Kit.KitButton {
            visible: hdrBar.canWakeThisPc && hdrBar.waking
            size: Kit.DishButton.Small
            text: qsTranslate("PcDetailPage", "Cancel")
            onClicked: App.connections.cancelWakePc(hdrBar.connectionId)
        }
    }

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
                                Math.max(Tokens.posterCardMinWidth, hdrBar.width))
                placeholderText: qsTranslate("AppLibraryPage", "Search library")
                Accessible.name: qsTranslate("AppLibraryPage", "Search library")
                text: App.library.appLibraryModel.searchQuery
                onTextChanged: hdrBar.searchChanged(text)
            }

            Kit.ComboButton {
                id: sortCombo
                objectName: "appLibrarySortCombo"
                options: hdrBar.sortLabelsList
                value: hdrBar.currentSortLabel
                onPicked: function (label) { hdrBar.sortLabelPicked(label); }
            }

            Kit.OutlineButton {
                objectName: "appLibraryRefreshButton"
                size: Kit.DishButton.Small
                enabled: !App.library.isAppLibraryScanning(hdrBar.connectionId) && !hdrBar.pcOffline
                text: App.library.isAppLibraryScanning(hdrBar.connectionId)
                      ? qsTranslate("AppLibraryPage", "Scanning library…")
                      : qsTranslate("AppLibraryPage", "Refresh library")
                onClicked: App.library.refreshAppLibrary(hdrBar.connectionId)
            }
        }

        Flow {
            id: filterChipFlow
            objectName: "appLibraryFilterChips"
            Layout.fillWidth: true
            spacing: Tokens.s2

            Repeater {
                model: hdrBar.filterChips
                delegate: FilterPill {
                    required property var modelData
                    text: String(modelData.label || "")
                    activeState: App.library.appLibraryModel.filterMode === String(modelData.token || "all")
                    onClicked: hdrBar.filterPicked(String(modelData.token || "all"))
                }
            }
        }
    }

    Kit.EmptyState {
        visible: App.library.appLaunchersModel.count === 0 && App.library.appLibraryModel.count === 0
        Layout.fillWidth: true
        glyph: "apps"
        title: hdrBar.totalAppCount === 0
               ? qsTranslate("AppLibraryPage", "No apps reported yet")
               : qsTranslate("AppLibraryPage", "No matching games")
        body: hdrBar.totalAppCount === 0
              ? qsTranslate("AppLibraryPage",
                            "Connect to this PC or refresh the library to load installed games and launchers.")
              : qsTranslate("AppLibraryPage", "Try clearing your search or choosing another filter.")
        actionText: hdrBar.totalAppCount === 0
                    ? qsTranslate("AppLibraryPage", "Refresh library")
                    : qsTranslate("AppLibraryPage", "Show all")
        showAction: true
        onActionRequested: {
            if (hdrBar.totalAppCount === 0)
                App.library.refreshAppLibrary(hdrBar.connectionId);
            else
                hdrBar.clearFiltersRequested();
        }
    }
}
