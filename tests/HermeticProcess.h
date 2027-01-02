// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Private per-process home, XDG, runtime, and temp folders installed before any static object of a
// test executable runs.

#pragma once

#include <filesystem>

namespace dish::test {

// The root folder owned by this test process, deleted when it exits. Empty only if queried before
// HermeticProcess's constructor ran.
const std::filesystem::path& hermeticProcessRoot() noexcept;

// True once HermeticProcess has created the private folder and redirected HOME/XDG/D-Bus/TMPDIR.
bool hermeticProcessReady() noexcept;

} // namespace dish::test
