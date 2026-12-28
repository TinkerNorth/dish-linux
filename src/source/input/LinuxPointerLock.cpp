// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/input/LinuxPointerLock.h"

#include "source/screen/WaylandVideoHints.h"

#include <QCoreApplication>
#include <QCursor>
#include <QEvent>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPoint>
#include <QWindow>
#include <QtGlobal>

#if defined(Q_OS_LINUX)
#include <QtGui/qguiapplication_platform.h>
#endif

#include <dlfcn.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace dish::source::input {

namespace {

// Minimal ABI-compatible mirror of <wayland-util.h> wl_message / wl_interface.
struct WlMessage {
    const char* name;
    const char* signature;
    const struct WlInterface** types;
};

struct WlInterface {
    const char* name;
    int version;
    int methodCount;
    const WlMessage* methods;
    int eventCount;
    const WlMessage* events;
};

constexpr std::uint32_t kWlMarshalFlagDestroy = 1U;
constexpr std::uint32_t kPointerConstraintsLockPointer = 1U;
constexpr std::uint32_t kPointerConstraintsLifetimePersistent = 2U;
constexpr std::uint32_t kLockedPointerDestroy = 0U;
constexpr std::uint32_t kRelativeMgrGetRelativePointer = 1U;
constexpr std::uint32_t kRelativePointerDestroy = 0U;

extern const WlInterface kZwpLockedPointerV1Interface;
extern const WlInterface kZwpPointerConstraintsV1Interface;
extern const WlInterface kZwpRelativePointerV1Interface;
extern const WlInterface kZwpRelativePointerManagerV1Interface;

const WlInterface* kNullTypes6[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
const WlInterface* kLockPointerTypes[5] = {&kZwpLockedPointerV1Interface, nullptr, nullptr, nullptr,
                                           nullptr};
const WlInterface* kGetRelativeTypes[2] = {&kZwpRelativePointerV1Interface, nullptr};

const WlMessage kLockedPointerRequests[3] = {
    {"destroy", "", kNullTypes6},
    {"set_cursor_position_hint", "ff", kNullTypes6},
    {"set_region", "?o", kNullTypes6},
};

const WlMessage kLockedPointerEvents[2] = {
    {"locked", "", kNullTypes6},
    {"unlocked", "", kNullTypes6},
};

const WlInterface kZwpLockedPointerV1Interface = {
    "zwp_locked_pointer_v1", 1, 3, kLockedPointerRequests, 2, kLockedPointerEvents,
};

const WlMessage kPointerConstraintsRequests[3] = {
    {"destroy", "", kNullTypes6},
    {"lock_pointer", "noo?ou", kLockPointerTypes},
    {"confine_pointer", "noo?ou", kNullTypes6},
};

const WlInterface kZwpPointerConstraintsV1Interface = {
    "zwp_pointer_constraints_v1", 1, 3, kPointerConstraintsRequests, 0, nullptr,
};

const WlMessage kRelativePointerRequests[1] = {
    {"destroy", "", kNullTypes6},
};

const WlMessage kRelativePointerEvents[1] = {
    {"relative_motion", "uuffff", kNullTypes6},
};

const WlInterface kZwpRelativePointerV1Interface = {
    "zwp_relative_pointer_v1", 1, 1, kRelativePointerRequests, 1, kRelativePointerEvents,
};

const WlMessage kRelativeManagerRequests[2] = {
    {"destroy", "", kNullTypes6},
    {"get_relative_pointer", "no", kGetRelativeTypes},
};

const WlInterface kZwpRelativePointerManagerV1Interface = {
    "zwp_relative_pointer_manager_v1", 1, 2, kRelativeManagerRequests, 0, nullptr,
};

struct WaylandLockApi {
    using DisplayRoundtripFn = int (*)(void*);
    using DisplayFlushFn = int (*)(void*);
    using ProxyMarshalFlagsFn = void* (*)(void*, std::uint32_t, const WlInterface*, std::uint32_t,
                                          std::uint32_t, ...);
    using ProxyAddListenerFn = int (*)(void*, void (**)(), void*);
    using ProxyDestroyFn = void (*)(void*);
    using ProxyGetVersionFn = std::uint32_t (*)(void*);

    DisplayRoundtripFn displayRoundtrip = nullptr;
    DisplayFlushFn displayFlush = nullptr;
    ProxyMarshalFlagsFn proxyMarshalFlags = nullptr;
    ProxyAddListenerFn proxyAddListener = nullptr;
    ProxyDestroyFn proxyDestroy = nullptr;
    ProxyGetVersionFn proxyGetVersion = nullptr;
    const WlInterface* registryInterface = nullptr;
    bool loaded = false;
};

template <typename Fn> bool loadSym(void* handle, const char* name, Fn& out) noexcept {
    void* sym = ::dlsym(handle, name);
    if (sym == nullptr) { return false; }
    out = reinterpret_cast<Fn>(reinterpret_cast<std::uintptr_t>(sym));
    return true;
}

const WaylandLockApi& wlLockApi() noexcept {
    static std::once_flag once;
    static WaylandLockApi api;
    std::call_once(once, []() noexcept {
        void* lib = ::dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
        if (lib == nullptr) { return; }
        const bool ok = loadSym(lib, "wl_display_roundtrip", api.displayRoundtrip) &&
                        loadSym(lib, "wl_display_flush", api.displayFlush) &&
                        loadSym(lib, "wl_proxy_marshal_flags", api.proxyMarshalFlags) &&
                        loadSym(lib, "wl_proxy_add_listener", api.proxyAddListener) &&
                        loadSym(lib, "wl_proxy_destroy", api.proxyDestroy) &&
                        loadSym(lib, "wl_proxy_get_version", api.proxyGetVersion);
        api.registryInterface =
            static_cast<const WlInterface*>(::dlsym(lib, "wl_registry_interface"));
        api.loaded = ok && api.registryInterface != nullptr;
    });
    return api;
}

struct WaylandPointerGlobals {
    void* display = nullptr;
    void* registry = nullptr;
    void* pointerConstraints = nullptr;
    void* relativePointerMgr = nullptr;

    void reset(const WaylandLockApi& api) noexcept {
        if (pointerConstraints != nullptr) {
            api.proxyMarshalFlags(pointerConstraints, 0U, nullptr,
                                  api.proxyGetVersion(pointerConstraints), kWlMarshalFlagDestroy);
            pointerConstraints = nullptr;
        }
        if (relativePointerMgr != nullptr) {
            api.proxyMarshalFlags(relativePointerMgr, 0U, nullptr,
                                  api.proxyGetVersion(relativePointerMgr), kWlMarshalFlagDestroy);
            relativePointerMgr = nullptr;
        }
        if (registry != nullptr) {
            api.proxyDestroy(registry);
            registry = nullptr;
        }
        display = nullptr;
    }
};

void onPointerRegistryGlobal(void* data, void* registry, std::uint32_t name, const char* interface,
                             std::uint32_t version) noexcept {
    auto* g = static_cast<WaylandPointerGlobals*>(data);
    if (g == nullptr || interface == nullptr) { return; }
    const WaylandLockApi& api = wlLockApi();
    if (std::strcmp(interface, "zwp_pointer_constraints_v1") == 0 &&
        g->pointerConstraints == nullptr && version >= 1U) {
        g->pointerConstraints =
            api.proxyMarshalFlags(registry, 0U, &kZwpPointerConstraintsV1Interface, 1U, 0U, name,
                                  kZwpPointerConstraintsV1Interface.name, 1U, nullptr);
    } else if (std::strcmp(interface, "zwp_relative_pointer_manager_v1") == 0 &&
               g->relativePointerMgr == nullptr && version >= 1U) {
        g->relativePointerMgr =
            api.proxyMarshalFlags(registry, 0U, &kZwpRelativePointerManagerV1Interface, 1U, 0U,
                                  name, kZwpRelativePointerManagerV1Interface.name, 1U, nullptr);
    }
}

void onPointerRegistryRemove(void*, void*, std::uint32_t) noexcept {}

WaylandPointerGlobals* ensurePointerGlobals(void* display) noexcept {
    if (display == nullptr) { return nullptr; }
    const WaylandLockApi& api = wlLockApi();
    if (!api.loaded) { return nullptr; }

    static WaylandPointerGlobals sGlobals;
    if (sGlobals.display == display) { return &sGlobals; }
    if (sGlobals.display != nullptr) { sGlobals.reset(api); }

    sGlobals.display = display;
    sGlobals.registry = api.proxyMarshalFlags(display, 1U, api.registryInterface, 1U, 0U, nullptr);
    if (sGlobals.registry == nullptr) {
        sGlobals.display = nullptr;
        return nullptr;
    }
    using VoidFn = void (*)();
    static std::array<VoidFn, 2> kRegListener{
        reinterpret_cast<VoidFn>(&onPointerRegistryGlobal),
        reinterpret_cast<VoidFn>(&onPointerRegistryRemove),
    };
    api.proxyAddListener(sGlobals.registry, kRegListener.data(), &sGlobals);
    api.displayRoundtrip(display);
    return &sGlobals;
}

void* qtWaylandPointer() noexcept {
#if defined(Q_OS_LINUX) && QT_CONFIG(wayland)
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance()); app != nullptr) {
        if (auto* wlApp = app->nativeInterface<QNativeInterface::QWaylandApplication>();
            wlApp != nullptr) {
            return wlApp->pointer();
        }
    }
#endif
    return nullptr;
}

