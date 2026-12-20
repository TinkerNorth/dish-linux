// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// TSan-safe window raise & activation for X11 and Wayland.
// NEVER calls setenv() or qputenv() — mutating the process environment while
// SDL/hidraw/ENet worker threads are running is undefined behaviour under POSIX
// and a ThreadSanitizer data race.

#pragma once

#include <QString>

class QWindow;

namespace dish::source {

// Shows, un-minimizes, raises, and activates `window`. On Wayland with a
// non-empty xdg_activation_v1 token, dispatches xdg_activation_v1::activate
// directly over libwayland-client (dlopen'd, zero Qt_6_PRIVATE_API) before
// requesting activation; falls back cleanly to raise() + requestActivate().
void activateWindow(QWindow* window, const QString& activationToken = QString());

} // namespace dish::source
