// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen Wayland low-latency presentation & HDR10 surface hints
// (wp_tearing_control_manager_v1, wp_color_manager_v1, wp_presentation).
// Zero link-time dependency on libwayland-client or wayland-protocols headers,
// keeping Debian 13 public Qt 6.8 ABI and X11/offscreen builds 100% clean.

#pragma once

#include <cstdint>

class QWindow;

namespace dish::source::screen {

struct WaylandSurfaceCaps {
    bool isWayland = false;
    bool tearingControlSupported = false;
    bool colorManagementSupported = false;
    bool presentationTimeSupported = false;
    bool linuxDmaBufSupported = false;
};

struct Hdr10MasteringMeta {
    std::uint16_t maxLuminanceNits = 1000U;
    std::uint16_t minLuminanceTenThousandths = 50U; // 0.005 nits
    std::uint16_t maxCll = 1000U;
    std::uint16_t maxFall = 400U;
};

// Probes the active Wayland compositor registry (cached per process) without
// requiring link-time Wayland protocol headers. Returns all-false on X11 or
// offscreen platforms.
WaylandSurfaceCaps probeWaylandSurfaceCaps() noexcept;

// Applies low-latency tearing preference (wp_tearing_control_v1 async hint) and
// HDR10 color-space hint (QSurfaceFormat BT.2100 PQ + Wayland metadata where
// available) to a Play window safely across Qt 6.7-6.12 public ABI.
void applyPlayWindowHints(QWindow* window, bool hdr10Active, bool allowTearing,
                          const Hdr10MasteringMeta& meta = {}) noexcept;

} // namespace dish::source::screen
