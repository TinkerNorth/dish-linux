// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

ColumnLayout {
    id: destRoot

    required property var detail
    required property string slotName
    required property string headerDot
    required property string controllerSub
    required property int liveGamepadHz
    required property int liveMotionHz
    required property bool seeded
    required property string initialPath
    required property BindingDraft draft
    required property string displacedName
    required property int selectedHostCapacity
    required property var shellApi

    readonly property bool sessionCanAdvance: sessionSection.canAdvance

    signal openPcRequested()
    signal openControllerSettingsRequested()
    signal revertPathRequested()
    signal manageConnectionsRequested()
    signal customConnectionRequested()
    signal satelliteChosen(string connectionId, string label)
    signal moonlightChosen(string uuid, string hostLabel)

    function refreshSession() { sessionSection.refresh(); }
    function activateSession() { sessionSection.activated(); }

    function batteryText(level, status) {
        if (status === 4)
            return qsTranslate("EditBindingPage", "Battery: wired");
        if (status === 3)
            return qsTranslate("EditBindingPage", "Battery: full");
        if (status === 2)
            return qsTranslate("EditBindingPage", "Battery: %1%, charging").arg(level);
        return qsTranslate("EditBindingPage", "Battery: %1%").arg(level);
    }

    LinkVocabulary { id: linkWords }
    Kit.LiveStat { id: rateFormatter; visible: false }

    spacing: Tokens.sectionGap

    // ── Controller identity header + Controller settings link ────────────────
    Kit.Card {
        Layout.fillWidth: true
        contentItem: ColumnLayout {
            spacing: Tokens.s4

            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s4

                Kit.BrandGlyph {
                    Layout.preferredWidth: Tokens.glyphLg
                    Layout.preferredHeight: Tokens.glyphLg
                    glyph: "pad"
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: Tokens.s1

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s3

                        Kit.StatusDot { token: destRoot.headerDot }

                        Label {
                            Layout.fillWidth: true
                            text: destRoot.detail.name || destRoot.slotName
                                  || qsTranslate("EditBindingPage", "Controller")
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textBase
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: destRoot.detail.bound === true
                              ? qsTranslate("EditBindingPage", "%1 · Sending to %2")
                                    .arg(destRoot.controllerSub)
                                    .arg(destRoot.detail.boundLabel || "")
                              : destRoot.controllerSub
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                        wrapMode: Text.WordWrap
                    }
                }

                Kit.OutlineButton {
                    visible: destRoot.detail.bound === true
                             && (destRoot.detail.boundConnectionId || "").length > 0
                    size: Kit.DishButton.Small
                    text: qsTranslate("EditBindingPage", "Open PC")
                    onClicked: destRoot.openPcRequested()
                }

                Kit.OutlineButton {
                    size: Kit.DishButton.Small
                    text: qsTranslate("EditBindingPage", "Controller settings ›")
                    onClicked: destRoot.openControllerSettingsRequested()
                }
            }

            Flow {
                visible: destRoot.liveGamepadHz > 0 || destRoot.liveMotionHz > 0
                         || (destRoot.detail.batteryLevel !== undefined
                             && destRoot.detail.batteryLevel !== 255)
                Layout.fillWidth: true
                spacing: Tokens.s5

                Kit.LiveStat {
                    visible: destRoot.liveGamepadHz > 0
                    text: rateFormatter.rateText(destRoot.liveGamepadHz,
                                                 destRoot.detail.usbDirect === true)
                }
                Kit.LiveStat {
                    visible: destRoot.liveMotionHz > 0
                    text: qsTranslate("EditBindingPage", "motion %1")
                          .arg(rateFormatter.rateText(destRoot.liveMotionHz, true))
                }
                Kit.LiveStat {
                    visible: destRoot.detail.batteryLevel !== undefined
                             && destRoot.detail.batteryLevel !== 255
                    text: destRoot.batteryText(destRoot.detail.batteryLevel || 0,
                                               destRoot.detail.batteryStatus || 0)
                }
            }
        }
    }

    // Calm notice when an inline quick-fix queued a USB path switch in this draft
    Kit.Callout {
        Layout.fillWidth: true
        visible: destRoot.seeded && destRoot.draft.desiredPath !== destRoot.initialPath
        tone: Kit.Callout.Info
        text: destRoot.draft.desiredPath === "direct"
              ? qsTranslate("EditBindingPage", "Switching USB access mode to Direct when you apply.")
              : qsTranslate("EditBindingPage", "Switching USB access mode to Standard when you apply.")

        Kit.OutlineButton {
            size: Kit.DishButton.Small
            text: qsTranslate("EditBindingPage", "Revert")
            onClicked: destRoot.revertPathRequested()
        }
    }

    // ── 1. Destination PC ────────────────────────────────────────────────────
    ColumnLayout {
        visible: destRoot.detail.bindable === true
        Layout.fillWidth: true
        spacing: Tokens.s4

        RowLayout {
            Layout.fillWidth: true
            spacing: Tokens.s4

            Kit.SectionHeader {
                glyph: "satellite"
                label: qsTranslate("EditBindingPage", "Destination")
                Layout.fillWidth: true
            }

            Kit.OutlineButton {
                size: Kit.DishButton.Small
                text: qsTranslate("EditBindingPage", "Manage connections")
                onClicked: destRoot.manageConnectionsRequested()
            }
        }

        Kit.Callout {
            Layout.fillWidth: true
            visible: App.connections.connectionCount === 0 && App.connections.moonlightHosts.length === 0
            tone: Kit.Callout.Info
            text: qsTranslate("EditBindingPage",
                              "No PCs saved yet. Add a Satellite or Moonlight PC to start binding.")

            Kit.OutlineButton {
                size: Kit.DishButton.Small
                text: qsTranslate("EditBindingPage", "Custom connection")
                onClicked: destRoot.customConnectionRequested()
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Tokens.s3

            Repeater {
                model: App.connections.connectionModel
                delegate: Kit.OptionCard {
                    id: satOpt
                    required property string connectionId
                    required property string label
                    required property string ip
                    required property bool liveLink
                    required property string dotColor
                    required property string chip
                    required property string latencyText
                    required property int maxControllers
                    required property int yourSlots
                    required property int otherSlots

                    Layout.fillWidth: true
                    dotToken: satOpt.dotColor
                    selected: destRoot.draft.hostId === satOpt.connectionId
                    title: satOpt.label
                    badgeText: satOpt.chip === "driverUnavailable" ? linkWords.chipText(satOpt.chip)
                               : satOpt.liveLink ? qsTranslate("EditBindingPage", "Online")
                                                 : qsTranslate("EditBindingPage", "Offline")
                    badgeTone: satOpt.liveLink && satOpt.chip !== "driverUnavailable"
                               ? Kit.CapabilityChip.Present : Kit.CapabilityChip.Warn
                    body: {
                        const cap = Math.max(1, satOpt.maxControllers);
                        const used = satOpt.yourSlots + satOpt.otherSlots;
                        const linkDetail = satOpt.latencyText.length > 0
                                           ? satOpt.ip + " · " + satOpt.latencyText
                                           : satOpt.ip;
                        return qsTranslate("EditBindingPage", "Satellite · %1 · %2 of %3 slots")
                               .arg(linkDetail).arg(used).arg(cap);
                    }
                    onClicked: destRoot.satelliteChosen(satOpt.connectionId, satOpt.label)
                }
            }

            Repeater {
                model: App.connections.moonlightHosts
                delegate: Kit.OptionCard {
                    id: moonOpt
                    required property var modelData
                    readonly property string hostLabel:
                        moonOpt.modelData.name && moonOpt.modelData.name.length > 0
                        ? moonOpt.modelData.name : (moonOpt.modelData.address || "")
                    readonly property bool hostReady:
                        moonOpt.modelData.paired === true && moonOpt.modelData.discovered === true

                    Layout.fillWidth: true
                    dotToken: moonOpt.modelData.link === "live" ? "success"
                            : moonOpt.hostReady ? "warning"
                            : "muted"
                    selected: destRoot.draft.hostId === moonOpt.modelData.uuid
                    title: moonOpt.hostLabel
                    badgeText: moonOpt.modelData.paired === true
                               ? (moonOpt.modelData.discovered === true
                                  ? qsTranslate("EditBindingPage", "Ready")
                                  : qsTranslate("EditBindingPage", "Offline"))
                               : qsTranslate("EditBindingPage", "Pair needed")
                    badgeTone: moonOpt.hostReady ? Kit.CapabilityChip.Present
                                                 : Kit.CapabilityChip.Warn
                    body: qsTranslate("EditBindingPage", "Moonlight · %1 · %2 of 4 slots")
                          .arg(moonOpt.modelData.address || "")
                          .arg(App.setup.hostBoundSlotCount(moonOpt.modelData.uuid))
                    onClicked: destRoot.moonlightChosen(moonOpt.modelData.uuid, moonOpt.hostLabel)
                }
            }
        }

        Kit.Callout {
            Layout.fillWidth: true
            visible: destRoot.displacedName.length > 0
            tone: Kit.Callout.Warning
            text: qsTranslate("EditBindingPage",
                              "%1 is at capacity (%2 slots). Applying will unbind %3.")
                  .arg(destRoot.draft.hostName)
                  .arg(destRoot.selectedHostCapacity)
                  .arg(destRoot.displacedName)
        }

        // Inline Moonlight app picker & session controls
        WizardSessionPage {
            id: sessionSection
            visible: destRoot.draft.hostIsMoonlight && destRoot.draft.hasDestination
            draft: destRoot.draft
            shellApi: destRoot.shellApi
            Layout.fillWidth: true
        }
    }
}
