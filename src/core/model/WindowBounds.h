// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure window-size floor constants shared by source/store/UiPreferenceStore and
// UI/Theme.h (verified via static_assert against DishTokens::Layout in UI/Theme.h).

#pragma once

namespace dish::ui {

inline constexpr int kWindowMinWidth = 640;
inline constexpr int kWindowMinHeight = 560;

// D-94 dedicated Play window content-area constants (16:9).
inline constexpr int kPlayWindowDefaultWidth = 1280;
inline constexpr int kPlayWindowDefaultHeight = 720;
inline constexpr int kPlayWindowMinWidth = 480;
inline constexpr int kPlayWindowMinHeight = 270;
inline constexpr double kPlayWindowMaxWorkFraction = 0.85;

} // namespace dish::ui
