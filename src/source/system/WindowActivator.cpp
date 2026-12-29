// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/WindowActivator.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QWindow>
#include <QtGlobal>

#if defined(Q_OS_LINUX)
#include <QtGui/qguiapplication_platform.h>
#endif
#if defined(DISH_HAS_QT_GUI_PRIVATE)
#include <qpa/qplatformnativeinterface.h>
#if QT_CONFIG(wayland)
#include <qpa/qplatformwindow_p.h>
#endif
#endif

#include <cstdint>
#include <cstring>

#if defined(__linux__)
#include <dlfcn.h>
#endif

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishActivate, "dish.activate")

#if defined(__linux__) && defined(QT_FEATURE_wayland) && QT_CONFIG(wayland) &&                     \
    QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)

struct WlInterface;
struct WlMessage {
    const char* name;
    const char* signature;
    const WlInterface** types;
};
struct WlInterface {
    const char* name;
    int version;
    int methodCount;
    const WlMessage* methods;
    int eventCount;
    const WlMessage* events;
};

using VoidFn = void (*)();
using WlProxyMarshalFlagsFn = void* (*)(void*, std::uint32_t, const WlInterface*, std::uint32_t,
                                        std::uint32_t, ...);
using WlProxyAddListenerFn = int (*)(void*, VoidFn*, void*);
using WlProxyDestroyFn = void (*)(void*);
using WlDisplayRoundtripFn = int (*)(void*);
using WlDisplayFlushFn = int (*)(void*);

template <typename FnPtr> bool loadSymbol(void* handle, const char* name, FnPtr& out) {
    void* raw = ::dlsym(handle, name);
    if (raw == nullptr) { return false; }
    static_assert(sizeof(FnPtr) == sizeof(void*));
    std::memcpy(static_cast<void*>(&out), static_cast<const void*>(&raw), sizeof(FnPtr));
    return true;
}

struct WaylandClientApi {
    WlProxyMarshalFlagsFn marshalFlags = nullptr;
    WlProxyAddListenerFn addListener = nullptr;
    WlProxyDestroyFn proxyDestroy = nullptr;
    WlDisplayRoundtripFn roundtrip = nullptr;
    WlDisplayFlushFn flush = nullptr;
    const WlInterface* registryInterface = nullptr;
    const WlInterface* surfaceInterface = nullptr;
    bool loaded = false;
};

const WaylandClientApi& waylandApi() {
    static const WaylandClientApi kApi = []() {
        WaylandClientApi api;
        void* handle = ::dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (handle == nullptr) { return api; }
        void* regIface = ::dlsym(handle, "wl_registry_interface");
        void* surfIface = ::dlsym(handle, "wl_surface_interface");
        if (regIface == nullptr || surfIface == nullptr) { return api; }
        api.registryInterface = static_cast<const WlInterface*>(regIface);
        api.surfaceInterface = static_cast<const WlInterface*>(surfIface);
        const bool ok = loadSymbol(handle, "wl_proxy_marshal_flags", api.marshalFlags) &&
                        loadSymbol(handle, "wl_proxy_add_listener", api.addListener) &&
                        loadSymbol(handle, "wl_proxy_destroy", api.proxyDestroy) &&
                        loadSymbol(handle, "wl_display_roundtrip", api.roundtrip) &&
                        loadSymbol(handle, "wl_display_flush", api.flush);
        api.loaded = ok;
        return api;
    }();
    return kApi;
}

struct ActivationGlobalSearch {
    std::uint32_t name = 0;
    bool found = false;
};

void onRegistryGlobal(void* data, void* /*registry*/, std::uint32_t name, const char* interface,
                      std::uint32_t /*version*/) {
    auto* search = static_cast<ActivationGlobalSearch*>(data);
    if (search == nullptr || interface == nullptr) { return; }
    if (std::strcmp(interface, "xdg_activation_v1") == 0) {
        search->name = name;
        search->found = true;
    }
}

void onRegistryGlobalRemove(void* /*data*/, void* /*registry*/, std::uint32_t /*name*/) {}

