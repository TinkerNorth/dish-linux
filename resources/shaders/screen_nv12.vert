// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#version 440

layout(location = 0) in vec4 qt_VertexPosition;
layout(location = 1) in vec2 qt_VertexTexCoord;

layout(location = 0) out vec2 vTexCoord;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float renderMode;
    float pad1;
    float pad2;
    vec4 yuvRange;
    vec4 uvBounds;
} ubuf;

void main() {
    vTexCoord = ubuf.uvBounds.xy + qt_VertexTexCoord * ubuf.uvBounds.zw;
    gl_Position = ubuf.qt_Matrix * qt_VertexPosition;
}
