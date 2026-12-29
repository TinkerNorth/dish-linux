// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/input/LinuxPointerLock.h"

#include "source/screen/WaylandVideoHints.h"

#include <QCoreApplication>
#include <QCursor>
#include <QEvent>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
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

namespace dish::source {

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

// XCB GenericEvent / XInput2 XI_RawMotion wire constants.
constexpr std::uint8_t kXcbGeGeneric = 35U;
constexpr std::uint16_t kXiRawMotion = 17U;
constexpr int kXiAllMasterDevices = 1;
constexpr std::size_t kXcbGeHeaderBytes = 36U; // Includes XCB's 4-byte full_sequence at offset 32.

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
    using DisplayCreateQueueFn = void* (*)(void*);
    using DisplayRoundtripQueueFn = int (*)(void*, void*);
    using EventQueueDestroyFn = void (*)(void*);
    using DisplayFlushFn = int (*)(void*);
    using ProxyMarshalFlagsFn = void* (*)(void*, std::uint32_t, const WlInterface*, std::uint32_t,
                                          std::uint32_t, ...);
    using ProxyAddListenerFn = int (*)(void*, void (**)(), void*);
    using ProxyDestroyFn = void (*)(void*);
    using ProxyGetVersionFn = std::uint32_t (*)(void*);
    using ProxyCreateWrapperFn = void* (*)(void*);
    using ProxyWrapperDestroyFn = void (*)(void*);
    using ProxySetQueueFn = void (*)(void*, void*);

    DisplayRoundtripFn displayRoundtrip = nullptr;
    DisplayCreateQueueFn displayCreateQueue = nullptr;
    DisplayRoundtripQueueFn displayRoundtripQueue = nullptr;
    EventQueueDestroyFn eventQueueDestroy = nullptr;
    DisplayFlushFn displayFlush = nullptr;
    ProxyMarshalFlagsFn proxyMarshalFlags = nullptr;
    ProxyAddListenerFn proxyAddListener = nullptr;
    ProxyDestroyFn proxyDestroy = nullptr;
    ProxyGetVersionFn proxyGetVersion = nullptr;
    ProxyCreateWrapperFn proxyCreateWrapper = nullptr;
    ProxyWrapperDestroyFn proxyWrapperDestroy = nullptr;
    ProxySetQueueFn proxySetQueue = nullptr;
    const WlInterface* registryInterface = nullptr;
    bool loaded = false;

