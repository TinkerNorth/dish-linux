// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pushed CrashReportPage (D-79): replaces the inline crash card in SettingsPage
// with a dedicated inspection view offering Copy (with inline confirmation),
// Report on GitHub, and Dismiss (delete crash log + pop).

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../kit" as Kit
import Dish.Chrome

Kit.Page {
    id: page
    title: qsTr("Last crash report")

    readonly property string headerTitle: qsTr("Last crash report")
    readonly property string headerSub: qsTr("Redacted local crash details")
    readonly property var shellView: StackView.view

    property bool copiedNotice: false
    property string reportBody: App.settings.crashReportText()

    Timer {
        id: copiedTimer
        interval: Tokens.durToast
        repeat: false
        onTriggered: page.copiedNotice = false
    }

    ColumnLayout {
        width: Math.min(parent ? parent.width : 0, Tokens.contentMaxReading)
        spacing: Tokens.sectionGap

        Kit.Callout {
            Layout.fillWidth: true
            tone: Kit.Callout.Info
            text: qsTr("Dish closed unexpectedly on an earlier run. Your home folder, network addresses, and key-like tokens have been redacted from the text below before anything leaves this machine.")
        }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.Eyebrow {
                        mutedTone: true
                        text: qsTr("Redacted report")
                    }
                    Item { Layout.fillWidth: true }
                    Label {
                        visible: page.copiedNotice
                        text: qsTr("Copied to clipboard")
                        color: Theme.success
                        font.pixelSize: Tokens.textDetail
                        font.weight: Font.DemiBold
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 320
                    radius: Tokens.radiusButton
                    color: Theme.surfaceDim
                    border.width: 1
                    border.color: Theme.outlineSubtle

                    ScrollView {
                        anchors.fill: parent
                        anchors.margins: Tokens.s3
                        clip: true

                        TextArea {
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.NoWrap
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textMonoDetail
                            color: Theme.onSurface
                            background: null
                            text: page.reportBody.length > 0
                                  ? page.reportBody
                                  : qsTr("No crash report is available.")
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.KitButton {
                        text: page.copiedNotice ? qsTr("Copied") : qsTr("Copy")
                        enabled: page.reportBody.length > 0
                        onClicked: {
                            App.settings.copyCrashReport();
                            page.copiedNotice = true;
                            copiedTimer.restart();
                        }
                    }

                    Kit.OutlineButton {
                        text: qsTr("Report on GitHub")
                        enabled: page.reportBody.length > 0
                        onClicked: App.settings.openCrashIssue()
                    }

                    Kit.DishButton {
                        variant: Kit.DishButton.Destructive
                        text: qsTr("Dismiss")
                        onClicked: {
                            App.settings.discardCrashReport();
                            if (page.shellView)
                                page.shellView.pop();
                        }
                    }
                }
            }
        }
    }
}
