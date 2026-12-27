// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free HDR10 / P010 color-space selection and reference conversion math
// mirrored equation-for-equation by resources/shaders/screen_nv12.frag.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dish::screen {

enum class VideoColorSpace : std::uint8_t {
    Bt709Sdr = 0U,
    Bt2020PqHdr10 = 1U,
};

enum class SwapChainColorSpace : std::uint8_t {
    Sdr = 0U,
    Hdr10PqBt2020 = 1U,
    ScRgbLinear = 2U,
};

// Must stay in exact numeric lockstep with ubuf.renderMode in
// resources/shaders/screen_nv12.frag.
enum class DisplayRenderMode : std::uint8_t {
    SdrDirect = 0U,
    Hdr10Passthrough = 1U,
    Hdr10ToSdrToneMap = 2U,
    Hdr10ToScRgbLinear = 3U,
    SdrToHdr10Pq = 4U,
    SdrToScRgbLinear = 5U,
};

struct RgbColor {
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
};

// Advertise viewer.video[].hdr10 only when hardware decode supports HEVC Main10
// (or 10-bit profile) and P010 surfaces end to end.
inline constexpr bool shouldAdvertiseHdr10(bool hardwareDecode, bool main10ProfileSupported,
                                           bool p010FormatSupported) noexcept {
    return hardwareDecode && main10ProfileSupported && p010FormatSupported;
}

// Selects the exact shader path from incoming frame color space, active swap
// chain format, and whether HDR output is active on the target display.
inline constexpr DisplayRenderMode selectDisplayRenderMode(VideoColorSpace content,
                                                           SwapChainColorSpace swapChain,
                                                           bool displayHdrActive) noexcept {
    if (content == VideoColorSpace::Bt2020PqHdr10) {
        if (displayHdrActive && swapChain == SwapChainColorSpace::Hdr10PqBt2020) {
            return DisplayRenderMode::Hdr10Passthrough;
        }
        if (displayHdrActive && swapChain == SwapChainColorSpace::ScRgbLinear) {
            return DisplayRenderMode::Hdr10ToScRgbLinear;
        }
        return DisplayRenderMode::Hdr10ToSdrToneMap;
    }

    if (displayHdrActive && swapChain == SwapChainColorSpace::Hdr10PqBt2020) {
        return DisplayRenderMode::SdrToHdr10Pq;
    }
    if (displayHdrActive && swapChain == SwapChainColorSpace::ScRgbLinear) {
        return DisplayRenderMode::SdrToScRgbLinear;
    }
    return DisplayRenderMode::SdrDirect;
}

inline constexpr float kSdrWhiteNits = 203.0F;
inline constexpr float kScRgbUnitNits = 80.0F;
inline constexpr float kPqMaxNits = 10000.0F;

// Limited-range studio-swing normalization matching resources/shaders/screen_nv12.frag:
//   8-bit NV12:  Y in [16/255, 235/255], Cb/Cr centered at 128/255 (span 224)
//   10-bit P010: top 10 bits of 16-bit UNORM (shifted left by 6 bits),
//                Y in [4096/65535, 60160/65535], Cb/Cr centered at 32768/65535 (span 57344)
inline constexpr float normalizeLimitedY(float yRaw, bool isP010) noexcept {
    const float yMin = isP010 ? (4096.0F / 65535.0F) : (16.0F / 255.0F);
    const float yScale = isP010 ? (65535.0F / 56064.0F) : (255.0F / 219.0F);
    return std::clamp((yRaw - yMin) * yScale, 0.0F, 1.0F);
}

inline constexpr float normalizeLimitedChroma(float cRaw, bool isP010) noexcept {
    const float uvMid = isP010 ? (32768.0F / 65535.0F) : (128.0F / 255.0F);
    const float uvScale = isP010 ? (65535.0F / 57344.0F) : (255.0F / 224.0F);
    return (cRaw - uvMid) * uvScale;
}

inline constexpr RgbColor ycbcrToRgbBt709(float y, float cb, float cr) noexcept {
    return RgbColor{
        std::clamp(y + (1.5748F * cr), 0.0F, 1.0F),
        std::clamp(y - (0.187324F * cb) - (0.468124F * cr), 0.0F, 1.0F),
        std::clamp(y + (1.8556F * cb), 0.0F, 1.0F),
    };
}