    bool hasPrivateQueue() const noexcept {
        return displayCreateQueue != nullptr && displayRoundtripQueue != nullptr &&
               eventQueueDestroy != nullptr && proxyCreateWrapper != nullptr &&
               proxyWrapperDestroy != nullptr && proxySetQueue != nullptr;
    }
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
        static_cast<void>(loadSym(lib, "wl_display_create_queue", api.displayCreateQueue));
        static_cast<void>(loadSym(lib, "wl_display_roundtrip_queue", api.displayRoundtripQueue));
        static_cast<void>(loadSym(lib, "wl_event_queue_destroy", api.eventQueueDestroy));
        static_cast<void>(loadSym(lib, "wl_proxy_create_wrapper", api.proxyCreateWrapper));
        static_cast<void>(loadSym(lib, "wl_proxy_wrapper_destroy", api.proxyWrapperDestroy));
        static_cast<void>(loadSym(lib, "wl_proxy_set_queue", api.proxySetQueue));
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

// DESK-EDGE-22: bind pointer globals strictly on a dedicated wl_event_queue so
// we never run raw wl_display_roundtrip() on Qt's default queue.
WaylandPointerGlobals* ensurePointerGlobals(void* display) noexcept {
    if (display == nullptr) { return nullptr; }
    const WaylandLockApi& api = wlLockApi();
    if (!api.loaded) { return nullptr; }

    static WaylandPointerGlobals sGlobals;
    if (sGlobals.display == display) { return &sGlobals; }
    if (sGlobals.display != nullptr) { sGlobals.reset(api); }

    sGlobals.display = display;

    void* queue = api.hasPrivateQueue() ? api.displayCreateQueue(display) : nullptr;
    void* dpyTarget = display;
    void* dpyWrapper = nullptr;
    if (queue != nullptr) {
        dpyWrapper = api.proxyCreateWrapper(display);
        if (dpyWrapper != nullptr) {
            api.proxySetQueue(dpyWrapper, queue);
            dpyTarget = dpyWrapper;
        } else {
            api.eventQueueDestroy(queue);
            queue = nullptr;
        }
    }

    sGlobals.registry =
        api.proxyMarshalFlags(dpyTarget, 1U, api.registryInterface, 1U, 0U, nullptr);
    if (sGlobals.registry == nullptr) {
        if (dpyWrapper != nullptr) { api.proxyWrapperDestroy(dpyWrapper); }
        if (queue != nullptr) { api.eventQueueDestroy(queue); }
        sGlobals.display = nullptr;
        return nullptr;
    }
    using VoidFn = void (*)();
    static std::array<VoidFn, 2> kRegListener{
        reinterpret_cast<VoidFn>(&onPointerRegistryGlobal),
        reinterpret_cast<VoidFn>(&onPointerRegistryRemove),
    };
    api.proxyAddListener(sGlobals.registry, kRegListener.data(), &sGlobals);
    if (queue != nullptr) {
        api.displayRoundtripQueue(display, queue);
        if (sGlobals.pointerConstraints != nullptr) {
            api.proxySetQueue(sGlobals.pointerConstraints, nullptr);
        }
        if (sGlobals.relativePointerMgr != nullptr) {
            api.proxySetQueue(sGlobals.relativePointerMgr, nullptr);
        }
        api.proxyDestroy(sGlobals.registry);
        sGlobals.registry = nullptr;
        api.proxyWrapperDestroy(dpyWrapper);
        api.eventQueueDestroy(queue);
    } else {
        api.displayRoundtrip(display);
    }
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

// Runtime-dlopen X11 + XInput2 pointer grab & XI_RawMotion API (zero compile-time X11/Xi headers).
struct XiEventMaskLayout {
    int deviceid = 0;
    int maskLen = 0;
    unsigned char* mask = nullptr;
};

struct X11LockApi {
    using GrabPointerFn = int (*)(void*, unsigned long, int, unsigned int, int, int, unsigned long,
                                  unsigned long, unsigned long);
    using UngrabPointerFn = int (*)(void*, unsigned long);
    using FlushFn = int (*)(void*);
    using QueryExtensionFn = int (*)(void*, const char*, int*, int*, int*);
    using DefaultRootWindowFn = unsigned long (*)(void*);
    using XiQueryVersionFn = int (*)(void*, int*, int*);
    using XiSelectEventsFn = int (*)(void*, unsigned long, XiEventMaskLayout*, int);

    GrabPointerFn grabPointer = nullptr;
    UngrabPointerFn ungrabPointer = nullptr;
    FlushFn flush = nullptr;
    QueryExtensionFn queryExtension = nullptr;
    DefaultRootWindowFn defaultRootWindow = nullptr;
    XiQueryVersionFn xiQueryVersion = nullptr;
    XiSelectEventsFn xiSelectEvents = nullptr;
    bool loaded = false;
    bool xinput2Loaded = false;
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
        const bool hasExtSyms = loadSym(lib, "XQueryExtension", api.queryExtension) &&
                                loadSym(lib, "XDefaultRootWindow", api.defaultRootWindow);
        if (api.loaded && hasExtSyms) {
            void* xiLib = ::dlopen("libXi.so.6", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
            if (xiLib != nullptr) {
                api.xinput2Loaded = loadSym(xiLib, "XIQueryVersion", api.xiQueryVersion) &&
                                    loadSym(xiLib, "XISelectEvents", api.xiSelectEvents);
            }
        }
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

std::uint16_t readLe16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) |
                                      (static_cast<std::uint16_t>(p[1]) << 8U));
}

std::uint32_t readLe32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8U) |
           (static_cast<std::uint32_t>(p[2]) << 16U) | (static_cast<std::uint32_t>(p[3]) << 24U);
}

} // namespace

