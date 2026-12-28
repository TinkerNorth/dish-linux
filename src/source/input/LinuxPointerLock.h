// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen Linux pointer lock + relative mouse capture for FPS / 3D
// desktop streaming:
//   - Wayland: zwp_pointer_constraints_v1 (lock_pointer) +
//     zwp_relative_pointer_manager_v1 (get_relative_pointer) over
//     libwayland-client.so.0 using Qt's live wl_display*, wl_surface*, and
//     wl_pointer*.
//   - X11: XGrabPointer confine + center warp fallback over libX11.so.6.
// Zero compile-time dependency on wayland-protocols or libX11 headers.

#pragma once

#include <QObject>

#include <cmath>
#include <cstdint>
#include <functional>

class QWindow;

namespace dish::source::input {

// Converts Wayland 24.8 signed fixed-point (wl_fixed_t) to double pixels.
constexpr double wlFixedToDouble(std::int32_t fixed) noexcept {
    return static_cast<double>(fixed) / 256.0;
}

// Sub-pixel residual accumulator for fractional Wayland relative_motion deltas
// so slow mouse movement never truncates to 0.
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

class LinuxPointerLock final : public QObject {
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
    QWindow* lockedWindow() const noexcept { return window_; }

  Q_SIGNALS:
    void lockedChanged(bool locked);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    bool acquireWayland(QWindow* window);
    void releaseWayland();
    bool acquireX11(QWindow* window);
    void releaseX11();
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
    bool ignoreNextWarp_ = false;
    RelativeMotionAccumulator accum_{};

    // Wayland proxies (owned while locked)
    void* wlDisplay_ = nullptr;
    void* wlLockedPointer_ = nullptr;
    void* wlRelativePointer_ = nullptr;

    // X11 Display* (borrowed from QX11Application while locked)
    void* x11Display_ = nullptr;
};

} // namespace dish::source::input
