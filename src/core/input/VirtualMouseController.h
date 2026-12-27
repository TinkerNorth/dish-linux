// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Controller Virtual Mouse for Desktop Mode (D-99, D-100):
// Converts left stick -> smooth pointer deltas (with radial deadzone and
// quadratic acceleration), right stick -> 2D scroll wheel, and face/shoulder
// buttons -> 5-button mouse levels. Pure Qt-free math, zero heap allocations.

#pragma once

#include "core/model/Protocol.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dish::input {

struct VirtualMouseConfig {
    float stickDeadzone = 0.16F;
    float maxSpeedPxPerSec = 1150.0F;
    float scrollDeadzone = 0.22F;
    float maxScrollUnitsPerSec = 1440.0F; // 12 notches/sec at full deflection
};

struct VirtualMouseOutput {
    std::int16_t dx = 0;
    std::int16_t dy = 0;
    std::int16_t wheelV = 0;
    std::int16_t wheelH = 0;
    std::uint8_t buttons = 0;
    bool buttonsChanged = false;
    bool anyActivity = false;
};

class VirtualMouseController {
  public:
    explicit VirtualMouseController(VirtualMouseConfig config = {}) noexcept : config_(config) {}

    void reset() noexcept {
        accumX_ = 0.0F;
        accumY_ = 0.0F;
        accumScrollV_ = 0.0F;
        accumScrollH_ = 0.0F;
        lastButtons_ = 0;
    }

    // Inputs: sticks in [-32768, 32767] (+Y up in Satellite/Moonlight frame,
    // inverted here to screen +Y down), triggers 0..255, XUSB button mask,
    // elapsed step `dtSec`.
    VirtualMouseOutput step(std::int16_t lx, std::int16_t ly, std::int16_t rx, std::int16_t ry,
                            std::uint8_t lt, std::uint8_t rt, std::uint16_t xusbButtons,
                            float dtSec) noexcept {
        VirtualMouseOutput out;
        if (dtSec <= 0.0F || dtSec > 0.25F) { dtSec = 1.0F / 60.0F; }

        // Left stick -> pointer movement (radial deadzone + quadratic ramp).
        const float nlx = clampNorm(static_cast<float>(lx) / 32767.0F);
        const float nly = clampNorm(static_cast<float>(ly) / 32767.0F);
        const float lMag = std::hypot(nlx, nly);
        if (lMag > config_.stickDeadzone) {
            const float normMag =
                std::min(1.0F, (lMag - config_.stickDeadzone) / (1.0F - config_.stickDeadzone));
            const float speed =
                config_.maxSpeedPxPerSec * (0.25F * normMag + 0.75F * normMag * normMag);
            const float inv = 1.0F / lMag;
            accumX_ += (nlx * inv) * speed * dtSec;
            // Screen Y is positive downward; stick +Y is upward.
            accumY_ += (-nly * inv) * speed * dtSec;
            const auto ix = static_cast<int>(std::trunc(accumX_));
            const auto iy = static_cast<int>(std::trunc(accumY_));
            accumX_ -= static_cast<float>(ix);
            accumY_ -= static_cast<float>(iy);
            out.dx = static_cast<std::int16_t>(std::clamp(ix, -32767, 32767));
            out.dy = static_cast<std::int16_t>(std::clamp(iy, -32767, 32767));
        } else {
            accumX_ = 0.0F;
            accumY_ = 0.0F;
        }

        // Right stick -> 2D smooth scroll wheel.
        const float nrx = clampNorm(static_cast<float>(rx) / 32767.0F);
        const float nry = clampNorm(static_cast<float>(ry) / 32767.0F);
        if (std::fabs(nry) > config_.scrollDeadzone) {
            const float s =
                (std::fabs(nry) - config_.scrollDeadzone) / (1.0F - config_.scrollDeadzone);
            const float dir = nry >= 0.0F ? 1.0F : -1.0F;
            accumScrollV_ += dir * s * s * config_.maxScrollUnitsPerSec * dtSec;
            const auto iv = static_cast<int>(std::trunc(accumScrollV_));
            accumScrollV_ -= static_cast<float>(iv);
            out.wheelV = static_cast<std::int16_t>(std::clamp(iv, -32767, 32767));
        } else {
            accumScrollV_ = 0.0F;
        }
        if (std::fabs(nrx) > config_.scrollDeadzone) {
            const float s =
                (std::fabs(nrx) - config_.scrollDeadzone) / (1.0F - config_.scrollDeadzone);
            const float dir = nrx >= 0.0F ? 1.0F : -1.0F;
            accumScrollH_ += dir * s * s * config_.maxScrollUnitsPerSec * dtSec;
            const auto ih = static_cast<int>(std::trunc(accumScrollH_));
            accumScrollH_ -= static_cast<float>(ih);
            out.wheelH = static_cast<std::int16_t>(std::clamp(ih, -32767, 32767));
        } else {
            accumScrollH_ = 0.0F;
        }

        // Buttons: A (0x1000) / R2 -> Left, B (0x2000) / L2 -> Right,
        // R3 (0x0080) -> Middle, LB (0x0100) -> X1/Back, RB (0x0200) -> X2/Forward.
        std::uint8_t btns = 0;
        if ((xusbButtons & 0x1000U) != 0U || rt >= 128U) { btns |= proto::kPointerButtonLeft; }
        if ((xusbButtons & 0x2000U) != 0U || lt >= 128U) { btns |= proto::kPointerButtonRight; }
        if ((xusbButtons & 0x0080U) != 0U) { btns |= proto::kPointerButtonMiddle; }
        if ((xusbButtons & 0x0100U) != 0U) { btns |= proto::kPointerButtonX1; }
        if ((xusbButtons & 0x0200U) != 0U) { btns |= proto::kPointerButtonX2; }

        out.buttons = btns;
        out.buttonsChanged = btns != lastButtons_;
        lastButtons_ = btns;
        out.anyActivity =
            out.dx != 0 || out.dy != 0 || out.wheelV != 0 || out.wheelH != 0 || out.buttonsChanged;
        return out;
    }

  private:
    static float clampNorm(float v) noexcept { return std::clamp(v, -1.0F, 1.0F); }

    VirtualMouseConfig config_;
    float accumX_ = 0.0F;
    float accumY_ = 0.0F;
    float accumScrollV_ = 0.0F;
    float accumScrollH_ = 0.0F;
    std::uint8_t lastButtons_ = 0;
};

} // namespace dish::input