// Runtime-dlopen X11 pointer grab fallback (zero compile-time X11 headers).
struct X11LockApi {
    using GrabPointerFn = int (*)(void*, unsigned long, int, unsigned int, int, int, unsigned long,
                                  unsigned long, unsigned long);
    using UngrabPointerFn = int (*)(void*, unsigned long);
    using FlushFn = int (*)(void*);

    GrabPointerFn grabPointer = nullptr;
    UngrabPointerFn ungrabPointer = nullptr;
    FlushFn flush = nullptr;
    bool loaded = false;
};

const X11LockApi& x11LockApi() noexcept {
    static std::once_flag once;
    static X11LockApi api;
    std::call_once(once, []() noexcept {
        void* lib = ::dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
        if (lib == nullptr) { return; }
        api.loaded = loadSym(lib, "XGrabPointer", api.grabPointer) &&
                     loadSym(lib, "XUngrabPointer", api.ungrabPointer) &&
                     loadSym(lib, "XFlush", api.flush);
    });
    return api;
}

void* qtX11Display() noexcept {
#if defined(Q_OS_LINUX) && defined(QT_FEATURE_xcb) && QT_CONFIG(xcb)
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance()); app != nullptr) {
        if (auto* x11App = app->nativeInterface<QNativeInterface::QX11Application>();
            x11App != nullptr) {
            return x11App->display();
        }
    }