bool parseXInput2RawMotionDelta(const std::uint8_t* xcbEventBytes, std::size_t maxBytes,
                                std::uint8_t xiOpcode, double& outDx, double& outDy) noexcept {
    outDx = 0.0;
    outDy = 0.0;
    if (xcbEventBytes == nullptr || maxBytes < kXcbGeHeaderBytes) { return false; }

    const auto responseType = static_cast<std::uint8_t>(xcbEventBytes[0] & 0x7FU);
    const std::uint8_t extension = xcbEventBytes[1];
    const std::uint32_t extraWords = readLe32(xcbEventBytes + 4);
    const std::uint16_t eventType = readLe16(xcbEventBytes + 8);
    if (responseType != kXcbGeGeneric || extension != xiOpcode || eventType != kXiRawMotion) {
        return false;
    }

    const std::size_t totalEventBytes =
        kXcbGeHeaderBytes + (static_cast<std::size_t>(extraWords) * 4U);
    const std::size_t availableBytes = std::min(maxBytes, totalEventBytes);
    const std::uint16_t valuatorsLenWords = readLe16(xcbEventBytes + 22);
    const std::size_t maskBytes = static_cast<std::size_t>(valuatorsLenWords) * 4U;
    if (valuatorsLenWords == 0U || kXcbGeHeaderBytes + maskBytes > availableBytes) { return false; }

    const std::uint8_t* mask = xcbEventBytes + kXcbGeHeaderBytes;
    std::size_t activeValuators = 0U;
    for (std::size_t b = 0U; b < maskBytes; ++b) {
        std::uint8_t byte = mask[b];
        while (byte != 0U) {
            activeValuators += static_cast<std::size_t>(byte & 1U);
            byte = static_cast<std::uint8_t>(byte >> 1U);
        }
    }
    if (activeValuators == 0U) { return false; }

    const bool hasX = (mask[0] & 0x01U) != 0U;
    const bool hasY = (mask[0] & 0x02U) != 0U;
    if (!hasX && !hasY) { return false; }

    const std::size_t axisOffset = kXcbGeHeaderBytes + maskBytes;
    const std::size_t oneArrayBytes = activeValuators * 8U;
    if (axisOffset + oneArrayBytes > availableBytes) { return false; }

    // Prefer axisvalues_raw (unaccelerated device deltas) when present; fall
    // back to axisvalues if a synthetic/legacy stream omits the second array.
    const std::size_t rawOffset = (axisOffset + (2U * oneArrayBytes) <= availableBytes)
                                      ? (axisOffset + oneArrayBytes)
                                      : axisOffset;

    std::size_t idx = 0U;
    if (hasX) {
        const std::uint8_t* fp = xcbEventBytes + rawOffset + (idx * 8U);
        const auto integral = static_cast<std::int32_t>(readLe32(fp));
        const std::uint32_t frac = readLe32(fp + 4);
        outDx = xiFp3232ToDouble(integral, frac);
        ++idx;
    }
    if (hasY) {
        const std::uint8_t* fp = xcbEventBytes + rawOffset + (idx * 8U);
        const auto integral = static_cast<std::int32_t>(readLe32(fp));
        const std::uint32_t frac = readLe32(fp + 4);
        outDy = xiFp3232ToDouble(integral, frac);
    }
    return true;
}

LinuxPointerLock::LinuxPointerLock(QObject* parent) : QObject(parent) {}

LinuxPointerLock::~LinuxPointerLock() { release(); }

bool LinuxPointerLock::acquire(QWindow* window) {
    if (window == nullptr) { return false; }
    if (locked_ && window_ == window) { return true; }
    release();

    accum_.reset();
    reacquireOnSurfaceCreated_ = false;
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
        if (!usingXInput2_) {
            // Legacy warp fallback only when XInput2 XI_RawMotion is unavailable.
            const QPoint center = window_->geometry().center();
            ignoreNextWarp_ = true;
            QCursor::setPos(center);
        }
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
    usingXInput2_ = false;
    reacquireOnSurfaceCreated_ = false;
    ignoreNextWarp_ = false;
    accum_.reset();
    if (locked_) {
        locked_ = false;
        Q_EMIT lockedChanged(false);
    }
}

