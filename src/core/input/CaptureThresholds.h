// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure SDL-free capture-kind enum and deliberate-press threshold predicates
// shared by core/input/CaptureMode.h and Input/JoystickMapping.{h,cpp}.

#pragma once

#include "core/Bits.h"

#include <cstdint>

namespace dish::input {

// Mirrors the bridge's rawJoystickInput `kind` argument so the UI never
// hard-codes the integers.
enum class CaptureKind : std::uint8_t { Axis = 0, Button = 1, Hat = 2 };

// ~half the int16 range, well above the ~10 % stick-flat noise floor, so a
// resting axis (even a trigger resting at the negative extreme) never
// self-assigns.
inline constexpr int kCaptureAxisThreshold = 16000;

// Mirrored from SDL_hat.h so core/input stays SDL-free.
inline constexpr std::uint8_t kHatCentered = 0x00;

// Deliberate-press gate so resting-axis jitter never self-assigns.
inline constexpr bool captureAxisPasses(int value) noexcept {
    const int mag = value < 0 ? -value : value;
    return mag > kCaptureAxisThreshold;
}

// Always true: SDL only raises SDL_JOYBUTTONDOWN on a real press.
inline constexpr bool captureButtonPasses() noexcept { return true; }

// A release back to center is not an assignment. `hatValue` is an SDL_HAT_* bitmask.
inline constexpr bool captureHatPasses(int hatValue) noexcept {
    return bits::lowByte(bits::asUint32(hatValue)) != kHatCentered;
}

} // namespace dish::input
