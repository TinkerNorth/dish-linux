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
#include <functional>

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

// Pure snapshot of wp_image_description_info_v1 events used to classify whether
// a Wayland output is genuinely in an HDR mode (exposed for unit tests).
struct OutputColorDescriptor {
    bool hasTfNamed = false;
    std::uint32_t tfNamed = 0U;
    bool hasPrimariesNamed = false;
    std::uint32_t primariesNamed = 0U;
    std::uint32_t maxLum = 0U;
    std::uint32_t refLum = 0U;
    std::uint32_t targetMaxLum = 0U;
};

struct OutputColorVerdict {
    bool hdr10 = false;
    int maxLuminanceNits = 0;
};

// Classifies a Wayland output's wp_image_description_info_v1 payload.
// Requires an explicit HDR transfer function (PQ / HLG / ext_linear) OR true
// luminance headroom (refLum > 0 && maxLum > refLum). Never treats a bright
// sRGB SDR panel with zero headroom (maxLum == refLum) as HDR10.
OutputColorVerdict classifyWaylandOutputColor(const OutputColorDescriptor& desc) noexcept;

// Resolves the fallback HDR10 verdict when per-output color info is unavailable.
// Never assumes HDR10 from compositor global presence alone.
OutputColorVerdict resolveFallbackDisplayHdr10(const WaylandSurfaceCaps& caps,
                                               bool envHdr) noexcept;

// Returns true iff wp_image_description_creator_params_v1.set_mastering_luminance
// (opcode 7) is legal to send per upstream color-management-v1.xml: requires
// feature set_mastering_display_primaries (5), NOT set_luminances (4), and
// strictly valid max > min luminance.
bool canSendMasteringLuminance(bool supportsMasteringDisplayPrimaries,
                               const Hdr10MasteringMeta& meta) noexcept;

// Returns true iff wp_image_description_creator_params_v1.set_max_cll /
// set_max_fall (opcodes 8 / 9) are legal to send without triggering a
// Wayland protocol error on compositors that omit luminance/mastering features.
bool canSendMaxCllFall(bool supportsMasteringDisplayPrimaries, bool supportsLuminances,
                       const Hdr10MasteringMeta& meta) noexcept;

struct PhysicalScreenSize {
    int width = 1920;
    int height = 1080;
};

// Computes physical pixel dimensions from Qt logical size + devicePixelRatio,
// normalizing fractional-scale 1 px truncation (e.g. 1706 * 1.5 = 2559 -> 2560).
PhysicalScreenSize computePhysicalScreenSize(int logicalW, int logicalH, double dpr) noexcept;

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

// RAII subscription token for GUI-thread Wayland output color change events.
// Multiple independent owners (including parallel unit-test instances) can
// subscribe simultaneously without clobbering one another's callbacks.
class DisplayCapsSubscription {
  public:
    DisplayCapsSubscription() = default;
    explicit DisplayCapsSubscription(std::uint64_t id) noexcept : id_(id) {}
    ~DisplayCapsSubscription();

    DisplayCapsSubscription(const DisplayCapsSubscription&) = delete;
    DisplayCapsSubscription& operator=(const DisplayCapsSubscription&) = delete;
    DisplayCapsSubscription(DisplayCapsSubscription&& other) noexcept : id_(other.id_) {
        other.id_ = 0ULL;
    }
    DisplayCapsSubscription& operator=(DisplayCapsSubscription&& other) noexcept {
        if (this != &other) {
            reset();
            id_ = other.id_;
            other.id_ = 0ULL;
        }
        return *this;
    }

    void reset() noexcept;
    explicit operator bool() const noexcept { return id_ != 0ULL; }

  private:
    std::uint64_t id_ = 0ULL;
};

// Registers a GUI-thread observer fired whenever a persistent Wayland
// wp_color_management_output_v1 emits `image_description_changed`.
// Destroying the returned subscription unregisters only that observer.
[[nodiscard]] DisplayCapsSubscription
addDisplayCapabilitiesChangedObserver(std::function<void()> cb);

// Handles a Wayland wp_color_management_output_v1 `image_description_changed`
// event: invalidates cached output color probes and notifies all active
// observers (also callable directly by unit tests).
void notifyWaylandOutputColorChanged() noexcept;

// Policy helper (DESK-EDGE-17 / DIV-LIN-05): live HDR10 <-> SDR toggles MUST
// NEVER call window->destroy(); window->create(); (switches metadata in-place).
constexpr bool shouldRecreateWindowForLiveHdrToggle(bool /*isSingleWindowOrGamescope*/,
                                                    bool /*hdrFlippedWhileVisible*/) noexcept {
    return false;
}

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

// Returns true when Dish's Wayland attachment has actively tagged `window`'s
// wl_surface with ST.2084 PQ (e.g. Gamescope frog_color_managed_surface or
// Qt < 6.10 wp_color_management_surface_v1) so ScreenVideoItem outputs
// PassThroughPq even if QSurfaceFormat still reports 8-bit SRgb.
bool isSurfaceTaggedPq(const QWindow* window) noexcept;

// Acquires or releases a per-surface zwp_idle_inhibit_manager_v1 idle inhibitor
// on `window`'s wl_surface (safe no-op off Wayland or when protocol is absent).
void setPlaySurfaceIdleInhibit(QWindow* window, bool inhibit) noexcept;

// Exposes Qt's live wl_display* and wl_surface* (nullptr off Wayland or without
// Qt6::GuiPrivate) for Wayland protocol helpers such as LinuxPointerLock.
void* resolveQtWaylandDisplay() noexcept;
void* resolveQtWaylandSurface(QWindow* window) noexcept;

// Requests a one-shot wp_presentation_feedback callback for the next commit on
// `window`, updating latestPresentationTiming(). Safe no-op off Wayland.
void requestPresentationFeedback(QWindow* window) noexcept;

// Returns the most recent Wayland wp_presentation_feedback sample (lock-free).
PresentationTiming latestPresentationTiming() noexcept;

} // namespace dish::source::screen