void LinuxPointerLock::handlePlatformSurfaceLifecycle(bool aboutToBeDestroyed) {
    if (!locked_ || !usingWayland_) { return; }
    if (aboutToBeDestroyed) {
        // DESK-EDGE-22: detach zwp_locked_pointer_v1 / zwp_relative_pointer_v1
        // BEFORE Qt destroys the underlying wl_surface*, avoiding compositor
        // use-after-free/protocol errors on fullscreen or monitor transitions.
        releaseWayland();
        reacquireOnSurfaceCreated_ = true;
    } else if (reacquireOnSurfaceCreated_ && window_ != nullptr) {
        reacquireOnSurfaceCreated_ = false;
        if (!acquireWayland(window_)) { release(); }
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

bool LinuxPointerLock::enableXInput2RawMotion(void* display) {
    const X11LockApi& api = x11LockApi();
    if (!api.xinput2Loaded || display == nullptr) { return false; }
    int opcode = 0;
    int firstEvent = 0;
    int firstError = 0;
    if (api.queryExtension(display, "XInputExtension", &opcode, &firstEvent, &firstError) == 0 ||
        opcode <= 0 || opcode > 255) {
        return false;
    }
    int major = 2;
    int minor = 0;
    if (api.xiQueryVersion(display, &major, &minor) != 0 || major < 2) { return false; }

    std::array<unsigned char, 4> maskBytes{};
    maskBytes[kXiRawMotion / 8U] = static_cast<unsigned char>(1U << (kXiRawMotion % 8U));
    XiEventMaskLayout evMask{kXiAllMasterDevices, static_cast<int>(maskBytes.size()),
                             maskBytes.data()};
    const unsigned long rootWin = api.defaultRootWindow(display);
    if (api.xiSelectEvents(display, rootWin, &evMask, 1) != 0) { return false; }
    api.flush(display);

    xiOpcode_ = static_cast<std::uint8_t>(opcode);
    if (auto* app = QCoreApplication::instance(); app != nullptr && !nativeFilterInstalled_) {
        app->installNativeEventFilter(this);
        nativeFilterInstalled_ = true;
    }
    usingXInput2_ = true;
    return true;
}

void LinuxPointerLock::disableXInput2RawMotion(void* display) {
    if (nativeFilterInstalled_) {
        if (auto* app = QCoreApplication::instance(); app != nullptr) {
            app->removeNativeEventFilter(this);
        }
        nativeFilterInstalled_ = false;
    }
    if (usingXInput2_ && display != nullptr) {
        const X11LockApi& api = x11LockApi();
        if (api.xinput2Loaded) {
            std::array<unsigned char, 4> emptyMask{};
            XiEventMaskLayout evMask{kXiAllMasterDevices, static_cast<int>(emptyMask.size()),
                                     emptyMask.data()};
            const unsigned long rootWin = api.defaultRootWindow(display);
            static_cast<void>(api.xiSelectEvents(display, rootWin, &evMask, 1));
            api.flush(display);
        }
    }
    usingXInput2_ = false;
    xiOpcode_ = 0U;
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
    // Prefer XInput2 XI_RawMotion for HiDPI-exact, warp-free relative mouse deltas.
    static_cast<void>(enableXInput2RawMotion(dpy));
    return true;
}

void LinuxPointerLock::releaseX11() {
    disableXInput2RawMotion(x11Display_);
    const X11LockApi& api = x11LockApi();
    if (api.loaded && x11Display_ != nullptr) {
        api.ungrabPointer(x11Display_, 0UL);
        api.flush(x11Display_);
    }
    x11Display_ = nullptr;
}

bool LinuxPointerLock::nativeEventFilter(const QByteArray& eventType, void* message,
                                         qintptr* /*result*/) {
    if (!locked_ || !usingXInput2_ || message == nullptr ||
        eventType != QByteArrayLiteral("xcb_generic_event_t")) {
        return false;
    }
    double dx = 0.0;
    double dy = 0.0;
    constexpr std::size_t kMaxXcbEventScanBytes = 4096U;
    if (parseXInput2RawMotionDelta(static_cast<const std::uint8_t*>(message), kMaxXcbEventScanBytes,
                                   xiOpcode_, dx, dy)) {
        int outDx = 0;
        int outDy = 0;
        if (accum_.accumulate(dx, dy, outDx, outDy) && onDelta_) { onDelta_(outDx, outDy); }
    }
    return false;
}

bool LinuxPointerLock::eventFilter(QObject* watched, QEvent* event) {
    if (!locked_ || watched != window_ || event == nullptr) {
        return QObject::eventFilter(watched, event);
    }
    if (event->type() == QEvent::PlatformSurface && usingWayland_) {
        const auto* pse = static_cast<const QPlatformSurfaceEvent*>(event);
        if (pse->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
            handlePlatformSurfaceLifecycle(true);
        } else if (pse->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
            handlePlatformSurfaceLifecycle(false);
        }
        return false;
    }
    if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide) {
        release();
        return false;
    }
    if (usingX11_ && !usingXInput2_ && event->type() == QEvent::MouseMove) {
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

} // namespace dish::source
