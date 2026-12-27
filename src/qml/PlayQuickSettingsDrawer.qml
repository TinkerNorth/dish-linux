// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// PlayQuickSettingsDrawer — D-101 trailing 340 px Stream Quick Settings drawer.
// Everything starts on Auto; exposes only the 6 controls that matter mid-stream:
// Resolution & refresh, Bitrate limit, HDR, Frame pacing, Codec, and Sound format.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import Dish.Kit.Face as Face

FocusScope {
    id: drawer

    property bool drawerOpen: false

    readonly property var settings: App.streamQuickSettings
    readonly property bool isAuto: Boolean(drawer.settings.isAuto)

    signal closed()

    function open() {
        drawer.drawerOpen = true;
        closeBtn.forceActiveFocus(Qt.TabFocusReason);
    }

    function close() {
        if (!drawer.drawerOpen)
            return;
        drawer.drawerOpen = false;
        drawer.closed();
    }

    function updateSetting(patch) {
        App.setStreamQuickSettings(patch);
    }

    readonly property var resolutionOptions: [
        { label: qsTr("Auto"),       w: 0,    h: 0,    fps: 0 },
        { label: qsTr("1280×800 90"), w: 1280, h: 800,  fps: 90 },
        { label: qsTr("1080p 60"),   w: 1920, h: 1080, fps: 60 },
        { label: qsTr("1080p 120"),  w: 1920, h: 1080, fps: 120 },
        { label: qsTr("1440p 60"),   w: 2560, h: 1440, fps: 60 },
        { label: qsTr("1440p 120"),  w: 2560, h: 1440, fps: 120 },
        { label: qsTr("4K 60"),      w: 3840, h: 2160, fps: 60 },
        { label: qsTr("4K 120"),     w: 3840, h: 2160, fps: 120 }
    ]

    readonly property var bitrateOptions: [
        { label: qsTr("Auto"),     kbps: 0 },
        { label: qsTr("20 Mbps"),  kbps: 20000 },
        { label: qsTr("50 Mbps"),  kbps: 50000 },
        { label: qsTr("100 Mbps"), kbps: 100000 },
        { label: qsTr("150 Mbps"), kbps: 150000 },
        { label: qsTr("250 Mbps"), kbps: 250000 }
    ]

    readonly property var hdrOptions: [
        { label: qsTr("Auto"), value: "auto" },
        { label: qsTr("Off"),  value: "off" }
    ]

    readonly property var pacingOptions: [
        { label: qsTr("Lowest latency"), value: "lowestLatency" },
        { label: qsTr("Balanced"),       value: "balanced" },
        { label: qsTr("Smooth"),         value: "smooth" }
    ]

    readonly property var codecOptions: [
        { label: qsTr("Auto"),     value: "auto" },
        { label: qsTr("AV1"),      value: "av1" },
        { label: qsTr("HEVC"),     value: "hevc" },
        { label: qsTr("H.264"),    value: "h264" },
        { label: qsTr("PyroWave"), value: "pyrowave" }
    ]

    readonly property var soundFormatOptions: [
        { label: qsTr("Auto"),   ch: 0 },
        { label: qsTr("Stereo"), ch: 2 },
        { label: qsTr("5.1"),    ch: 6 },
        { label: qsTr("7.1"),    ch: 8 }
    ]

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

    // Scrim click closes drawer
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
        implicitHeight: Math.max(Tokens.minTouch - Tokens.s2,
                                 pillText.implicitHeight + pill.topPadding + pill.bottomPadding)
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus

        Accessible.role: Accessible.Button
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
            color: pill.activeState ? Theme.playPillPrimary : Theme.playPillText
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
        width: Math.min(Tokens.handheldDrawerWidth, Math.max(Tokens.cardMinWidth, parent.width - Tokens.s8))
        color: Theme.playPillSurface
        border.width: 1
        border.color: Theme.playPillBorder

        // Eat clicks inside panel
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Tokens.s6
            spacing: Tokens.s5

            // Header
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s1

                    Text {
                        text: qsTr("Stream quality")
                        font.pixelSize: Tokens.textHeading
                        font.weight: Font.DemiBold
                        color: Theme.playPillText
                    }
                    Text {
                        text: drawer.isAuto
                              ? qsTr("Automatic · tuned for your display and network")
                              : qsTr("Custom overrides active")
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
                contentHeight: controlsCol.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: controlsCol
                    width: parent.width
                    spacing: Tokens.s5

                    // 1. Resolution & refresh
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Text {
                            text: qsTr("Resolution & refresh")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.resolutionOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: Number(drawer.settings.maxWidth || 0) === modelData.w
                                                 && Number(drawer.settings.maxHeight || 0) === modelData.h
                                                 && Number(drawer.settings.maxFps || 0) === modelData.fps
                                    onClicked: drawer.updateSetting({
                                        maxWidth: modelData.w,
                                        maxHeight: modelData.h,
                                        maxFps: modelData.fps
                                    })
                                }
                            }
                        }
                    }

                    // 2. Bitrate limit
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Text {
                            text: qsTr("Bitrate limit")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.bitrateOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: Number(drawer.settings.maxBitrateKbps || 0) === modelData.kbps
                                    onClicked: drawer.updateSetting({ maxBitrateKbps: modelData.kbps })
                                }
                            }
                        }
                    }

                    // 3. HDR
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Text {
                            text: qsTr("HDR")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.hdrOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: String(drawer.settings.hdr || "auto") === modelData.value
                                    onClicked: drawer.updateSetting({ hdr: modelData.value })
                                }
                            }
                        }
                    }

                    // 4. Frame pacing
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Text {
                            text: qsTr("Frame pacing")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.pacingOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: String(drawer.settings.pacing || "lowestLatency") === modelData.value
                                    onClicked: drawer.updateSetting({ pacing: modelData.value })
                                }
                            }
                        }
                    }

                    // 5. Codec
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Text {
                            text: qsTr("Codec")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.codecOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: String(drawer.settings.codec || "auto") === modelData.value
                                    onClicked: drawer.updateSetting({ codec: modelData.value })
                                }
                            }
                        }
                    }

                    // 6. Sound format
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Text {
                            text: qsTr("Sound format")
                            font.pixelSize: Tokens.textDetail
                            font.weight: Font.DemiBold
                            color: Theme.playPillText
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s2
                            Repeater {
                                model: drawer.soundFormatOptions
                                delegate: PillChoice {
                                    required property var modelData
                                    text: modelData.label
                                    activeState: Number(drawer.settings.audioChannels || 0) === modelData.ch
                                    onClicked: drawer.updateSetting({ audioChannels: modelData.ch })
                                }
                            }
                        }
                    }
                }
            }

            // Footer: Reset to Auto + Done
            RowLayout {
                Layout.fillWidth: true
                spacing: Tokens.s3

                PillChoice {
                    objectName: "playQuickSettingsResetButton"
                    text: qsTr("Reset to Auto")
                    enabled: !drawer.isAuto
                    onClicked: App.resetStreamQuickSettings()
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
