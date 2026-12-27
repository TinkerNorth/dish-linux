// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen Wayland low-latency presentation & HDR10 surface hints
// (wp_tearing_control_manager_v1, wp_color_manager_v1,
// wp_color_management_output_v1, Gamescope frog_color_management_factory_v1,
// wp_presentation).
// Uses Qt's real wl_display*, wl_output*, and wl_surface* when running on
// Wayland, cleanly binds and dispatches Wayland protocol requests via
// libwayland-client.so.0, and tears down per-surface proxies on surface/window
// destruction without requiring link-time Wayland protocol headers or breaking
// Debian 13 Qt 6.8 ABI.

#pragma once

#include <cstdint>

class QScreen;
class QWindow;

namespace dish::source::screen {

struct WaylandSurfaceCaps {
    bool isWayland = false;
    bool tearingControlSupported = false;
    bool colorManagementSupported = false;
    bool frogColorManagementSupported = false;
    bool presentationTimeSupported = false;
    bool linuxDmaBufSupported = false;
};

struct DisplayColorProbeInfo {
    bool hdr10 = false;
    int maxLuminanceNits = 0;
    int width = 1920;
    int height = 1080;
    int refreshHz = 60;
    bool perOutputColorVerified = false;
    bool gamescopeFrogColor = false;
};

struct Hdr10MasteringMeta {
    std::uint16_t maxLuminanceNits = 1000U;
    std::uint16_t minLuminanceTenThousandths = 50U; // 0.005 nits
    std::uint16_t maxCll = 1000U;
    std::uint16_t maxFall = 400U;
};

struct PresentationTiming {
    std::uint64_t presentedNs = 0ULL;
    std::uint32_t refreshNs = 0U;
    std::uint32_t flags = 0U;
    bool valid = false;
};

// Probes the active Wayland compositor registry (cached per process) without
// requiring link-time Wayland protocol headers. Returns all-false on X11 or
// offscreen platforms.
WaylandSurfaceCaps probeWaylandSurfaceCaps() noexcept;

// Probes the target QScreen's physical resolution, refresh rate (up to 480 Hz),
// and live HDR10 / peak-luminance capability via wp_color_management_output_v1,
// Gamescope frog_color_management_factory_v1, display bit depth, and env hints.
// Passing nullptr probes QGuiApplication::primaryScreen().
DisplayColorProbeInfo probeDisplayColorForScreen(const QScreen* screen = nullptr) noexcept;

// Invalidates cached per-output color probe entries on dock/undock or screen
// topology changes (QGuiApplication::screenAdded/screenRemoved/primaryScreenChanged).
void invalidateDisplayColorProbeCache() noexcept;

// Configures QSurfaceFormat::setDefaultFormat BEFORE Main.qml constructs its
// single-window QPlatformWindow (Gamescope / Handheld Mode) so 10-bit PQ HDR10
// and swapInterval reach the native surface on creation.
void configureDefaultSingleWindowFormat(bool hdrRequested, bool allowTearing) noexcept;

// Applies low-latency tearing preference (wp_tearing_control_v1 ASYNC/VSYNC
// hint), HDR10 <-> SDR color-space transitions (QSurfaceFormat BT.2100 PQ <->
// sRGB + Wayland wp_color_manager_v1 / Gamescope frog_color_managed_surface
// with zero one-way HDR10 latch), and presentation-time feedback attachment to
// a Play window safely across Qt 6.7-6.12.
void applyPlayWindowHints(QWindow* window, bool hdr10Active, bool allowTearing,
                          const Hdr10MasteringMeta& meta = {}) noexcept;

// Requests a one-shot wp_presentation_feedback callback for the next commit on
// `window`, updating latestPresentationTiming(). Safe no-op off Wayland.
void requestPresentationFeedback(QWindow* window) noexcept;

// Returns the most recent Wayland wp_presentation_feedback sample (lock-free).
PresentationTiming latestPresentationTiming() noexcept;

} // namespace dish::source::screen
