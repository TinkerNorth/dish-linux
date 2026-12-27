// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#version 440

layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float renderMode;
    float pad1;
    float pad2;
    vec4 yuvRange;
    vec4 uvBounds;
} ubuf;

layout(binding = 1) uniform sampler2D texY;
layout(binding = 2) uniform sampler2D texUV;

// Safe component-wise pow guarding zero bases for GLSL ES, HLSL, and MSL.
vec3 safePow(vec3 base, float exponent) {
    vec3 mask = step(vec3(1e-7), base);
    return mask * pow(max(base, vec3(1e-7)), vec3(exponent));
}

// BT.709 Y'CbCr -> R'G'B' (Kr = 0.2126, Kb = 0.0722, Kg = 0.7152).
vec3 ycbcrToRgbBt709(float y, vec2 uv) {
    float r = y + 1.5748 * uv.y;
    float g = y - 0.187324 * uv.x - 0.468124 * uv.y;
    float b = y + 1.8556 * uv.x;
    return clamp(vec3(r, g, b), vec3(0.0), vec3(1.0));
}

// ITU-R BT.2020 NCL Y'CbCr -> R'G'B' (Kr = 0.2627, Kg = 0.6780, Kb = 0.0593).
vec3 ycbcrToRgbBt2020(float y, vec2 uv) {
    float r = y + 1.4746 * uv.y;
    float g = y - 0.164553 * uv.x - 0.571353 * uv.y;
    float b = y + 1.8814 * uv.x;
    return clamp(vec3(r, g, b), vec3(0.0), vec3(1.0));
}

// SMPTE ST 2084 PQ EOTF: signal [0, 1] -> linear luminance [0, 10000] nits.
vec3 pqEotfToLinearNits(vec3 pq) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    vec3 v = clamp(pq, vec3(0.0), vec3(1.0));
    vec3 p = safePow(v, 1.0 / m2);
    vec3 num = max(p - vec3(c1), vec3(0.0));
    vec3 den = max(vec3(c2) - c3 * p, vec3(1e-6));
    return safePow(num / den, 1.0 / m1) * 10000.0;
}

// SMPTE ST 2084 PQ OETF: linear luminance [0, 10000] nits -> signal [0, 1].
vec3 linearNitsToPqOetf(vec3 nits) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    vec3 norm = clamp(nits / 10000.0, vec3(0.0), vec3(1.0));
    vec3 y = safePow(norm, m1);
    vec3 num = vec3(c1) + c2 * y;
    vec3 den = vec3(1.0) + c3 * y;
    return clamp(safePow(num / den, m2), vec3(0.0), vec3(1.0));
}

vec3 bt2020ToBt709Linear(vec3 c) {
    return vec3(
        1.660491 * c.r - 0.587641 * c.g - 0.072850 * c.b,
       -0.124550 * c.r + 1.132900 * c.g - 0.008349 * c.b,
       -0.018151 * c.r - 0.100579 * c.g + 1.118730 * c.b);
}

vec3 bt709ToBt2020Linear(vec3 c) {
    return vec3(
        0.627404 * c.r + 0.329283 * c.g + 0.043313 * c.b,
        0.069097 * c.r + 0.919540 * c.g + 0.011362 * c.b,
        0.016391 * c.r + 0.088013 * c.g + 0.895595 * c.b);
}

// C1-continuous luminance-preserving shoulder tone-map mirrored in HdrColorMath.h.
vec3 toneMapHdrToSdrLinear(vec3 lin709) {
    const float knee = 0.75;
    const float headroom = 0.25;
    vec3 clamped = max(lin709, vec3(0.0));
    float luma = dot(clamped, vec3(0.2126, 0.7152, 0.0722));
    if (luma <= knee) {
        return clamp(clamped, vec3(0.0), vec3(1.0));
    }
    float x = (luma - knee) / headroom;
    float mappedLuma = knee + headroom * (x / (1.0 + x));
    float scale = mappedLuma / max(luma, 1e-6);
    return clamp(clamped * scale, vec3(0.0), vec3(1.0));
}

vec3 linearToSrgb(vec3 c) {
    vec3 v = clamp(c, vec3(0.0), vec3(1.0));
    vec3 lo = 12.92 * v;
    vec3 hi = 1.055 * pow(max(v, vec3(0.0031308)), vec3(1.0 / 2.4)) - vec3(0.055);
    return mix(lo, hi, step(vec3(0.0031308), v));
}

vec3 srgbToLinear(vec3 c) {
    vec3 v = clamp(c, vec3(0.0), vec3(1.0));
    vec3 lo = v / 12.92;
    vec3 hi = pow(max((v + vec3(0.055)) / 1.055, vec3(0.0001)), vec3(2.4));
    return mix(lo, hi, step(vec3(0.04045), v));
}

void main() {
    float y = clamp((texture(texY, vTexCoord).r - ubuf.yuvRange.x) * ubuf.yuvRange.y, 0.0, 1.0);
    vec2 uv = (texture(texUV, vTexCoord).rg - vec2(ubuf.yuvRange.z)) * ubuf.yuvRange.w;

    vec3 rgb;
    if (ubuf.renderMode < 0.5) {
        // 0: SdrDirect (BT.709 SDR -> SDR swapchain)
        rgb = ycbcrToRgbBt709(y, uv);
    } else if (ubuf.renderMode < 1.5) {
        // 1: Hdr10Passthrough (BT.2020 PQ -> HDR10 PQ swapchain)
        rgb = ycbcrToRgbBt2020(y, uv);
    } else if (ubuf.renderMode < 2.5) {
        // 2: Hdr10ToSdrToneMap (BT.2020 PQ -> SDR BT.709 display)
        vec3 pq = ycbcrToRgbBt2020(y, uv);
        vec3 nits2020 = pqEotfToLinearNits(pq) / 203.0;
        vec3 lin709 = bt2020ToBt709Linear(nits2020);
        rgb = linearToSrgb(toneMapHdrToSdrLinear(lin709));
    } else if (ubuf.renderMode < 3.5) {
        // 3: Hdr10ToScRgbLinear (BT.2020 PQ -> scRGB linear 80-nit unit)
        vec3 pq = ycbcrToRgbBt2020(y, uv);
        vec3 sc2020 = pqEotfToLinearNits(pq) / 80.0;
        rgb = bt2020ToBt709Linear(sc2020);
    } else if (ubuf.renderMode < 4.5) {
        // 4: SdrToHdr10Pq (BT.709 SDR -> HDR10 PQ swapchain)
        vec3 srgb = ycbcrToRgbBt709(y, uv);
        vec3 lin2020 = bt709ToBt2020Linear(srgbToLinear(srgb));
        rgb = linearNitsToPqOetf(max(lin2020, vec3(0.0)) * 203.0);
    } else {
        // 5: SdrToScRgbLinear (BT.709 SDR -> scRGB linear 80-nit unit)
        vec3 srgb = ycbcrToRgbBt709(y, uv);
        rgb = srgbToLinear(srgb) * (203.0 / 80.0);
    }

    fragColor = vec4(rgb * ubuf.qt_Opacity, ubuf.qt_Opacity);
}
