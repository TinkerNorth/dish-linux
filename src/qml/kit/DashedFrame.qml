// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DashedFrame — GPU-rendered rounded-rectangle dashed (or solid) border built
// on QtQuick.Shapes using PathLine + PathArc so it stays 100% compatible with
// Linux's Qt 6.7 floor (PathRectangle requires Qt 6.8+).

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes

Shape {
    id: frame

    property real radius: 8
    property color strokeColor: "transparent"
    property real strokeWidth: 1
    property bool dashed: true
    property var dashPattern: [3, 3]

    readonly property real pad: frame.strokeWidth * 0.5
    readonly property real innerW: Math.max(0, frame.width - frame.strokeWidth)
    readonly property real innerH: Math.max(0, frame.height - frame.strokeWidth)
    readonly property real r: Math.max(0, Math.min(frame.radius, frame.innerW * 0.5, frame.innerH * 0.5))

    visible: frame.innerW > 0 && frame.innerH > 0
    antialiasing: true
    preferredRendererType: Shape.CurveRenderer

    ShapePath {
        fillColor: "transparent"
        strokeColor: frame.strokeColor
        strokeWidth: frame.strokeWidth
        strokeStyle: frame.dashed ? ShapePath.DashLine : ShapePath.SolidLine
        dashPattern: frame.dashPattern
        capStyle: ShapePath.FlatCap
        joinStyle: ShapePath.RoundJoin

        startX: frame.pad + frame.r
        startY: frame.pad

        PathLine {
            x: frame.pad + frame.innerW - frame.r
            y: frame.pad
        }
        PathArc {
            x: frame.pad + frame.innerW
            y: frame.pad + frame.r
            radiusX: frame.r
            radiusY: frame.r
            direction: PathArc.Clockwise
        }
        PathLine {
            x: frame.pad + frame.innerW
            y: frame.pad + frame.innerH - frame.r
        }
        PathArc {
            x: frame.pad + frame.innerW - frame.r
            y: frame.pad + frame.innerH
            radiusX: frame.r
            radiusY: frame.r
            direction: PathArc.Clockwise
        }
        PathLine {
            x: frame.pad + frame.r
            y: frame.pad + frame.innerH
        }
        PathArc {
            x: frame.pad
            y: frame.pad + frame.innerH - frame.r
            radiusX: frame.r
            radiusY: frame.r
            direction: PathArc.Clockwise
        }
        PathLine {
            x: frame.pad
            y: frame.pad + frame.r
        }
        PathArc {
            x: frame.pad + frame.r
            y: frame.pad
            radiusX: frame.r
            radiusY: frame.r
            direction: PathArc.Clockwise
        }
    }
}
