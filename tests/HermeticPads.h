// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Keeps SDL out of any real controller plugged into this PC during a test. HermeticPads.cpp calls
// leaveRealPadsAlone() before static objects are made; a measurement that wants real drivers calls
// letRealPadsIn() by name.

#pragma once

namespace dish::test {

void leaveRealPadsAlone();
void letRealPadsIn();

} // namespace dish::test