bool dispatchWaylandActivation(QWindow* window, const QString& activationToken) {
    auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (app == nullptr) { return false; }
    auto* waylandApp = app->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (waylandApp == nullptr) { return false; }
    void* display = waylandApp->display();
    if (display == nullptr) { return false; }
    void* surface = resolveWaylandSurfaceForActivation(window);
    if (surface == nullptr) { return false; }

    const WaylandClientApi& api = waylandApi();
    if (!api.loaded) { return false; }

    // wl_display opcode 1: get_registry(new_id<wl_registry>).
    void* registry =
        api.marshalFlags(display, 1u, api.registryInterface, 1u, 0u, static_cast<void*>(nullptr));
    if (registry == nullptr) { return false; }

    ActivationGlobalSearch search;
    using GlobalFn = void (*)(void*, void*, std::uint32_t, const char*, std::uint32_t);
    using GlobalRemoveFn = void (*)(void*, void*, std::uint32_t);
    VoidFn listener[2] = {nullptr, nullptr};
    const GlobalFn globalFn = &onRegistryGlobal;
    const GlobalRemoveFn removeFn = &onRegistryGlobalRemove;
    static_assert(sizeof(VoidFn) == sizeof(GlobalFn));
    static_assert(sizeof(VoidFn) == sizeof(GlobalRemoveFn));
    std::memcpy(static_cast<void*>(&listener[0]), static_cast<const void*>(&globalFn),
                sizeof(VoidFn));
    std::memcpy(static_cast<void*>(&listener[1]), static_cast<const void*>(&removeFn),
                sizeof(VoidFn));
    if (api.addListener(registry, listener, &search) != 0) {
        api.proxyDestroy(registry);
        return false;
    }
    api.roundtrip(display);

    bool activated = false;
    if (search.found) {
        static const WlInterface* kNoTypes[] = {nullptr};
        const WlInterface* activateTypes[2] = {nullptr, api.surfaceInterface};
        const WlMessage methods[3] = {
            {"destroy", "", kNoTypes},
            {"get_activation_token", "n", kNoTypes},
            {"activate", "so", activateTypes},
        };
        const WlInterface xdgActivationIface = {
            "xdg_activation_v1", 1, 3, methods, 0, nullptr,
        };

        // wl_registry opcode 0: bind(uint name, string interface, uint version, new_id id).
        void* activation =
            api.marshalFlags(registry, 0u, &xdgActivationIface, 1u, 0u, search.name,
                             xdgActivationIface.name, 1u, static_cast<void*>(nullptr));
        if (activation != nullptr) {
            const QByteArray tokenUtf8 = activationToken.toUtf8();
            // xdg_activation_v1 opcode 2: activate(string token, object<wl_surface> surface).
            api.marshalFlags(activation, 2u, nullptr, 1u, 0u, tokenUtf8.constData(), surface);
            // xdg_activation_v1 opcode 0: destroy() with WL_MARSHAL_FLAG_DESTROY (1).
            api.marshalFlags(activation, 0u, nullptr, 1u, 1u);
            api.flush(display);
            activated = true;
        }
    }

    api.proxyDestroy(registry);
    return activated;
}

#else

bool dispatchWaylandActivation(QWindow* /*window*/, const QString& /*activationToken*/) {
    return false;
}

#endif

} // namespace

void* resolveWaylandSurfaceForActivation(QWindow* window) noexcept {
    if (window == nullptr) { return nullptr; }
    if (!QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) { return nullptr; }
#if defined(DISH_HAS_QT_GUI_PRIVATE)
#if QT_CONFIG(wayland)
    if (auto* wlWin = window->nativeInterface<QNativeInterface::Private::QWaylandWindow>();
        wlWin != nullptr) {
        if (void* s = wlWin->surface(); s != nullptr) { return s; }
    }
#endif
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance()); app != nullptr) {
        if (auto* pni = app->platformNativeInterface(); pni != nullptr) {
            return pni->nativeResourceForWindow(QByteArrayLiteral("surface"), window);
        }
    }
#endif
    return nullptr;
}

void activateWindow(QWindow* window, const QString& activationToken) {
    if (window == nullptr) { return; }
    if (window->windowStates().testFlag(Qt::WindowMinimized)) {
        window->showNormal();
    } else {
        window->show();
    }

    if (!activationToken.isEmpty() &&
        QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        if (!dispatchWaylandActivation(window, activationToken)) {
            qCDebug(lcDishActivate)
                << "xdg_activation_v1 unavailable; falling back to requestActivate()";
        }
    }

    window->raise();
    window->requestActivate();
}

} // namespace dish::source
