// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

ColumnLayout {
    id: scrSec

    required property string connectionId
    required property var detail
    required property var screenSection
    required property bool isMoonlight
    required property bool compactRows
    required property bool hasPcStreamOverrides
    required property var shellApi

    signal closeAppRequested(string appId, string appName, bool isCurrent)
    signal forceCloseAppRequested(string appId, string appName)

    visible: !scrSec.isMoonlight && scrSec.screenSection.visible === true
    spacing: Tokens.s4

    function hostPipelineSummary() {
        const parts = [];
        const disp = String(scrSec.screenSection.hostPipelineDisplay || "");
        if (disp === "virtualDisplay") parts.push(qsTranslate("PcDetailPage", "Virtual display"));
        else if (disp === "physicalMonitor") parts.push(qsTranslate("PcDetailPage", "Physical monitor"));
        const hdr = String(scrSec.screenSection.hostPipelineHdr || "");
        if (hdr === "hdr10") parts.push(qsTranslate("PcDetailPage", "HDR10"));
        else if (hdr === "sdr") parts.push(qsTranslate("PcDetailPage", "SDR"));
        const snd = String(scrSec.screenSection.hostPipelineSound || "");
        if (snd === "virtualSound") parts.push(qsTranslate("PcDetailPage", "Virtual sound"));
        else if (snd === "sharedSpeakers") parts.push(qsTranslate("PcDetailPage", "Shared speakers"));
        return parts.join(" · ");
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Tokens.s3
        Kit.SectionHeader {
            glyph: "tv"
            label: qsTranslate("PcDetailPage", "Screen and sound")
            Layout.fillWidth: true
        }
        Kit.CapabilityChip {
            visible: scrSec.hasPcStreamOverrides
            text: qsTranslate("PcDetailPage", "Custom")
            tone: Kit.CapabilityChip.Ok
        }
        Kit.OutlineButton {
            size: Kit.DishButton.Small
            text: qsTranslate("PcDetailPage", "Stream quality")
            onClicked: if (scrSec.shellApi) scrSec.shellApi.openPcStreamSettings(scrSec.connectionId, scrSec.detail.label)
        }
        Kit.OutlineButton {
            size: Kit.DishButton.Small
            text: qsTranslate("PcDetailPage", "All apps")
            onClicked: if (scrSec.shellApi) scrSec.shellApi.openAppLibrary(scrSec.connectionId, scrSec.detail.label, false)
        }
    }

    Kit.Card {
        Layout.fillWidth: true
        contentItem: ColumnLayout {
            spacing: Tokens.s4

            // 1. Screen permission / status row
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Tokens.s1

                GridLayout {
                    Layout.fillWidth: true
                    columns: scrSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4
                    rowSpacing: Tokens.s1

                    Label {
                        Layout.fillWidth: true
                        text: qsTranslate("PcDetailPage", "Screen")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textBase
                    }
                    Label {
                        Layout.fillWidth: scrSec.compactRows
                        text: String(scrSec.screenSection.screenWord || "")
                        color: Theme.muted
                        font.pixelSize: Tokens.textDetail
                    }
                }

                Label {
                    visible: String(scrSec.screenSection.screenHint || "").length > 0
                    Layout.fillWidth: true
                    text: String(scrSec.screenSection.screenHint || "")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                RowLayout {
                    visible: String(scrSec.screenSection.statusText || "").length > 0
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    Kit.StatusDot { token: String(scrSec.screenSection.statusTone || "muted") }
                    Label {
                        Layout.fillWidth: true
                        text: String(scrSec.screenSection.statusText || "")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textDetail
                    }
                }
            }

            // 2. Apps list
            ColumnLayout {
                visible: (scrSec.screenSection.apps || []).length > 0
                Layout.fillWidth: true
                spacing: Tokens.s2

                Label {
                    text: qsTranslate("PcDetailPage", "Apps")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    font.weight: Font.DemiBold
                }

                Repeater {
                    model: scrSec.screenSection.apps || []
                    delegate: Rectangle {
                        id: screenAppRow
                        required property var modelData
                        readonly property bool isSelected: Boolean(screenAppRow.modelData.selected)
                        Layout.fillWidth: true
                        implicitHeight: Math.max(Tokens.minTouch, appRowLayout.implicitHeight + Tokens.s3)
                        radius: Tokens.radiusButton
                        color: screenAppRow.isSelected ? Theme.primaryFill : Theme.surfaceDim

                        Rectangle {
                            visible: screenAppRow.isSelected
                            width: 3; height: 16; radius: Tokens.radiusBar
                            color: Theme.primary
                            anchors.left: parent.left; anchors.leftMargin: Tokens.s1
                            anchors.verticalCenter: parent.verticalCenter
                        }

                        RowLayout {
                            id: appRowLayout
                            anchors.fill: parent
                            anchors.leftMargin: Tokens.s4; anchors.rightMargin: Tokens.s3
                            spacing: Tokens.s3

                            Kit.BrandGlyph {
                                Layout.preferredWidth: Tokens.glyphSm; Layout.preferredHeight: Tokens.glyphSm
                                glyph: String(screenAppRow.modelData.glyph || "app")
                                tintColor: screenAppRow.isSelected ? Theme.onPrimaryFill : Theme.glyph
                            }

                            ColumnLayout {
                                Layout.fillWidth: true; Layout.minimumWidth: 0; spacing: Tokens.s0

                                Label {
                                    Layout.fillWidth: true
                                    text: String(screenAppRow.modelData.name || "")
                                    color: screenAppRow.isSelected ? Theme.onPrimaryFill : Theme.onSurface
                                    font.pixelSize: Tokens.textBase
                                    font.weight: screenAppRow.isSelected ? Font.DemiBold : Font.Normal
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: Boolean(screenAppRow.modelData.stillRunning)
                                             || Boolean(screenAppRow.modelData.closing)
                                             || Boolean(screenAppRow.modelData.running)
                                    text: Boolean(screenAppRow.modelData.stillRunning)
                                          ? qsTranslate("PcDetailPage", "%1 is still running.")
                                                .arg(String(screenAppRow.modelData.name || ""))
                                          : (Boolean(screenAppRow.modelData.closing)
                                             ? qsTranslate("PcDetailPage", "Closing…")
                                             : qsTranslate("PcDetailPage", "Running"))
                                    color: screenAppRow.isSelected ? Theme.onPrimaryFill
                                           : (Boolean(screenAppRow.modelData.stillRunning)
                                              ? Theme.warning : Theme.success)
                                    font.pixelSize: Tokens.textDetail
                                }
                            }

                            Kit.DishButton {
                                visible: Boolean(screenAppRow.modelData.canForceClose)
                                variant: Kit.DishButton.Destructive
                                size: Kit.DishButton.Small
                                text: qsTranslate("PcDetailPage", "Force close")
                                onClicked: scrSec.forceCloseAppRequested(
                                    String(screenAppRow.modelData.appId || ""),
                                    String(screenAppRow.modelData.name || ""))
                            }

                            Kit.OutlineButton {
                                visible: Boolean(screenAppRow.modelData.canClose)
                                         && !Boolean(screenAppRow.modelData.canForceClose)
                                size: Kit.DishButton.Small
                                text: qsTranslate("PcDetailPage", "Close")
                                onClicked: scrSec.closeAppRequested(
                                    String(screenAppRow.modelData.appId || ""),
                                    String(screenAppRow.modelData.name || ""),
                                    screenAppRow.isSelected)
                            }

                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                text: {
                                    const cta = String(scrSec.screenSection.primaryCta || "play");
                                    if (cta === "returnToStream") return qsTranslate("PcDetailPage", "Return to stream");
                                    if (cta === "joinStream") return qsTranslate("PcDetailPage", "Join stream");
                                    return qsTranslate("PcDetailPage", "Play");
                                }
                                enabled: scrSec.screenSection.tilesEnabled === true
                                onClicked: {
                                    const aid = String(screenAppRow.modelData.appId || "");
                                    if (App.play.supportsMultiStream(scrSec.connectionId)
                                        && Boolean(scrSec.screenSection.hasOtherViewer)
                                        && scrSec.shellApi) {
                                        scrSec.shellApi.openMultiStreamJoin(
                                            scrSec.connectionId, scrSec.detail.label, aid);
                                    } else {
                                        App.play.playScreenApp(scrSec.connectionId, aid);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // 3. Show on selector
            ColumnLayout {
                visible: scrSec.screenSection.allowed === true
                Layout.fillWidth: true
                spacing: Tokens.s2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s3

                    Label {
                        Layout.fillWidth: true
                        text: qsTranslate("PcDetailPage", "Show on")
                        color: Theme.muted; font.pixelSize: Tokens.textDetail; font.weight: Font.DemiBold
                    }

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("PcDetailPage", "Choose TV…")
                        onClicked: {
                            if (scrSec.shellApi) {
                                scrSec.shellApi.openPlayDestinationSheet(
                                    scrSec.connectionId, scrSec.detail.label,
                                    String(scrSec.screenSection.currentShowOn || "this_device"), true);
                            }
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    Kit.DishButton {
                        size: Kit.DishButton.Small
                        variant: String(scrSec.screenSection.currentShowOn || "none") === "none"
                                 ? Kit.DishButton.Primary : Kit.DishButton.Outline
                        text: qsTranslate("PcDetailPage", "Off")
                        onClicked: App.play.stopScreen(scrSec.connectionId)
                    }

                    Kit.DishButton {
                        size: Kit.DishButton.Small
                        variant: String(scrSec.screenSection.currentShowOn || "") === "self"
                                 ? Kit.DishButton.Primary : Kit.DishButton.Outline
                        text: qsTranslate("PcDetailPage", "This PC")
                        onClicked: {
                            const ms = scrSec.screenSection.multiStream || {};
                            if (scrSec.screenSection.supportsMultiStream === true
                                && Boolean(ms.hasOtherViewer) && scrSec.shellApi
                                && typeof scrSec.shellApi.openMultiStreamJoin === "function") {
                                scrSec.shellApi.openMultiStreamJoin(
                                    scrSec.connectionId, String(scrSec.detail.label || ""), "");
                            } else {
                                App.play.showScreenHere(scrSec.connectionId);
                            }
                        }
                    }

                    Repeater {
                        model: scrSec.screenSection.targets || []
                        delegate: Kit.DishButton {
                            id: tvBtn
                            required property var modelData
                            size: Kit.DishButton.Small
                            variant: String(scrSec.screenSection.currentShowOn || "")
                                     === String(tvBtn.modelData.id || "")
                                     ? Kit.DishButton.Primary : Kit.DishButton.Outline
                            text: String(tvBtn.modelData.name || "")
                            onClicked: App.play.showScreenOn(scrSec.connectionId, String(tvBtn.modelData.id || ""))
                        }
                    }

                    Label {
                        visible: String(scrSec.screenSection.currentShowOn || "") === "other"
                        text: qsTranslate("PcDetailPage", "On another device")
                        color: Theme.onSurface; font.pixelSize: Tokens.textDetail
                        verticalAlignment: Text.AlignVCenter
                    }

                    Label {
                        visible: scrSec.screenSection.scanningTargets !== true
                                 && (scrSec.screenSection.targets || []).length === 0
                        text: qsTranslate("PcDetailPage", "No TVs found")
                        color: Theme.muted; font.pixelSize: Tokens.textDetail
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            // 4. Sound route selector
            ColumnLayout {
                visible: scrSec.screenSection.allowed === true
                Layout.fillWidth: true
                spacing: Tokens.s2

                Label {
                    text: qsTranslate("PcDetailPage", "Sound")
                    color: Theme.muted; font.pixelSize: Tokens.textDetail; font.weight: Font.DemiBold
                }

                Label {
                    visible: scrSec.screenSection.soundSupported !== true
                    Layout.fillWidth: true
                    text: qsTranslate("PcDetailPage",
                                      "Sound not supported · Open Settings in Satellite on the PC to see why.")
                    color: Theme.muted; font.pixelSize: Tokens.textDetail; wrapMode: Text.WordWrap
                }

                Flow {
                    visible: scrSec.screenSection.soundSupported === true
                    Layout.fillWidth: true
                    spacing: Tokens.s2

                    Kit.DishButton {
                        size: Kit.DishButton.Small
                        variant: String(scrSec.screenSection.currentSound || "picture") === "picture"
                                 ? Kit.DishButton.Primary : Kit.DishButton.Outline
                        text: qsTranslate("PcDetailPage", "With the screen")
                        onClicked: App.play.setScreenSoundRoute(scrSec.connectionId, "picture")
                    }

                    Kit.DishButton {
                        visible: scrSec.screenSection.offerSoundHere === true
                        size: Kit.DishButton.Small
                        variant: String(scrSec.screenSection.currentSound || "") === "self"
                                 ? Kit.DishButton.Primary : Kit.DishButton.Outline
                        text: qsTranslate("PcDetailPage", "This PC")
                        onClicked: App.play.setScreenSoundRoute(scrSec.connectionId, "self")
                    }

                    Kit.DishButton {
                        visible: scrSec.screenSection.offerSoundOff === true
                        size: Kit.DishButton.Small
                        variant: String(scrSec.screenSection.currentSound || "") === "none"
                                 ? Kit.DishButton.Primary : Kit.DishButton.Outline
                        text: qsTranslate("PcDetailPage", "Off")
                        onClicked: App.play.setScreenSoundRoute(scrSec.connectionId, "none")
                    }

                    Label {
                        visible: String(scrSec.screenSection.currentSound || "") === "other"
                        text: qsTranslate("PcDetailPage", "On another device")
                        color: Theme.onSurface; font.pixelSize: Tokens.textDetail
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            // 5. Host pipeline
            ColumnLayout {
                visible: scrSec.screenSection.allowed === true
                         && scrSec.screenSection.hostPipelineVisible === true
                         && scrSec.hostPipelineSummary().length > 0
                Layout.fillWidth: true
                spacing: Tokens.s1

                GridLayout {
                    Layout.fillWidth: true
                    columns: scrSec.compactRows ? 1 : 2
                    columnSpacing: Tokens.s4; rowSpacing: Tokens.s1

                    Label {
                        Layout.fillWidth: true
                        text: qsTranslate("PcDetailPage", "Host pipeline")
                        color: Theme.onSurface; font.pixelSize: Tokens.textBase
                    }
                    Label {
                        Layout.fillWidth: scrSec.compactRows
                        text: scrSec.hostPipelineSummary()
                        color: Theme.muted; font.pixelSize: Tokens.textDetail; wrapMode: Text.WordWrap
                    }
                }

                Label {
                    visible: scrSec.screenSection.hostPipelineSoftwareEncoder === true
                    Layout.fillWidth: true
                    text: qsTranslate("PcDetailPage", "Using software encoding on the PC.")
                    color: Theme.muted; font.pixelSize: Tokens.textDetail; wrapMode: Text.WordWrap
                }
            }

            // 6. Picture stats while showing locally
            GridLayout {
                visible: scrSec.screenSection.showingHere === true
                         && String(scrSec.screenSection.pictureStats || "").length > 0
                Layout.fillWidth: true
                columns: scrSec.compactRows ? 1 : 2
                columnSpacing: Tokens.s4; rowSpacing: Tokens.s1

                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("PcDetailPage", "Picture")
                    color: Theme.onSurface; font.pixelSize: Tokens.textBase
                }
                Label {
                    Layout.fillWidth: scrSec.compactRows
                    text: String(scrSec.screenSection.pictureStats || "")
                    color: Theme.muted; font: Tokens.monoTabularFont
                }
            }
        }
    }
}
