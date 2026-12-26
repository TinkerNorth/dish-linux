// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "UI/Theme.h"

namespace dish::test {

// Saves and restores the process-global Theme appearance, high-contrast flag,
// and active palette across a test case so sharded multi-test runs never leak
// light or high-contrast state into subsequent ThemeBridge assertions.
struct ScopedThemeState {
    dish::ui::Appearance appearance = dish::ui::activeAppearance();
    bool highContrast = dish::ui::activeHighContrast();

    ScopedThemeState() = default;
    ScopedThemeState(const ScopedThemeState&) = delete;
    ScopedThemeState& operator=(const ScopedThemeState&) = delete;
    ~ScopedThemeState() { dish::ui::setActiveAppearance(appearance, highContrast); }
};

} // namespace dish::test
