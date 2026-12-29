// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "kit" as Kit

ColumnLayout {
    id: hdr

    required property var destinations
    required property int currentIndex
    required property bool handheldMode
    required property bool backVisible
    required property bool compactHeader
    required property real contentWidth
    required property string headerTitle
    required property string headerSub
    required property string headerProgress
    required property string headerDot
    required property string headerAddBinding
    required property var sessionEntries
    required property bool sessionCompact

    readonly property int troubleSessionCount: {
        let count = 0;
        for (let i = 0; i < hdr.sessionEntries.length; ++i) {
            const e = hdr.sessionEntries[i];
            if ((e.sessionFailure && e.sessionFailure.length > 0)
                    || e.linkState === "stale" || e.linkState === "unstable")
                count += 1;
        }
        return count;
    }
    readonly property bool hasErrorSession: {
        for (let i = 0; i < hdr.sessionEntries.length; ++i) {
            const e = hdr.sessionEntries[i];
            if (e.linkState === "stale"
                    || (e.sessionFailure && e.sessionFailure.length > 0 && e.sessionFailure !== "busy"))
                return true;
        }
        return false;
    }
    readonly property bool hasSessions: hdr.sessionEntries.length > 0
    readonly property string sessionPillLabel: {
        if (!hdr.hasSessions)
            return "";
        const n = hdr.sessionEntries.length;
        const streaming = App.controllers.streamingSlotCount > 0;
        let base = "";
        if (n === 1) {
            const only = hdr.sessionEntries[0];
            if (streaming && only.live) base = qsTranslate("AppShell", "Streaming to %1").arg(only.label);
            else if (only.live) base = qsTranslate("AppShell", "Connected to %1").arg(only.label);
            else if (only.linkState === "connecting") base = qsTranslate("AppShell", "Connecting to %1").arg(only.label);
            else base = qsTranslate("AppShell", "%1 · Attention").arg(only.label);
        } else if (n > 1) {
            base = streaming
                   ? qsTranslate("AppShell", "Streaming to %n PC(s)", "", n)
                   : qsTranslate("AppShell", "%n PC(s) active", "", n);
            if (hdr.troubleSessionCount > 0)
                base = qsTranslate("AppShell", "%1 · %n need attention", "", hdr.troubleSessionCount).arg(base);
        } else {
            base = qsTranslate("AppShell", "Streaming");
        }
        if (App.settings.keepAwakeLid) return qsTranslate("AppShell", "%1 · Awake (lid closed)").arg(base);
        if (App.settings.keepAwakeReach === "display") return qsTranslate("AppShell", "%1 · Display awake").arg(base);
        if (App.settings.keepAwakeReach === "system") return qsTranslate("AppShell", "%1 · Awake").arg(base);
        return base;
    }

    readonly property bool headerFocused: backChevron.activeFocus || addBinding.activeFocus
                                          || sessionPill.activeFocus
                                          || sessionDisclosure.activeFocus
                                          || micChip.activeFocus || updatePill.activeFocus
    readonly property bool sessionPopoverOpened: sessionPopover.opened

    signal destinationRequested(int index)
    signal backRequested()
    signal openSetupWizardRequested()
    signal toggleSessionCompactRequested()
    signal openPcRequested(string connectionId, string label)
    signal openPowerSettingsRequested()

    function closeSessionPopover() {
        if (sessionPopover.opened) {
            sessionPopover.close();
            return true;
        }
        return false;
    }

    function firstFocusTarget() {
        if (backChevron.visible && backChevron.enabled)
            return backChevron;
        if (addBinding.visible && addBinding.enabled)
            return addBinding;
        if (sessionPill.visible && sessionPill.enabled)
            return sessionPill;
        if (sessionDisclosure.visible && sessionDisclosure.enabled)
            return sessionDisclosure;
        if (micChip.visible && micChip.enabled)
            return micChip;
        if (updatePill.visible && updatePill.enabled)
            return updatePill;
        return null;
    }

    spacing: Tokens.s0

    // D-100 SteamOS / Handheld 48 px top tab bar (LB | Tabs | RB)
    Rectangle {
        id: handheldTopNav
        objectName: "handheldTopNav"
        visible: hdr.handheldMode
        Layout.fillWidth: true
        Layout.preferredHeight: Tokens.handheldNavBar
        color: Theme.surface

        Rectangle {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: 1
            color: Theme.outline
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Tokens.s6
            anchors.rightMargin: Tokens.s6
            spacing: Tokens.s4

            Kit.AppMark {
                Layout.preferredWidth: Tokens.glyphSm
                Layout.preferredHeight: Tokens.glyphSm
            }

            Rectangle {
                implicitWidth: lbBadge.implicitWidth + Tokens.s4
                implicitHeight: Tokens.glyphMd
                radius: Tokens.radiusChip
                color: Theme.surfaceDim
                border.width: 1
                border.color: Theme.outlineStrong
                Text {
                    id: lbBadge
                    anchors.centerIn: parent
                    text: App.controllers.activeGamepadFamily === "playstation"
                          || App.controllers.activeGamepadFamily === "steamDeck"
                          ? "L1" : (App.controllers.activeGamepadFamily === "nintendo" ? "L" : "LB")
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textCaption
                    font.weight: Font.DemiBold
                    color: Theme.muted
                }
            }

            Repeater {
                model: hdr.destinations
                delegate: AbstractButton {
                    id: navTab
                    required property var modelData
                    required property int index
                    readonly property bool active: navTab.index === hdr.currentIndex

                    leftPadding: Tokens.s5
                    rightPadding: Tokens.s5
                    implicitHeight: Tokens.minTouch
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    Accessible.role: Accessible.PageTab
                    Accessible.name: navTab.modelData.label

                    onClicked: hdr.destinationRequested(navTab.index)

                    background: Rectangle {
                        radius: Tokens.radiusButton
                        color: navTab.active ? Theme.primaryFill
                             : navTab.hovered ? Theme.primaryHover
                             : "transparent"
                        border.width: navTab.visualFocus ? 2 : 0
                        border.color: Theme.focusRing
                    }

                    contentItem: Label {
                        text: navTab.modelData.label
                        color: navTab.active ? Theme.primary : Theme.muted
                        font.pixelSize: Tokens.textBase
                        font.weight: navTab.active ? Font.DemiBold : Font.Normal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            Rectangle {
                implicitWidth: rbBadge.implicitWidth + Tokens.s4
                implicitHeight: Tokens.glyphMd
                radius: Tokens.radiusChip
                color: Theme.surfaceDim
                border.width: 1
                border.color: Theme.outlineStrong
                Text {
                    id: rbBadge
                    anchors.centerIn: parent
                    text: App.controllers.activeGamepadFamily === "playstation"
                          || App.controllers.activeGamepadFamily === "steamDeck"
                          ? "R1" : (App.controllers.activeGamepadFamily === "nintendo" ? "R" : "RB")
                    font.family: Tokens.monoFamily
                    font.pixelSize: Tokens.textCaption
                    font.weight: Font.DemiBold
                    color: Theme.muted
                }
            }

            Item { Layout.fillWidth: true }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Tokens.pagePadding
        Layout.rightMargin: Tokens.pagePadding
        Layout.topMargin: Tokens.s5
        Layout.bottomMargin: Tokens.s2
        spacing: Tokens.s2

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            AbstractButton {
                id: backChevron
                visible: hdr.backVisible
                Layout.alignment: Qt.AlignTop
                implicitWidth: Math.max(Tokens.minTouch, Tokens.cardControlHeight)
                implicitHeight: Math.max(Tokens.minTouch, Tokens.cardControlHeight)
                hoverEnabled: true
                focusPolicy: Qt.StrongFocus

                Accessible.role: Accessible.Button
                Accessible.name: qsTranslate("AppShell", "Back")

                onClicked: hdr.backRequested()

                background: Rectangle {
                    visible: backChevron.visualFocus
                    radius: Tokens.radiusChip
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.primary

                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -Tokens.s1
                        radius: Tokens.radiusChip + Tokens.s1
                        color: "transparent"
                        border.width: 2
                        border.color: Theme.focusRing
                    }
                }
                contentItem: Text {
                    text: "‹"
                    font.family: Tokens.sansFamily
                    font.pixelSize: Tokens.textTitle
                    color: backChevron.hovered ? Theme.primary : Theme.muted
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }

            GridLayout {
                id: titleRow
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                readonly property bool stacked: hdr.compactHeader
                columns: (titleRow.stacked ? 1 : 2) + (addBinding.visible ? 1 : 0)
                columnSpacing: Tokens.s4
                rowSpacing: Tokens.s2

                Label {
                    id: titleLabel
                    text: hdr.headerTitle
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textTitle
                    font.bold: true
                    elide: Text.ElideRight
                    Layout.fillWidth: hdr.compactHeader || !headerPillsFlow.visible
                    Layout.minimumWidth: addBinding.visible ? implicitWidth : 0
                    Layout.maximumWidth: (!hdr.compactHeader && headerPillsFlow.visible)
                                         ? Math.max(160, Math.round(hdr.contentWidth * 0.45))
                                         : hdr.contentWidth
                    Layout.alignment: Qt.AlignVCenter
                }

                Kit.OutlineButton {
                    id: addBinding
                    readonly property string label: hdr.headerAddBinding
                    readonly property bool plusOnly: titleRow.width < titleLabel.implicitWidth
                        + titleRow.columnSpacing + labelMetrics.advanceWidth + leftPadding + rightPadding
                    visible: label.length > 0
                    Layout.row: 0
                    Layout.column: titleRow.stacked || !hdr.hasSessions ? 1 : 2
                    Layout.minimumWidth: Math.max(Tokens.minTouch, implicitWidth)
                    Layout.minimumHeight: Tokens.minTouch
                    size: Kit.DishButton.Small
                    text: addBinding.plusOnly ? "+" : addBinding.label
                    Accessible.name: addBinding.label
                    onClicked: hdr.openSetupWizardRequested()

                    TextMetrics { id: labelMetrics; font: addBinding.font; text: addBinding.label }
                    Kit.DishToolTip {
                        visible: addBinding.plusOnly && (addBinding.hovered || addBinding.visualFocus)
                        text: addBinding.label
                    }
                }

                Flow {
                    id: headerPillsFlow
                    Layout.row: titleRow.stacked ? 1 : 0
                    Layout.column: titleRow.stacked ? 0 : 1
                    Layout.columnSpan: titleRow.stacked && addBinding.visible ? 2 : 1
                    visible: hdr.hasSessions
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                    spacing: Tokens.s3

                    Kit.SessionDisclosure {
                        id: sessionDisclosure
                        visible: hdr.hasSessions
                        compactMode: hdr.sessionCompact
                        summary: hdr.sessionPillLabel
                        onClicked: {
                            sessionPopover.close();
                            hdr.toggleSessionCompactRequested();
                        }
                    }

                    AbstractButton {
                        id: sessionPill
                        visible: hdr.hasSessions && !hdr.sessionCompact
                        leftPadding: Tokens.s4; rightPadding: Tokens.s4
                        implicitWidth: pillRow.implicitWidth + sessionPill.leftPadding + sessionPill.rightPadding
                        implicitHeight: Math.max(Tokens.minTouch, pillRow.implicitHeight + Tokens.s3)
                        width: headerPillsFlow.width > 0
                               ? Math.min(sessionPill.implicitWidth, headerPillsFlow.width)
                               : sessionPill.implicitWidth
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus

                        Accessible.role: Accessible.Button
                        Accessible.name: hdr.sessionPillLabel

                        onVisibleChanged: if (!sessionPill.visible) sessionPopover.close()
                        onClicked: sessionPopover.opened ? sessionPopover.close() : sessionPopover.open()

                        background: Rectangle {
                            radius: Tokens.radiusPill
                            color: hdr.hasErrorSession ? Theme.errorFill
                                 : hdr.troubleSessionCount > 0 ? Theme.warningFill
                                 : Theme.sessionPillFill
                            border.width: sessionPill.visualFocus ? 2 : 1
                            border.color: sessionPill.visualFocus ? Theme.focusRing
                                        : Theme.highContrast ? Theme.outlineStrong : Theme.outline
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                        }

                        contentItem: RowLayout {
                            id: pillRow
                            spacing: Tokens.s3

                            Kit.StatusMark {
                                Layout.alignment: Qt.AlignVCenter
                                token: hdr.hasErrorSession ? "error"
                                     : hdr.troubleSessionCount > 0 ? "warning" : "success"
                            }
                            Label {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: hdr.sessionPillLabel
                                font.pixelSize: Tokens.textDetail
                                font.weight: Font.DemiBold
                                color: hdr.hasErrorSession ? Theme.error
                                     : hdr.troubleSessionCount > 0 ? Theme.warning : Theme.sessionPillText
                                elide: Text.ElideRight
                            }
                            Label {
                                text: "▾"
                                font.family: Tokens.sansFamily
                                font.pixelSize: Tokens.textDetail
                                color: hdr.hasErrorSession ? Theme.error
                                     : hdr.troubleSessionCount > 0 ? Theme.warning : Theme.sessionPillText
                                Accessible.ignored: true
                            }
                        }

                        SessionPopover {
                            id: sessionPopover
                            y: sessionPill.height + Tokens.s2
                            x: 0
                            onOpenPc: function (connectionId, label) { hdr.openPcRequested(connectionId, label); }
                            onOpenPowerSettings: hdr.openPowerSettingsRequested()
                        }
                    }

                    AbstractButton {
                        id: micChip
                        readonly property bool live: App.controllers.micIndicator === "live"
                        visible: hdr.hasSessions && App.controllers.micIndicator !== "hidden"
                        leftPadding: Tokens.s4; rightPadding: Tokens.s4
                        implicitWidth: hdr.sessionCompact ? Tokens.minTouch
                                       : micChipText.implicitWidth + micChip.leftPadding + micChip.rightPadding
                        implicitHeight: Math.max(Tokens.minTouch, micChipText.implicitHeight + Tokens.s3)
                        width: headerPillsFlow.width > 0
                               ? Math.min(micChip.implicitWidth, headerPillsFlow.width)
                               : micChip.implicitWidth
                        hoverEnabled: true
                        focusPolicy: Qt.StrongFocus

                        Accessible.role: Accessible.Button
                        Accessible.name: micChip.live
                                         ? qsTranslate("AppShell", "Microphone is live. Click to mute it.")
                                         : qsTranslate("AppShell", "Microphone muted. Click to unmute it.")
                        Accessible.checked: micChip.live
                        onClicked: App.controllers.toggleAllMics()

                        background: Rectangle {
                            radius: Tokens.radiusPill
                            color: micChip.live ? Theme.errorFill : Theme.surfaceDim
                            border.width: micChip.visualFocus ? 2 : 1
                            border.color: micChip.visualFocus ? Theme.focusRing : Theme.outline
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                        }
                        contentItem: Item {
                            Text {
                                id: micChipText
                                anchors.fill: parent
                                visible: !hdr.sessionCompact
                                text: micChip.live ? qsTranslate("AppShell", "Mic live")
                                                   : qsTranslate("AppShell", "Mic muted")
                                font.family: Tokens.monoFamily
                                font.pixelSize: Tokens.textCaption
                                font.letterSpacing: Tokens.sectionLetterSpacing
                                font.capitalization: Font.AllUppercase
                                color: micChip.live ? Theme.micChipLive : Theme.mutedStrong
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                            Kit.BrandGlyph {
                                visible: hdr.sessionCompact
                                anchors.centerIn: parent
                                width: Tokens.glyphSm; height: Tokens.glyphSm
                                glyph: "cap-mic"
                                tintColor: micChip.live ? Theme.micChipLive : Theme.mutedStrong
                            }
                            Kit.DishToolTip {
                                visible: hdr.sessionCompact && (micChip.hovered || micChip.visualFocus)
                                text: micChip.Accessible.name
                            }
                        }
                    }
                }
            }

            UpdatePill {
                id: updatePill
                Layout.preferredWidth: Tokens.minTouch
                Layout.preferredHeight: Tokens.minTouch
                Layout.alignment: Qt.AlignTop
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: hdr.headerSub.length > 0 || hdr.headerProgress.length > 0
            spacing: Tokens.s4

            Label {
                id: progressLabel
                visible: hdr.headerProgress.length > 0
                text: hdr.headerProgress
                Accessible.ignored: true
                color: Theme.muted
                font.pixelSize: Tokens.textDetail
                wrapMode: Text.WordWrap
                Layout.maximumWidth: Math.max(0, titleRow.width - Tokens.glyphXl - Tokens.s4)
            }
            Kit.DishProgressBar {
                visible: progressLabel.visible
                Layout.fillWidth: true
                Layout.minimumWidth: Tokens.glyphXl
                Layout.maximumWidth: Tokens.cardWidth
                Accessible.role: Accessible.ProgressBar
                Accessible.name: hdr.headerProgress
            }

            Kit.StatusMark {
                token: hdr.headerDot
                visible: hdr.headerDot.length > 0 && hdr.headerSub.length > 0
            }
            Label {
                visible: hdr.headerSub.length > 0
                Layout.minimumWidth: 0
                text: hdr.headerSub
                color: Theme.muted
                font.pixelSize: Tokens.textSummary
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
    }
}
