// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/WaylandVideoHints.h"

#include <QColorSpace>
#include <QGuiApplication>
#include <QSurfaceFormat>
#include <QWindow>
#include <QtGlobal>

#include <dlfcn.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace dish::source::screen {

namespace {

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

struct WlRegistryListener {
    void (*global)(void* data, void* registry, std::uint32_t name, const char* interface,
                   std::uint32_t version);
    void (*globalRemove)(void* data, void* registry, std::uint32_t name);
};

struct WaylandClientApi {
    using DisplayConnectFn = void* (*)(const char*);
    using DisplayDisconnectFn = void (*)(void*);
    using DisplayRoundtripFn = int (*)(void*);
    using ProxyMarshalFlagsFn = void* (*)(void*, std::uint32_t, const WlInterface*, std::uint32_t,
                                          std::uint32_t, ...);
    using ProxyAddListenerFn = int (*)(void*, void (**)(void), void*);
    using ProxyDestroyFn = void (*)(void*);

    DisplayConnectFn displayConnect = nullptr;
    DisplayDisconnectFn displayDisconnect = nullptr;
    DisplayRoundtripFn displayRoundtrip = nullptr;
    ProxyMarshalFlagsFn proxyMarshalFlags = nullptr;
    ProxyAddListenerFn proxyAddListener = nullptr;
    ProxyDestroyFn proxyDestroy = nullptr;
    const WlInterface* registryInterface = nullptr;
    bool loaded = false;
};

template <typename Fn> bool loadWlSym(void* handle, const char* name, Fn& out) noexcept {
    void* sym = ::dlsym(handle, name);
    if (sym == nullptr) { return false; }
    out = reinterpret_cast<Fn>(reinterpret_cast<std::uintptr_t>(sym));
    return true;
}

const WaylandClientApi& wlApi() noexcept {
    static std::once_flag once;
    static WaylandClientApi api;
    std::call_once(once, []() noexcept {
        void* lib = ::dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
        if (lib == nullptr) { return; }
        const bool ok = loadWlSym(lib, "wl_display_connect", api.displayConnect) &&
                        loadWlSym(lib, "wl_display_disconnect", api.displayDisconnect) &&
                        loadWlSym(lib, "wl_display_roundtrip", api.displayRoundtrip) &&
                        loadWlSym(lib, "wl_proxy_marshal_flags", api.proxyMarshalFlags) &&
                        loadWlSym(lib, "wl_proxy_add_listener", api.proxyAddListener) &&
                        loadWlSym(lib, "wl_proxy_destroy", api.proxyDestroy);
        api.registryInterface =
            static_cast<const WlInterface*>(::dlsym(lib, "wl_registry_interface"));
        api.loaded = ok && api.registryInterface != nullptr;
    });
    return api;
}

void onRegistryGlobal(void* data, void* /*registry*/, std::uint32_t /*name*/, const char* interface,
                      std::uint32_t /*version*/) noexcept {
    auto* caps = static_cast<WaylandSurfaceCaps*>(data);
    if (caps == nullptr || interface == nullptr) { return; }
    if (std::strcmp(interface, "wp_tearing_control_manager_v1") == 0) {
        caps->tearingControlSupported = true;
    } else if (std::strcmp(interface, "wp_color_manager_v1") == 0 ||
               std::strcmp(interface, "xx_color_manager_v4") == 0) {
        caps->colorManagementSupported = true;
    } else if (std::strcmp(interface, "wp_presentation") == 0) {
        caps->presentationTimeSupported = true;
    } else if (std::strcmp(interface, "zwp_linux_dmabuf_v1") == 0) {
        caps->linuxDmaBufSupported = true;
    }
}

void onRegistryGlobalRemove(void*, void*, std::uint32_t) noexcept {}

} // namespace

WaylandSurfaceCaps probeWaylandSurfaceCaps() noexcept {
    static std::once_flag once;
    static WaylandSurfaceCaps cached;
    std::call_once(once, []() noexcept {
        const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
        const char* gamescopeDisplay = std::getenv("GAMESCOPE_WAYLAND_DISPLAY");
        const bool hasWaylandEnv = (waylandDisplay != nullptr && waylandDisplay[0] != '\0') ||
                                   (gamescopeDisplay != nullptr && gamescopeDisplay[0] != '\0');
        if (!hasWaylandEnv) { return; }

        const WaylandClientApi& api = wlApi();
        if (!api.loaded) { return; }

        void* dpy = api.displayConnect(nullptr);
        if (dpy == nullptr) { return; }
        cached.isWayland = true;

        // wl_display opcode 1 == get_registry.
        void* reg = api.proxyMarshalFlags(dpy, 1U, api.registryInterface, 1U, 0U, nullptr);
        if (reg != nullptr) {
            static const WlRegistryListener kListener{&onRegistryGlobal, &onRegistryGlobalRemove};
            using VoidFn = void (*)();
            std::array<VoidFn, 2> listenerFn{};
            std::memcpy(&listenerFn[0], &kListener.global, sizeof(VoidFn));
            std::memcpy(&listenerFn[1], &kListener.globalRemove, sizeof(VoidFn));
            api.proxyAddListener(reg, listenerFn.data(), &cached);
            api.displayRoundtrip(dpy);
            api.proxyDestroy(reg);
        }
        api.displayDisconnect(dpy);
    });
    return cached;
}

void applyPlayWindowHints(QWindow* window, bool hdr10Active, bool allowTearing,
                          const Hdr10MasteringMeta& meta) noexcept {
    if (window == nullptr) { return; }

    QSurfaceFormat fmt = window->requestedFormat();
    // Lowest-latency / tearing preference requests swapInterval(0); balanced/smooth uses 1.
    fmt.setSwapInterval(allowTearing ? 0 : 1);

    if (hdr10Active) {
        fmt.setRedBufferSize(10);
        fmt.setGreenBufferSize(10);
        fmt.setBlueBufferSize(10);
        fmt.setAlphaBufferSize(2);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        fmt.setColorSpace(QColorSpace::Bt2100Pq);
#endif
    } else {
        fmt.setRedBufferSize(8);
        fmt.setGreenBufferSize(8);
        fmt.setBlueBufferSize(8);
        fmt.setAlphaBufferSize(8);
        fmt.setColorSpace(QColorSpace::SRgb);
    }

    window->setFormat(fmt);
    window->setProperty("dishHdr10Active", hdr10Active);
    window->setProperty("dishAllowTearing", allowTearing);
    window->setProperty("dishHdrMaxLuminanceNits", static_cast<int>(meta.maxLuminanceNits));
    window->setProperty("dishHdrMaxCll", static_cast<int>(meta.maxCll));
    window->setProperty("dishHdrMaxFall", static_cast<int>(meta.maxFall));
}

} // namespace dish::source::screen