#endif
    return nullptr;
}

} // namespace

LinuxPointerLock::LinuxPointerLock(QObject* parent) : QObject(parent) {}

LinuxPointerLock::~LinuxPointerLock() { release(); }

bool LinuxPointerLock::acquire(QWindow* window) {
    if (window == nullptr) { return false; }
    if (locked_ && window_ == window) { return true; }
    release();

    accum_.reset();
    if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        if (acquireWayland(window)) {
            window_ = window;
            usingWayland_ = true;
            locked_ = true;
            window_->installEventFilter(this);
            window_->setCursor(QCursor(Qt::BlankCursor));
            Q_EMIT lockedChanged(true);
            return true;
        }
        return false;
    }

    if (acquireX11(window)) {
        window_ = window;
        usingX11_ = true;
        locked_ = true;
        window_->installEventFilter(this);
        window_->setCursor(QCursor(Qt::BlankCursor));
        // Center cursor inside window to start relative tracking cleanly.
        const QPoint center = window_->geometry().center();
        ignoreNextWarp_ = true;
        QCursor::setPos(center);
        Q_EMIT lockedChanged(true);
        return true;
    }
    return false;
}

void LinuxPointerLock::release() {
    if (!locked_ && window_ == nullptr) { return; }
    if (window_ != nullptr) {
        window_->removeEventFilter(this);
        window_->unsetCursor();
    }
    if (usingWayland_) { releaseWayland(); }
    if (usingX11_) { releaseX11(); }
    window_ = nullptr;
    usingWayland_ = false;
    usingX11_ = false;
    ignoreNextWarp_ = false;
    accum_.reset();
    if (locked_) {
        locked_ = false;
        Q_EMIT lockedChanged(false);
    }
}

