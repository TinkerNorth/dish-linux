// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#version 440

layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float pad0;
    float pad1;
    float pad2;
    vec4 yuvRange;
    vec4 uvBounds;
} ubuf;

layout(binding = 1) uniform sampler2D texY;
layout(binding = 2) uniform sampler2D texUV;

void main() {
    float y = (texture(texY, vTexCoord).r - ubuf.yuvRange.x) * ubuf.yuvRange.y;
    vec2 uv = (texture(texUV, vTexCoord).rg - vec2(ubuf.yuvRange.z)) * ubuf.yuvRange.w;
    // BT.709 Y'CbCr -> R'G'B' (Kr = 0.2126, Kb = 0.0722, Kg = 0.7152).
    vec3 rgb;
    rgb.r = y + 1.5748 * uv.y;
    rgb.g = y - 0.187324 * uv.x - 0.468124 * uv.y;
    rgb.b = y + 1.8556 * uv.x;
    rgb = clamp(rgb, 0.0, 1.0);
    fragColor = vec4(rgb * ubuf.qt_Opacity, ubuf.qt_Opacity);
}
