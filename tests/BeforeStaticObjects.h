// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DISH_BEFORE_STATIC_OBJECTS(function) has `function` called before any static object of the
// executable is made, so a static object inside it also outlives them all.
//
// On Linux ELF, __attribute__((constructor(P))) runs at priority P ahead of all default-priority
// static object constructors. Priorities 101..103 order the three test-isolation guards
// deterministically regardless of link order: process folders (101), pad drivers (102), network
// guard (103). A function-local static constructed inside `function` registers its __cxa_atexit
// handler first, so it is destroyed last (LIFO), after every static object of the executable.

#pragma once

#define DISH_BEFORE_STATIC_OBJECTS_PRIO(function, priority)                                        \
    static void __attribute__((constructor(priority), used)) function##Entry() { function(); }

#define DISH_BEFORE_STATIC_OBJECTS(function) DISH_BEFORE_STATIC_OBJECTS_PRIO(function, 101)
