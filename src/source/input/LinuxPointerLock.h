// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen Linux pointer lock + relative mouse capture for FPS / 3D
// desktop streaming:
//   - Wayland: zwp_pointer_constraints_v1 (lock_pointer) +
//     zwp_relative_pointer_manager_v1 (get_relative_pointer) over
//     libwayland-client.so.0 using a dedicated wl_event_queue (zero raw
//     wl_display_roundtrip on Qt's queue) and QEvent::PlatformSurface
//     detach/re-acquire across wl_surface destruction/recreation.
//   - X11: XGrabPointer confine + XInput2 XI_RawMotion via dlopen(libXi.so.6)
//     (zero HiDPI fractional cursor-warp spin), with warp fallback only if
//     libXi.so.6 is absent.
// Zero compile-time dependency on wayland-protocols, libX11, or libXi headers.

#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>

class QWindow;

namespace dish::source {

// Converts Wayland 24.8 signed fixed-point (wl_fixed_t) to double pixels.
constexpr double wlFixedToDouble(std::int32_t fixed) noexcept {
    return static_cast<double>(fixed) / 256.0;
}

// Converts XInput2 FP3232 (signed 32-bit integral + unsigned 32-bit frac) to double.
constexpr double xiFp3232ToDouble(std::int32_t integral, std::uint32_t frac) noexcept {
    return static_cast<double>(integral) + (static_cast<double>(frac) / 4294967296.0);
}

// Parses an XCB xcb_input_raw_motion_event_t buffer (including XCB's 4-byte
// full_sequence at offset 32) and extracts unaccelerated relative X/Y deltas
// for axes 0 and 1. Pure and unit-testable without a live X server.
bool parseXInput2RawMotionDelta(const std::uint8_t* xcbEventBytes, std::size_t maxBytes,
                                std::uint8_t xiOpcode, double& outDx, double& outDy) noexcept;

// Sub-pixel residual accumulator for fractional Wayland / XInput2 relative
// deltas so slow mouse movement never truncates to 0 and fractional HiDPI
// scales never induce warp feedback spin.
struct RelativeMotionAccumulator {
    double remX = 0.0;
    double remY = 0.0;

    void reset() noexcept {
        remX = 0.0;
        remY = 0.0;
    }

    bool accumulate(double dx, double dy, int& outDx, int& outDy) noexcept {
        remX += dx;
        remY += dy;
        outDx = static_cast<int>(std::trunc(remX));
        outDy = static_cast<int>(std::trunc(remY));
        remX -= static_cast<double>(outDx);
        remY -= static_cast<double>(outDy);
        return outDx != 0 || outDy != 0;
    }
};

class LinuxPointerLock final : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT

  public:
    using RelativeDeltaFn = std::function<void(int dx, int dy)>;

    explicit LinuxPointerLock(QObject* parent = nullptr);
    ~LinuxPointerLock() override;

    LinuxPointerLock(const LinuxPointerLock&) = delete;
    LinuxPointerLock& operator=(const LinuxPointerLock&) = delete;

    void setRelativeDeltaHandler(RelativeDeltaFn fn) { onDelta_ = std::move(fn); }

    // Acquires pointer lock on `window`. Returns true when native lock/grab is
    // active (Wayland locked_pointer + relative_pointer or X11 XGrabPointer).
    bool acquire(QWindow* window);
    void release();

    bool isLocked() const noexcept { return locked_; }
    bool isUsingXInput2() const noexcept { return usingXInput2_; }
    bool hasWaylandProxies() const noexcept {
        return wlLockedPointer_ != nullptr || wlRelativePointer_ != nullptr;
    }
    bool pendingWaylandReacquire() const noexcept { return reacquireOnSurfaceCreated_; }
    QWindow* lockedWindow() const noexcept { return window_; }

    // Exposed for deterministic Wayland surface-lifecycle unit tests.
    void handlePlatformSurfaceLifecycle(bool aboutToBeDestroyed);

    // QAbstractNativeEventFilter override for X11 XInput2 XI_RawMotion events.
    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

  Q_SIGNALS:
    void lockedChanged(bool locked);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    bool acquireWayland(QWindow* window);
    void releaseWayland();
    bool acquireX11(QWindow* window);
    void releaseX11();
    bool enableXInput2RawMotion(void* display);
    void disableXInput2RawMotion(void* display);
    void handleWaylandRelativeMotion(std::int32_t dxUnaccel, std::int32_t dyUnaccel) noexcept;
    void handleWaylandUnlocked() noexcept;

    static void onWlLocked(void* data, void* proxy) noexcept;
    static void onWlUnlocked(void* data, void* proxy) noexcept;
    static void onWlRelativeMotion(void* data, void* proxy, std::uint32_t utimeHi,
                                   std::uint32_t utimeLo, std::int32_t dx, std::int32_t dy,
                                   std::int32_t dxUnaccel, std::int32_t dyUnaccel) noexcept;

    RelativeDeltaFn onDelta_;
    QWindow* window_ = nullptr;
    bool locked_ = false;
    bool usingWayland_ = false;
    bool usingX11_ = false;
    bool usingXInput2_ = false;
    bool nativeFilterInstalled_ = false;
    bool reacquireOnSurfaceCreated_ = false;
    bool ignoreNextWarp_ = false;
    std::uint8_t xiOpcode_ = 0U;
    RelativeMotionAccumulator accum_{};

    // Wayland proxies (owned while locked)
    void* wlDisplay_ = nullptr;
    void* wlLockedPointer_ = nullptr;
    void* wlRelativePointer_ = nullptr;

    // X11 Display* (borrowed from QX11Application while locked)
    void* x11Display_ = nullptr;
};

} // namespace dish::source