// ITU-R BT.2020 NCL matrix (Kr=0.2627, Kg=0.6780, Kb=0.0593).
inline constexpr RgbColor ycbcrToRgbBt2020(float y, float cb, float cr) noexcept {
    return RgbColor{
        std::clamp(y + (1.4746F * cr), 0.0F, 1.0F),
        std::clamp(y - (0.164553F * cb) - (0.571353F * cr), 0.0F, 1.0F),
        std::clamp(y + (1.8814F * cb), 0.0F, 1.0F),
    };
}

// SMPTE ST 2084 PQ EOTF: signal [0, 1] -> linear luminance [0, 10000] nits.
inline float pqEotfToLinearNits(float pq) noexcept {
    constexpr float kM1 = 0.1593017578125F; // 2610 / 16384
    constexpr float kM2 = 78.84375F;        // 2523 / 4096 * 128
    constexpr float kC1 = 0.8359375F;       // 3424 / 4096
    constexpr float kC2 = 18.8515625F;      // 2413 / 4096 * 32
    constexpr float kC3 = 18.6875F;         // 2392 / 4096 * 32

    const float v = std::clamp(pq, 0.0F, 1.0F);
    if (v <= 0.0F) { return 0.0F; }
    const float p = std::pow(v, 1.0F / kM2);
    const float num = std::max(p - kC1, 0.0F);
    const float den = std::max(kC2 - (kC3 * p), 1e-6F);
    return std::pow(num / den, 1.0F / kM1) * kPqMaxNits;
}

// SMPTE ST 2084 PQ OETF: linear luminance [0, 10000] nits -> signal [0, 1].
inline float linearNitsToPqOetf(float nits) noexcept {
    constexpr float kM1 = 0.1593017578125F;
    constexpr float kM2 = 78.84375F;
    constexpr float kC1 = 0.8359375F;
    constexpr float kC2 = 18.8515625F;
    constexpr float kC3 = 18.6875F;

    const float norm = std::clamp(nits / kPqMaxNits, 0.0F, 1.0F);
    if (norm <= 0.0F) { return 0.0F; }
    const float y = std::pow(norm, kM1);
    const float num = kC1 + (kC2 * y);
    const float den = 1.0F + (kC3 * y);
    return std::clamp(std::pow(num / den, kM2), 0.0F, 1.0F);
}

// ITU-R BT.2087 linear BT.2020 -> linear BT.709 gamut conversion.
inline constexpr RgbColor bt2020ToBt709Linear(RgbColor c) noexcept {
    return RgbColor{
        (1.660491F * c.r) - (0.587641F * c.g) - (0.072850F * c.b),
        (-0.124550F * c.r) + (1.132900F * c.g) - (0.008349F * c.b),
        (-0.018151F * c.r) - (0.100579F * c.g) + (1.118730F * c.b),
    };
}

// Linear BT.709 -> linear BT.2020 gamut conversion.
inline constexpr RgbColor bt709ToBt2020Linear(RgbColor c) noexcept {
    return RgbColor{
        (0.627404F * c.r) + (0.329283F * c.g) + (0.043313F * c.b),
        (0.069097F * c.r) + (0.919540F * c.g) + (0.011362F * c.b),
        (0.016391F * c.r) + (0.088013F * c.g) + (0.895595F * c.b),
    };
}

// C1-continuous luminance-preserving shoulder tone-map from SDR-white-normalized
// linear BT.709 (1.0 = 203 nits) into [0, 1] linear SDR:
//   L <= 0.75: identity (zero dark/midtone crush)
//   L >  0.75: 0.75 + 0.25 * (x / (1 + x)), x = (L - 0.75) / 0.25
inline RgbColor toneMapHdrToSdrLinear(RgbColor lin709) noexcept {
    constexpr float kKnee = 0.75F;
    constexpr float kHeadroom = 0.25F;

    const RgbColor clamped{std::max(lin709.r, 0.0F), std::max(lin709.g, 0.0F),
                           std::max(lin709.b, 0.0F)};
    const float luma = (0.2126F * clamped.r) + (0.7152F * clamped.g) + (0.0722F * clamped.b);
    if (luma <= kKnee) {
        return RgbColor{std::clamp(clamped.r, 0.0F, 1.0F), std::clamp(clamped.g, 0.0F, 1.0F),
                        std::clamp(clamped.b, 0.0F, 1.0F)};
    }
    const float x = (luma - kKnee) / kHeadroom;
    const float mappedLuma = kKnee + (kHeadroom * (x / (1.0F + x)));
    const float scale = mappedLuma / std::max(luma, 1e-6F);
    return RgbColor{
        std::clamp(clamped.r * scale, 0.0F, 1.0F),
        std::clamp(clamped.g * scale, 0.0F, 1.0F),
        std::clamp(clamped.b * scale, 0.0F, 1.0F),
    };
}