bool LinuxPointerLock::acquireWayland(QWindow* window) {
    const WaylandLockApi& api = wlLockApi();
    if (!api.loaded) { return false; }

    void* display = dish::source::screen::resolveQtWaylandDisplay();
    void* surface = dish::source::screen::resolveQtWaylandSurface(window);
    void* pointer = qtWaylandPointer();
    if (display == nullptr || surface == nullptr || pointer == nullptr) { return false; }

    WaylandPointerGlobals* globals = ensurePointerGlobals(display);
    if (globals == nullptr || globals->pointerConstraints == nullptr ||
        globals->relativePointerMgr == nullptr) {
        return false;
    }

    void* lockedPtr = api.proxyMarshalFlags(
        globals->pointerConstraints, kPointerConstraintsLockPointer, &kZwpLockedPointerV1Interface,
        1U, 0U, nullptr, surface, pointer, nullptr, kPointerConstraintsLifetimePersistent);
    if (lockedPtr == nullptr) { return false; }

    void* relPtr =
        api.proxyMarshalFlags(globals->relativePointerMgr, kRelativeMgrGetRelativePointer,
                              &kZwpRelativePointerV1Interface, 1U, 0U, nullptr, pointer);
    if (relPtr == nullptr) {
        api.proxyMarshalFlags(lockedPtr, kLockedPointerDestroy, nullptr,
                              api.proxyGetVersion(lockedPtr), kWlMarshalFlagDestroy);
        api.displayFlush(display);
        return false;
    }

    using VoidFn = void (*)();
    static std::array<VoidFn, 2> kLockedListener{
        reinterpret_cast<VoidFn>(&LinuxPointerLock::onWlLocked),
        reinterpret_cast<VoidFn>(&LinuxPointerLock::onWlUnlocked),
    };
    static std::array<VoidFn, 1> kRelListener{
        reinterpret_cast<VoidFn>(&LinuxPointerLock::onWlRelativeMotion),
    };
    api.proxyAddListener(lockedPtr, kLockedListener.data(), this);
    api.proxyAddListener(relPtr, kRelListener.data(), this);
    api.displayFlush(display);

    wlDisplay_ = display;
    wlLockedPointer_ = lockedPtr;
    wlRelativePointer_ = relPtr;
    return true;
}

void LinuxPointerLock::releaseWayland() {
    const WaylandLockApi& api = wlLockApi();
    if (api.loaded) {
        if (wlRelativePointer_ != nullptr) {
            api.proxyMarshalFlags(wlRelativePointer_, kRelativePointerDestroy, nullptr,
                                  api.proxyGetVersion(wlRelativePointer_), kWlMarshalFlagDestroy);
        }
        if (wlLockedPointer_ != nullptr) {
            api.proxyMarshalFlags(wlLockedPointer_, kLockedPointerDestroy, nullptr,
                                  api.proxyGetVersion(wlLockedPointer_), kWlMarshalFlagDestroy);
        }
        if (wlDisplay_ != nullptr) { api.displayFlush(wlDisplay_); }
    }
    wlRelativePointer_ = nullptr;
    wlLockedPointer_ = nullptr;
    wlDisplay_ = nullptr;
}

