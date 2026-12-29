// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Dish.Chrome
import "../kit" as Kit

ColumnLayout {
    id: bench

    required property string slotId
    required property bool testing
    required property bool askingAboutSticks
    required property string stickTestText
    required property var benchRows
    required property string running
    required property string asking
    required property var benchState
    required property string micLevelText
    required property string runningTestName
    required property string askingTestName
    required property string lastOutcomeText

    spacing: Tokens.sectionGap

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("InputInspectorPage", "Stick tests") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s5

                Label {
                    Layout.fillWidth: true
                    text: qsTranslate("InputInspectorPage",
                                      "The tests read the sticks as the controller sends them, before the dead zones.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Tokens.s4

                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("InputInspectorPage", "Drift test (hands off the sticks)")
                        enabled: !bench.testing
                        onClicked: App.diagnostics.startStickTest("drift")
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("InputInspectorPage", "Range test (sweep full circles)")
                        enabled: !bench.testing
                        onClicked: App.diagnostics.startStickTest("range")
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: bench.stickTestText
                    color: Theme.onSurface
                    font.pixelSize: Tokens.textSummary
                    wrapMode: Text.WordWrap
                }

                Flow {
                    Layout.fillWidth: true
                    visible: bench.askingAboutSticks
                    spacing: Tokens.s4

                    Label {
                        text: qsTranslate("InputInspectorPage", "Did it work?")
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textSummary
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("InputInspectorPage", "Yes")
                        onClicked: App.diagnostics.answerBenchTest(bench.slotId, true)
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("InputInspectorPage", "No")
                        onClicked: App.diagnostics.answerBenchTest(bench.slotId, false)
                    }
                }
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Tokens.s4

        Kit.SectionHeader { label: qsTranslate("InputInspectorPage", "Feedback and audio tests") }

        Kit.Card {
            Layout.fillWidth: true
            contentItem: ColumnLayout {
                spacing: Tokens.s5

                Label {
                    Layout.fillWidth: true
                    text: bench.benchRows.length > 0
                          ? qsTranslate("InputInspectorPage",
                                        "Each test goes straight to the controller, with no host in the loop, whatever its switches say. Light, trigger and lamp tests put back what the game had set.")
                          : qsTranslate("InputInspectorPage",
                                        "This controller has nothing to test on the path it is on now.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Repeater {
                    model: bench.benchRows

                    delegate: ColumnLayout {
                        id: benchRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Tokens.s2

                        Label {
                            text: benchRow.modelData.title
                            color: Theme.onSurface
                            font.pixelSize: Tokens.textSummary
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: Tokens.s4

                            Repeater {
                                model: benchRow.modelData.tests

                                delegate: Kit.OutlineButton {
                                    id: benchButton
                                    required property var modelData
                                    size: Kit.DishButton.Small
                                    text: benchButton.modelData.label
                                    enabled: bench.running.length === 0
                                    onClicked: App.diagnostics.startBenchTest(bench.slotId,
                                                                              benchButton.modelData.test)
                                }
                            }
                            Kit.OutlineButton {
                                size: Kit.DishButton.Small
                                visible: benchRow.modelData.item === "microphone"
                                         && bench.running === "mic.level"
                                text: qsTranslate("InputInspectorPage", "Stop")
                                onClicked: App.diagnostics.stopBenchTest(bench.slotId)
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: benchRow.modelData.item === "microphone"
                                     && bench.running === "mic.level"
                            text: bench.micLevelText
                            color: Theme.onSurface
                            font.family: Tokens.monoFamily
                            font.pixelSize: Tokens.textDetail
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: bench.running.length > 0 && bench.running !== "mic.level"
                             && !bench.running.startsWith("stick.")
                    text: qsTranslate("InputInspectorPage", "Testing: %1…").arg(bench.runningTestName)
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: (bench.benchState.unavailable || "").length > 0
                    text: qsTranslate("InputInspectorPage",
                                      "The controller's own audio device would not open, so nothing played or listened.")
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }

                Flow {
                    Layout.fillWidth: true
                    visible: bench.asking.length > 0 && !bench.askingAboutSticks
                    spacing: Tokens.s4

                    Label {
                        text: qsTranslate("InputInspectorPage", "%1: did it work?").arg(bench.askingTestName)
                        color: Theme.onSurface
                        font.pixelSize: Tokens.textSummary
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("InputInspectorPage", "Yes")
                        onClicked: App.diagnostics.answerBenchTest(bench.slotId, true)
                    }
                    Kit.OutlineButton {
                        size: Kit.DishButton.Small
                        text: qsTranslate("InputInspectorPage", "No")
                        onClicked: App.diagnostics.answerBenchTest(bench.slotId, false)
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: bench.lastOutcomeText
                    color: Theme.muted
                    font.pixelSize: Tokens.textDetail
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
