// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Appearance enum shared by core, composer/ThemeController, and UI/Theme
// without pulling QtGui or DishTokens into lower layers.

#pragma once

#include <cstdint>

namespace dish::ui {

enum class Appearance : std::uint8_t { Dark, Light };

} // namespace dish::ui