inline float linearToSrgb(float c) noexcept {
    const float v = std::clamp(c, 0.0F, 1.0F);
    if (v <= 0.0031308F) { return 12.92F * v; }
    return (1.055F * std::pow(v, 1.0F / 2.4F)) - 0.055F;
}

inline float srgbToLinear(float c) noexcept {
    const float v = std::clamp(c, 0.0F, 1.0F);
    if (v <= 0.04045F) { return v / 12.92F; }
    return std::pow((v + 0.055F) / 1.055F, 2.4F);
}

// Reference full-pipeline pixel evaluation matching resources/shaders/screen_nv12.frag.
inline RgbColor convertVideoPixel(float yRaw, float uRaw, float vRaw, bool isP010,
                                  DisplayRenderMode mode) noexcept {
    const float y = normalizeLimitedY(yRaw, isP010);
    const float cb = normalizeLimitedChroma(uRaw, isP010);
    const float cr = normalizeLimitedChroma(vRaw, isP010);

    switch (mode) {
    case DisplayRenderMode::SdrDirect:
        return ycbcrToRgbBt709(y, cb, cr);

    case DisplayRenderMode::Hdr10Passthrough:
        return ycbcrToRgbBt2020(y, cb, cr);

    case DisplayRenderMode::Hdr10ToSdrToneMap: {
        const RgbColor pq = ycbcrToRgbBt2020(y, cb, cr);
        const RgbColor nits2020{
            pqEotfToLinearNits(pq.r) / kSdrWhiteNits,
            pqEotfToLinearNits(pq.g) / kSdrWhiteNits,
            pqEotfToLinearNits(pq.b) / kSdrWhiteNits,
        };
        const RgbColor lin709 = bt2020ToBt709Linear(nits2020);
        const RgbColor tm = toneMapHdrToSdrLinear(lin709);
        return RgbColor{linearToSrgb(tm.r), linearToSrgb(tm.g), linearToSrgb(tm.b)};
    }

    case DisplayRenderMode::Hdr10ToScRgbLinear: {
        const RgbColor pq = ycbcrToRgbBt2020(y, cb, cr);
        const RgbColor sc2020{
            pqEotfToLinearNits(pq.r) / kScRgbUnitNits,
            pqEotfToLinearNits(pq.g) / kScRgbUnitNits,
            pqEotfToLinearNits(pq.b) / kScRgbUnitNits,
        };
        return bt2020ToBt709Linear(sc2020);
    }

    case DisplayRenderMode::SdrToHdr10Pq: {
        const RgbColor srgb = ycbcrToRgbBt709(y, cb, cr);
        const RgbColor lin709{srgbToLinear(srgb.r), srgbToLinear(srgb.g), srgbToLinear(srgb.b)};
        const RgbColor lin2020 = bt709ToBt2020Linear(lin709);
        return RgbColor{
            linearNitsToPqOetf(std::max(lin2020.r, 0.0F) * kSdrWhiteNits),
            linearNitsToPqOetf(std::max(lin2020.g, 0.0F) * kSdrWhiteNits),
            linearNitsToPqOetf(std::max(lin2020.b, 0.0F) * kSdrWhiteNits),
        };
    }

    case DisplayRenderMode::SdrToScRgbLinear: {
        const RgbColor srgb = ycbcrToRgbBt709(y, cb, cr);
        constexpr float kScale = kSdrWhiteNits / kScRgbUnitNits;
        return RgbColor{
            srgbToLinear(srgb.r) * kScale,
            srgbToLinear(srgb.g) * kScale,
            srgbToLinear(srgb.b) * kScale,
        };
    }
    }
    return ycbcrToRgbBt709(y, cb, cr);
}

} // namespace dish::screen