bool LinuxPointerLock::acquireX11(QWindow* window) {
    const X11LockApi& api = x11LockApi();
    if (!api.loaded) { return false; }
    void* dpy = qtX11Display();
    if (dpy == nullptr) { return false; }
    const auto wid = static_cast<unsigned long>(window->winId());
    if (wid == 0UL) { return false; }

    // ButtonPressMask | ButtonReleaseMask | PointerMotionMask = 0x4C, GrabModeAsync = 1.
    constexpr unsigned int kEventMask = (1U << 2U) | (1U << 3U) | (1U << 6U);
    constexpr int kGrabModeAsync = 1;
    constexpr int kGrabSuccess = 0;
    const int rc =
        api.grabPointer(dpy, wid, 1, kEventMask, kGrabModeAsync, kGrabModeAsync, wid, 0UL, 0UL);
    if (rc != kGrabSuccess) { return false; }
    api.flush(dpy);
    x11Display_ = dpy;
    return true;
}

void LinuxPointerLock::releaseX11() {
    const X11LockApi& api = x11LockApi();
    if (api.loaded && x11Display_ != nullptr) {
        api.ungrabPointer(x11Display_, 0UL);
        api.flush(x11Display_);
    }
    x11Display_ = nullptr;
}

bool LinuxPointerLock::eventFilter(QObject* watched, QEvent* event) {
    if (!locked_ || watched != window_ || event == nullptr) {
        return QObject::eventFilter(watched, event);
    }
    if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide) {
        release();
        return false;
    }
    if (usingX11_ && event->type() == QEvent::MouseMove) {
        const auto* me = static_cast<const QMouseEvent*>(event);
        const QPoint center = window_->geometry().center();
        const QPoint globalPos = me->globalPosition().toPoint();
        if (ignoreNextWarp_ && globalPos == center) {
            ignoreNextWarp_ = false;
            return true;
        }
        ignoreNextWarp_ = false;
        const int dx = globalPos.x() - center.x();
        const int dy = globalPos.y() - center.y();
        if (dx != 0 || dy != 0) {
            ignoreNextWarp_ = true;
            QCursor::setPos(center);
            if (onDelta_) { onDelta_(dx, dy); }
        }
        return true;
    }
    return QObject::eventFilter(watched, event);
}

void LinuxPointerLock::handleWaylandRelativeMotion(std::int32_t dxUnaccel,
                                                   std::int32_t dyUnaccel) noexcept {
    if (!locked_) { return; }
    int outDx = 0;
    int outDy = 0;
    if (accum_.accumulate(wlFixedToDouble(dxUnaccel), wlFixedToDouble(dyUnaccel), outDx, outDy)) {
        if (onDelta_) { onDelta_(outDx, outDy); }
    }
}

void LinuxPointerLock::handleWaylandUnlocked() noexcept {
    // Compositor revoked pointer lock (e.g. Alt+Tab / Super overlay).
    release();
}

void LinuxPointerLock::onWlLocked(void*, void*) noexcept {}

void LinuxPointerLock::onWlUnlocked(void* data, void*) noexcept {
    if (auto* self = static_cast<LinuxPointerLock*>(data)) { self->handleWaylandUnlocked(); }
}

void LinuxPointerLock::onWlRelativeMotion(void* data, void*, std::uint32_t, std::uint32_t,
                                          std::int32_t, std::int32_t, std::int32_t dxUnaccel,
                                          std::int32_t dyUnaccel) noexcept {
    if (auto* self = static_cast<LinuxPointerLock*>(data)) {
        self->handleWaylandRelativeMotion(dxUnaccel, dyUnaccel);
    }
}

} // namespace dish::source::input
