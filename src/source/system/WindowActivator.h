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

// Resolves a genuine `wl_surface*` for `window` on Wayland without ever casting
// `QWindow::winId()` (which is a synthetic integer, not a Wayland proxy).
// Returns nullptr on non-Wayland platforms, uncreated surfaces, or builds
// without Qt6::GuiPrivate.
void* resolveWaylandSurfaceForActivation(QWindow* window) noexcept;

// Shows, un-minimizes, raises, and activates `window`. On Wayland with a
// non-empty xdg_activation_v1 token and a valid `wl_surface*`, dispatches
// xdg_activation_v1::activate directly over libwayland-client (dlopen'd)
// before requesting activation; falls back cleanly to raise() + requestActivate().
void activateWindow(QWindow* window, const QString& activationToken = QString());

} // namespace dish::source
