// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Controller Virtual Mouse for Desktop Mode (D-99, D-100):
// Canonical D-99 mapping: Right stick -> smooth pointer deltas (with radial
// deadzone and quadratic acceleration), Left stick -> 2D scroll wheel (with
// opt-in `swapSticks` toggle), A/R2 -> Left click, B/L2 -> Right click,
// X -> drag-lock toggle, Y -> On-Screen Keyboard request edge, R3 -> Middle
// click, LB/RB -> Browser Back/Forward. Pure Qt-free math, zero heap allocs.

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
    bool swapSticks = false;              // false = D-99 canonical (Right=cursor, Left=scroll)
};

struct VirtualMouseOutput {
    std::int16_t dx = 0;
    std::int16_t dy = 0;
    std::int16_t wheelV = 0;
    std::int16_t wheelH = 0;
    std::uint8_t buttons = 0;
    bool buttonsChanged = false;
    bool dragLockActive = false;
    bool oskRequested = false;
    bool anyActivity = false;
};

class VirtualMouseController {
  public:
    explicit VirtualMouseController(VirtualMouseConfig config = {}) noexcept : config_(config) {}

    void setSwapSticks(bool swap) noexcept { config_.swapSticks = swap; }
    bool swapSticks() const noexcept { return config_.swapSticks; }
    bool dragLockActive() const noexcept { return dragLockActive_; }

    void reset() noexcept {
        accumX_ = 0.0F;
        accumY_ = 0.0F;
        accumScrollV_ = 0.0F;
        accumScrollH_ = 0.0F;
        lastButtons_ = 0;
        dragLockActive_ = false;
        prevXPressed_ = false;
        prevYPressed_ = false;
    }

    // Inputs: sticks in [-32768, 32767] (+Y up in Satellite/Moonlight frame,
    // inverted here to screen +Y down), triggers 0..255, XUSB button mask,
    // elapsed step `dtSec`.
    VirtualMouseOutput step(std::int16_t lx, std::int16_t ly, std::int16_t rx, std::int16_t ry,
                            std::uint8_t lt, std::uint8_t rt, std::uint16_t xusbButtons,
                            float dtSec) noexcept {
        VirtualMouseOutput out;
        if (dtSec <= 0.0F || dtSec > 0.25F) { dtSec = 1.0F / 60.0F; }

        const std::int16_t curX = config_.swapSticks ? lx : rx;
        const std::int16_t curY = config_.swapSticks ? ly : ry;
        const std::int16_t scrX = config_.swapSticks ? rx : lx;
        const std::int16_t scrY = config_.swapSticks ? ry : ly;

        // Cursor stick -> pointer movement (radial deadzone + quadratic ramp).
        const float ncx = clampNorm(static_cast<float>(curX) / 32767.0F);
        const float ncy = clampNorm(static_cast<float>(curY) / 32767.0F);
        const float cMag = std::hypot(ncx, ncy);
        if (cMag > config_.stickDeadzone) {
            const float normMag =
                std::min(1.0F, (cMag - config_.stickDeadzone) / (1.0F - config_.stickDeadzone));
            const float speed =
                config_.maxSpeedPxPerSec * (0.25F * normMag + 0.75F * normMag * normMag);
            const float inv = 1.0F / cMag;
            accumX_ += (ncx * inv) * speed * dtSec;
            // Screen Y is positive downward; stick +Y is upward.
            accumY_ += (-ncy * inv) * speed * dtSec;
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

        // Scroll stick -> 2D smooth scroll wheel.
        const float nsx = clampNorm(static_cast<float>(scrX) / 32767.0F);
        const float nsy = clampNorm(static_cast<float>(scrY) / 32767.0F);
        if (std::fabs(nsy) > config_.scrollDeadzone) {
            const float s =
                (std::fabs(nsy) - config_.scrollDeadzone) / (1.0F - config_.scrollDeadzone);
            const float dir = nsy >= 0.0F ? 1.0F : -1.0F;
            accumScrollV_ += dir * s * s * config_.maxScrollUnitsPerSec * dtSec;
            const auto iv = static_cast<int>(std::trunc(accumScrollV_));
            accumScrollV_ -= static_cast<float>(iv);
            out.wheelV = static_cast<std::int16_t>(std::clamp(iv, -32767, 32767));
        } else {
            accumScrollV_ = 0.0F;
        }
        if (std::fabs(nsx) > config_.scrollDeadzone) {
            const float s =
                (std::fabs(nsx) - config_.scrollDeadzone) / (1.0F - config_.scrollDeadzone);
            const float dir = nsx >= 0.0F ? 1.0F : -1.0F;
            accumScrollH_ += dir * s * s * config_.maxScrollUnitsPerSec * dtSec;
            const auto ih = static_cast<int>(std::trunc(accumScrollH_));
            accumScrollH_ -= static_cast<float>(ih);
            out.wheelH = static_cast<std::int16_t>(std::clamp(ih, -32767, 32767));
        } else {
            accumScrollH_ = 0.0F;
        }

        // X (0x4000) toggles left-button drag-lock on rising edge; Y (0x8000)
        // triggers an On-Screen Keyboard toggle edge.
        const bool xDown = (xusbButtons & 0x4000U) != 0U;
        const bool yDown = (xusbButtons & 0x8000U) != 0U;
        if (xDown && !prevXPressed_) { dragLockActive_ = !dragLockActive_; }
        out.oskRequested = yDown && !prevYPressed_;
        prevXPressed_ = xDown;
        prevYPressed_ = yDown;
        out.dragLockActive = dragLockActive_;

        // Buttons: A (0x1000) / R2 / drag-lock -> Left, B (0x2000) / L2 -> Right,
        // R3 (0x0080) -> Middle, LB (0x0100) -> X1/Back, RB (0x0200) -> X2/Forward.
        std::uint8_t btns = 0;
        if ((xusbButtons & 0x1000U) != 0U || rt >= 128U || dragLockActive_) {
            btns |= proto::kPointerButtonLeft;
        }
        if ((xusbButtons & 0x2000U) != 0U || lt >= 128U) { btns |= proto::kPointerButtonRight; }
        if ((xusbButtons & 0x0080U) != 0U) { btns |= proto::kPointerButtonMiddle; }
        if ((xusbButtons & 0x0100U) != 0U) { btns |= proto::kPointerButtonX1; }
        if ((xusbButtons & 0x0200U) != 0U) { btns |= proto::kPointerButtonX2; }

        out.buttons = btns;
        out.buttonsChanged = btns != lastButtons_;
        lastButtons_ = btns;
        out.anyActivity = out.dx != 0 || out.dy != 0 || out.wheelV != 0 || out.wheelH != 0 ||
                          out.buttonsChanged || out.oskRequested;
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
    bool dragLockActive_ = false;
    bool prevXPressed_ = false;
    bool prevYPressed_ = false;
};

} // namespace dish::input
