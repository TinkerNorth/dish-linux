// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/WaylandVideoHints.h"

#include <QColorSpace>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QObject>
#include <QScreen>
#include <QSurfaceFormat>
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

#include <dlfcn.h>

#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>

namespace dish::source::screen {

namespace {

// Minimal ABI-compatible mirror of <wayland-util.h> wl_message / wl_interface
// so libwayland-client.so.0 can marshal requests via wl_proxy_marshal_flags
// with zero compile-time dependency on wayland-protocols headers.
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

// wp_tearing_control_manager_v1 / wp_tearing_control_v1 (tearing-control-v1.xml)
constexpr std::uint32_t kTearingMgrDestroy = 0U;
constexpr std::uint32_t kTearingMgrGetTearingControl = 1U;
constexpr std::uint32_t kTearingSetPresentationHint = 0U;
constexpr std::uint32_t kTearingDestroy = 1U;
constexpr std::uint32_t kTearingHintVsync = 0U;
constexpr std::uint32_t kTearingHintAsync = 1U;

// wp_color_manager_v1 / wp_color_management_surface_v1 /
// wp_image_description_creator_params_v1 / wp_image_description_v1 (color-management-v1.xml)
constexpr std::uint32_t kColorMgrDestroy = 0U;
constexpr std::uint32_t kColorMgrFeatureParametric = 1U;
constexpr std::uint32_t kColorMgrFeatureSetLuminances = 4U;
constexpr std::uint32_t kColorMgrPrimariesBt2020 = 6U;
constexpr std::uint32_t kColorMgrTfSt2084Pq = 11U;
constexpr std::uint32_t kColorMgrIntentPerceptual = 0U;
constexpr std::uint32_t kColorSurfaceDestroy = 0U;
constexpr std::uint32_t kImageDescDestroy = 0U;
#if QT_VERSION < QT_VERSION_CHECK(6, 10, 0)
constexpr std::uint32_t kColorMgrGetSurface = 2U;
constexpr std::uint32_t kColorMgrCreateParametricCreator = 5U;
constexpr std::uint32_t kColorSurfaceSetImageDesc = 1U;
constexpr std::uint32_t kColorSurfaceUnsetImageDesc = 2U;
constexpr std::uint32_t kCreatorParamsCreate = 0U;
constexpr std::uint32_t kCreatorParamsSetTfNamed = 1U;
constexpr std::uint32_t kCreatorParamsSetPrimariesNamed = 3U;
constexpr std::uint32_t kCreatorParamsSetMasteringLuminance = 7U;
constexpr std::uint32_t kCreatorParamsSetMaxCll = 8U;
constexpr std::uint32_t kCreatorParamsSetMaxFall = 9U;
#endif

// wp_presentation / wp_presentation_feedback (presentation-time.xml)
constexpr std::uint32_t kPresentationDestroy = 0U;
constexpr std::uint32_t kPresentationFeedback = 1U;

// Forward-declared interface descriptors matching the official XML signatures.
extern const WlInterface kWpTearingControlV1Interface;
extern const WlInterface kWpTearingControlManagerV1Interface;
extern const WlInterface kWpColorManagementSurfaceV1Interface;
extern const WlInterface kWpImageDescriptionV1Interface;
extern const WlInterface kWpImageDescriptionCreatorParamsV1Interface;
extern const WlInterface kWpColorManagerV1Interface;
extern const WlInterface kWpPresentationFeedbackInterface;
extern const WlInterface kWpPresentationInterface;

const WlInterface* kNullTypes8[8] = {nullptr, nullptr, nullptr, nullptr,
                                     nullptr, nullptr, nullptr, nullptr};
const WlInterface* kTearingGetTypes[2] = {&kWpTearingControlV1Interface, nullptr};
const WlInterface* kColorGetSurfaceTypes[2] = {&kWpColorManagementSurfaceV1Interface, nullptr};
const WlInterface* kColorCreateParamsTypes[1] = {&kWpImageDescriptionCreatorParamsV1Interface};
const WlInterface* kCreatorCreateTypes[1] = {&kWpImageDescriptionV1Interface};
const WlInterface* kColorSetDescTypes[2] = {&kWpImageDescriptionV1Interface, nullptr};
const WlInterface* kPresentationFeedbackTypes[2] = {nullptr, &kWpPresentationFeedbackInterface};

const WlMessage kWpTearingControlRequests[2] = {
    {"set_presentation_hint", "u", kNullTypes8},
    {"destroy", "", kNullTypes8},
};

const WlInterface kWpTearingControlV1Interface = {
    "wp_tearing_control_v1", 1, 2, kWpTearingControlRequests, 0, nullptr,
};

const WlMessage kWpTearingControlManagerRequests[2] = {
    {"destroy", "", kNullTypes8},
    {"get_tearing_control", "no", kTearingGetTypes},
};

const WlInterface kWpTearingControlManagerV1Interface = {
    "wp_tearing_control_manager_v1", 1, 2, kWpTearingControlManagerRequests, 0, nullptr,
};

const WlMessage kWpImageDescriptionRequests[2] = {
    {"destroy", "", kNullTypes8},
    {"get_information", "n", kNullTypes8},
};

const WlMessage kWpImageDescriptionEvents[2] = {
    {"failed", "us", kNullTypes8},
    {"ready", "u", kNullTypes8},
};

const WlInterface kWpImageDescriptionV1Interface = {
    "wp_image_description_v1", 1, 2, kWpImageDescriptionRequests, 2, kWpImageDescriptionEvents,
};

const WlMessage kWpCreatorParamsRequests[10] = {
    {"create", "n", kCreatorCreateTypes},
    {"set_tf_named", "u", kNullTypes8},
    {"set_tf_power", "u", kNullTypes8},
    {"set_primaries_named", "u", kNullTypes8},
    {"set_primaries", "iiiiiiii", kNullTypes8},
    {"set_luminances", "uuu", kNullTypes8},
    {"set_mastering_display_primaries", "iiiiiiii", kNullTypes8},
    {"set_mastering_luminance", "uu", kNullTypes8},
    {"set_max_cll", "u", kNullTypes8},
    {"set_max_fall", "u", kNullTypes8},
};

const WlInterface kWpImageDescriptionCreatorParamsV1Interface = {
    "wp_image_description_creator_params_v1", 1, 10, kWpCreatorParamsRequests, 0, nullptr,
};

const WlMessage kWpColorSurfaceRequests[3] = {
    {"destroy", "", kNullTypes8},
    {"set_image_description", "ou", kColorSetDescTypes},
    {"unset_image_description", "", kNullTypes8},
};

const WlInterface kWpColorManagementSurfaceV1Interface = {
    "wp_color_management_surface_v1", 1, 3, kWpColorSurfaceRequests, 0, nullptr,
};

const WlMessage kWpColorManagerRequests[7] = {
    {"destroy", "", kNullTypes8},
    {"get_output", "no", kNullTypes8},
    {"get_surface", "no", kColorGetSurfaceTypes},
    {"get_surface_feedback", "no", kNullTypes8},
    {"create_icc_creator", "n", kNullTypes8},
    {"create_parametric_creator", "n", kColorCreateParamsTypes},
    {"create_windows_scrgb", "n", kCreatorCreateTypes},
};

const WlMessage kWpColorManagerEvents[5] = {
    {"supported_intent", "u", kNullTypes8},
    {"supported_feature", "u", kNullTypes8},
    {"supported_tf_named", "u", kNullTypes8},
    {"supported_primaries_named", "u", kNullTypes8},
    {"done", "", kNullTypes8},
};

const WlInterface kWpColorManagerV1Interface = {
    "wp_color_manager_v1", 1, 7, kWpColorManagerRequests, 5, kWpColorManagerEvents,
};

const WlMessage kWpPresentationFeedbackEvents[3] = {
    {"sync_output", "o", kNullTypes8},
    {"presented", "uuuuuuu", kNullTypes8},
    {"discarded", "", kNullTypes8},
};

const WlInterface kWpPresentationFeedbackInterface = {
    "wp_presentation_feedback", 1, 0, nullptr, 3, kWpPresentationFeedbackEvents,
};

const WlMessage kWpPresentationRequests[2] = {
    {"destroy", "", kNullTypes8},
    {"feedback", "on", kPresentationFeedbackTypes},
};

const WlMessage kWpPresentationEvents[1] = {
    {"clock_id", "u", kNullTypes8},
};

const WlInterface kWpPresentationInterface = {
    "wp_presentation", 1, 2, kWpPresentationRequests, 1, kWpPresentationEvents,
};

struct WaylandClientApi {
    using DisplayConnectFn = void* (*)(const char*);
    using DisplayDisconnectFn = void (*)(void*);
    using DisplayRoundtripFn = int (*)(void*);
    using DisplayFlushFn = int (*)(void*);
    using ProxyMarshalFlagsFn = void* (*)(void*, std::uint32_t, const WlInterface*, std::uint32_t,
                                          std::uint32_t, ...);
    using ProxyAddListenerFn = int (*)(void*, void (**)(), void*);
    using ProxyDestroyFn = void (*)(void*);
    using ProxyGetVersionFn = std::uint32_t (*)(void*);

    DisplayConnectFn displayConnect = nullptr;
    DisplayDisconnectFn displayDisconnect = nullptr;
    DisplayRoundtripFn displayRoundtrip = nullptr;
    DisplayFlushFn displayFlush = nullptr;
    ProxyMarshalFlagsFn proxyMarshalFlags = nullptr;
    ProxyAddListenerFn proxyAddListener = nullptr;
    ProxyDestroyFn proxyDestroy = nullptr;
    ProxyGetVersionFn proxyGetVersion = nullptr;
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
                        loadWlSym(lib, "wl_display_flush", api.displayFlush) &&
                        loadWlSym(lib, "wl_proxy_marshal_flags", api.proxyMarshalFlags) &&
                        loadWlSym(lib, "wl_proxy_add_listener", api.proxyAddListener) &&
                        loadWlSym(lib, "wl_proxy_destroy", api.proxyDestroy) &&
                        loadWlSym(lib, "wl_proxy_get_version", api.proxyGetVersion);
        api.registryInterface =
            static_cast<const WlInterface*>(::dlsym(lib, "wl_registry_interface"));
        api.loaded = ok && api.registryInterface != nullptr;
    });
    return api;
}

QGuiApplication* currentGuiApp() noexcept {
    return qobject_cast<QGuiApplication*>(QCoreApplication::instance());
}

void* qtWaylandDisplay() noexcept {
#if defined(Q_OS_LINUX) && QT_CONFIG(wayland)
    if (auto* app = currentGuiApp(); app != nullptr) {
        if (auto* wlApp = app->nativeInterface<QNativeInterface::QWaylandApplication>();
            wlApp != nullptr) {
            return wlApp->display();
        }
    }
#endif
    return nullptr;
}

void* qtWaylandSurface(QWindow* window) noexcept {
    if (window == nullptr) { return nullptr; }
#if defined(DISH_HAS_QT_GUI_PRIVATE)
#if QT_CONFIG(wayland)
    if (auto* wlWin = window->nativeInterface<QNativeInterface::Private::QWaylandWindow>();
        wlWin != nullptr) {
        if (void* s = wlWin->surface(); s != nullptr) { return s; }
    }
#endif
    if (auto* app = currentGuiApp(); app != nullptr) {
        if (auto* pni = app->platformNativeInterface(); pni != nullptr) {
            return pni->nativeResourceForWindow(QByteArrayLiteral("surface"), window);
        }
    }
#endif
    return nullptr;
}

std::atomic<std::uint64_t> gLastPresentedNs{0ULL};
std::atomic<std::uint32_t> gLastRefreshNs{0U};
std::atomic<std::uint32_t> gLastPresentFlags{0U};
std::atomic<bool> gHasPresentSample{false};

struct WaylandDisplayGlobals {
    void* display = nullptr;
    void* registry = nullptr;
    void* tearingManager = nullptr;
    void* colorManager = nullptr;
    void* presentation = nullptr;
    WaylandSurfaceCaps caps{};
    bool colorSupportsParametric = false;
    bool colorSupportsLuminances = false;
    bool colorSupportsPq = false;
    bool colorSupportsBt2020 = false;
    bool colorSupportsPerceptual = false;
    std::uint32_t presentationClockId = 0U;

    void reset(const WaylandClientApi& api) noexcept {
        if (presentation != nullptr) {
            api.proxyMarshalFlags(presentation, kPresentationDestroy, nullptr,
                                  api.proxyGetVersion(presentation), kWlMarshalFlagDestroy);
            presentation = nullptr;
        }
        if (colorManager != nullptr) {
            api.proxyMarshalFlags(colorManager, kColorMgrDestroy, nullptr,
                                  api.proxyGetVersion(colorManager), kWlMarshalFlagDestroy);
            colorManager = nullptr;
        }
        if (tearingManager != nullptr) {
            api.proxyMarshalFlags(tearingManager, kTearingMgrDestroy, nullptr,
                                  api.proxyGetVersion(tearingManager), kWlMarshalFlagDestroy);
            tearingManager = nullptr;
        }
        if (registry != nullptr) {
            api.proxyDestroy(registry);
            registry = nullptr;
        }
        display = nullptr;
    }
};

void onColorSupportedIntent(void* data, void*, std::uint32_t intent) noexcept {
    auto* g = static_cast<WaylandDisplayGlobals*>(data);
    if (g != nullptr && intent == kColorMgrIntentPerceptual) { g->colorSupportsPerceptual = true; }
}

void onColorSupportedFeature(void* data, void*, std::uint32_t feature) noexcept {
    auto* g = static_cast<WaylandDisplayGlobals*>(data);
    if (g == nullptr) { return; }
    if (feature == kColorMgrFeatureParametric) { g->colorSupportsParametric = true; }
    if (feature == kColorMgrFeatureSetLuminances) { g->colorSupportsLuminances = true; }
}

void onColorSupportedTf(void* data, void*, std::uint32_t tf) noexcept {
    auto* g = static_cast<WaylandDisplayGlobals*>(data);
    if (g != nullptr && tf == kColorMgrTfSt2084Pq) { g->colorSupportsPq = true; }
}

void onColorSupportedPrimaries(void* data, void*, std::uint32_t primaries) noexcept {
    auto* g = static_cast<WaylandDisplayGlobals*>(data);
    if (g != nullptr && primaries == kColorMgrPrimariesBt2020) { g->colorSupportsBt2020 = true; }
}

void onColorManagerDone(void*, void*) noexcept {}

void onPresentationClockId(void* data, void*, std::uint32_t clkId) noexcept {
    auto* g = static_cast<WaylandDisplayGlobals*>(data);
    if (g != nullptr) { g->presentationClockId = clkId; }
}

void onGlobalBind(void* data, void* registry, std::uint32_t name, const char* interface,
                  std::uint32_t version) noexcept {
    auto* g = static_cast<WaylandDisplayGlobals*>(data);
    if (g == nullptr || interface == nullptr) { return; }
    const WaylandClientApi& api = wlApi();
    using VoidFn = void (*)();

    if (std::strcmp(interface, "wp_tearing_control_manager_v1") == 0) {
        g->caps.tearingControlSupported = true;
        if (g->tearingManager == nullptr) {
            // wl_registry opcode 0 == bind(name, interface_name, version, new_id)
            g->tearingManager =
                api.proxyMarshalFlags(registry, 0U, &kWpTearingControlManagerV1Interface, 1U, 0U,
                                      name, kWpTearingControlManagerV1Interface.name, 1U, nullptr);
        }
    } else if (std::strcmp(interface, "wp_color_manager_v1") == 0) {
        g->caps.colorManagementSupported = true;
        if (g->colorManager == nullptr && version >= 1U) {
            g->colorManager =
                api.proxyMarshalFlags(registry, 0U, &kWpColorManagerV1Interface, 1U, 0U, name,
                                      kWpColorManagerV1Interface.name, 1U, nullptr);
            if (g->colorManager != nullptr) {
                static std::array<VoidFn, 5> kColorListener{
                    reinterpret_cast<VoidFn>(&onColorSupportedIntent),
                    reinterpret_cast<VoidFn>(&onColorSupportedFeature),
                    reinterpret_cast<VoidFn>(&onColorSupportedTf),
                    reinterpret_cast<VoidFn>(&onColorSupportedPrimaries),
                    reinterpret_cast<VoidFn>(&onColorManagerDone),
                };
                api.proxyAddListener(g->colorManager, kColorListener.data(), g);
            }
        }
    } else if (std::strcmp(interface, "xx_color_manager_v4") == 0) {
        g->caps.colorManagementSupported = true;
    } else if (std::strcmp(interface, "wp_presentation") == 0) {
        g->caps.presentationTimeSupported = true;
        if (g->presentation == nullptr && version >= 1U) {
            g->presentation =
                api.proxyMarshalFlags(registry, 0U, &kWpPresentationInterface, 1U, 0U, name,
                                      kWpPresentationInterface.name, 1U, nullptr);
            if (g->presentation != nullptr) {
                static std::array<VoidFn, 1> kPresListener{
                    reinterpret_cast<VoidFn>(&onPresentationClockId),
                };
                api.proxyAddListener(g->presentation, kPresListener.data(), g);
            }
        }
    } else if (std::strcmp(interface, "zwp_linux_dmabuf_v1") == 0) {
        g->caps.linuxDmaBufSupported = true;
    }
}

void onGlobalRemove(void*, void*, std::uint32_t) noexcept {}

// Lazily binds Wayland globals on Qt's live wl_display* (GUI thread only).
WaylandDisplayGlobals* ensureQtDisplayGlobals() noexcept {
    void* dpy = qtWaylandDisplay();
    if (dpy == nullptr) { return nullptr; }
    const WaylandClientApi& api = wlApi();
    if (!api.loaded) { return nullptr; }

    static WaylandDisplayGlobals sGlobals;
    if (sGlobals.display == dpy) { return &sGlobals; }
    if (sGlobals.display != nullptr) { sGlobals.reset(api); }

    sGlobals.display = dpy;
    sGlobals.caps = WaylandSurfaceCaps{};
    sGlobals.caps.isWayland = true;

    // wl_display opcode 1 == get_registry
    sGlobals.registry = api.proxyMarshalFlags(dpy, 1U, api.registryInterface, 1U, 0U, nullptr);
    if (sGlobals.registry == nullptr) {
        sGlobals.display = nullptr;
        return nullptr;
    }
    using VoidFn = void (*)();
    static std::array<VoidFn, 2> kRegListener{
        reinterpret_cast<VoidFn>(&onGlobalBind),
        reinterpret_cast<VoidFn>(&onGlobalRemove),
    };
    api.proxyAddListener(sGlobals.registry, kRegListener.data(), &sGlobals);
    api.displayRoundtrip(dpy);
    // Second roundtrip delivers wp_color_manager_v1 supported_* and wp_presentation clock_id.
    if (sGlobals.colorManager != nullptr || sGlobals.presentation != nullptr) {
        api.displayRoundtrip(dpy);
    }
    return &sGlobals;
}

#if QT_VERSION < QT_VERSION_CHECK(6, 10, 0)
void onImageDescFailed(void* data, void* proxy, std::uint32_t, const char*) noexcept;
void onImageDescReady(void* data, void* proxy, std::uint32_t) noexcept;
#endif

void onPresentSyncOutput(void*, void*, void*) noexcept {}

void onPresentPresented(void*, void* proxy, std::uint32_t tvSecHi, std::uint32_t tvSecLo,
                        std::uint32_t tvNsec, std::uint32_t refresh, std::uint32_t, std::uint32_t,
                        std::uint32_t flags) noexcept {
    const std::uint64_t sec =
        (static_cast<std::uint64_t>(tvSecHi) << 32U) | static_cast<std::uint64_t>(tvSecLo);
    gLastPresentedNs.store((sec * 1'000'000'000ULL) + tvNsec, std::memory_order_relaxed);
    gLastRefreshNs.store(refresh, std::memory_order_relaxed);
    gLastPresentFlags.store(flags, std::memory_order_relaxed);
    gHasPresentSample.store(true, std::memory_order_release);
    if (const WaylandClientApi& api = wlApi(); api.loaded && proxy != nullptr) {
        api.proxyDestroy(proxy);
    }
}

void onPresentDiscarded(void*, void* proxy) noexcept {
    if (const WaylandClientApi& api = wlApi(); api.loaded && proxy != nullptr) {
        api.proxyDestroy(proxy);
    }
}

// Per-QWindow Wayland protocol proxy holder (child of QWindow, destroyed when
// either the QWindow or its underlying wl_surface is destroyed).
class WaylandWindowAttachment final : public QObject {
  public:
    explicit WaylandWindowAttachment(QWindow* window) : QObject(window), window_(window) {
        setObjectName(QStringLiteral("__dishWaylandVideoAttachment"));
#if defined(DISH_HAS_QT_GUI_PRIVATE) && QT_CONFIG(wayland)
        if (auto* wlWin = window->nativeInterface<QNativeInterface::Private::QWaylandWindow>();
            wlWin != nullptr) {
            QObject::connect(wlWin, &QNativeInterface::Private::QWaylandWindow::surfaceDestroyed,
                             this, [this]() noexcept { detachSurfaceProxies(); });
            QObject::connect(wlWin, &QNativeInterface::Private::QWaylandWindow::surfaceCreated,
                             this, [this]() noexcept {
                                 if (hasDesiredHints_) {
                                     apply(desiredHdr_, desiredTearing_, desiredMeta_);
                                 }
                             });
        }
#endif
    }

    ~WaylandWindowAttachment() override { detachSurfaceProxies(); }

    void detachSurfaceProxies() noexcept {
        const WaylandClientApi& api = wlApi();
        if (!api.loaded) {
            surface_ = nullptr;
            tearingProxy_ = nullptr;
            colorSurfaceProxy_ = nullptr;
            pendingImageDesc_ = nullptr;
            activeImageDesc_ = nullptr;
            return;
        }
        if (pendingImageDesc_ != nullptr) {
            api.proxyMarshalFlags(pendingImageDesc_, kImageDescDestroy, nullptr,
                                  api.proxyGetVersion(pendingImageDesc_), kWlMarshalFlagDestroy);
            pendingImageDesc_ = nullptr;
        }
        if (activeImageDesc_ != nullptr) {
            api.proxyMarshalFlags(activeImageDesc_, kImageDescDestroy, nullptr,
                                  api.proxyGetVersion(activeImageDesc_), kWlMarshalFlagDestroy);
            activeImageDesc_ = nullptr;
        }
        if (colorSurfaceProxy_ != nullptr) {
            api.proxyMarshalFlags(colorSurfaceProxy_, kColorSurfaceDestroy, nullptr,
                                  api.proxyGetVersion(colorSurfaceProxy_), kWlMarshalFlagDestroy);
            colorSurfaceProxy_ = nullptr;
        }
        if (tearingProxy_ != nullptr) {
            api.proxyMarshalFlags(tearingProxy_, kTearingDestroy, nullptr,
                                  api.proxyGetVersion(tearingProxy_), kWlMarshalFlagDestroy);
            tearingProxy_ = nullptr;
        }
        surface_ = nullptr;
    }

    void apply(bool hdr10Active, bool allowTearing, const Hdr10MasteringMeta& meta) noexcept {
        hasDesiredHints_ = true;
        desiredHdr_ = hdr10Active;
        desiredTearing_ = allowTearing;
        desiredMeta_ = meta;

        const WaylandClientApi& api = wlApi();
        if (!api.loaded || window_ == nullptr) { return; }
        WaylandDisplayGlobals* globals = ensureQtDisplayGlobals();
        if (globals == nullptr) { return; }
        void* wlSurface = qtWaylandSurface(window_);
        if (wlSurface == nullptr) { return; }

        if (surface_ != wlSurface) {
            detachSurfaceProxies();
            surface_ = wlSurface;
        }

        // 1. wp_tearing_control_v1 (ASYNC when LowestLatency pacing, else VSYNC)
        if (globals->tearingManager != nullptr) {
            if (tearingProxy_ == nullptr) {
                tearingProxy_ = api.proxyMarshalFlags(
                    globals->tearingManager, kTearingMgrGetTearingControl,
                    &kWpTearingControlV1Interface, 1U, 0U, nullptr, wlSurface);
            }
            if (tearingProxy_ != nullptr) {
                api.proxyMarshalFlags(tearingProxy_, kTearingSetPresentationHint, nullptr,
                                      api.proxyGetVersion(tearingProxy_), 0U,
                                      allowTearing ? kTearingHintAsync : kTearingHintVsync);
            }
        }

        // 2. wp_color_manager_v1: Qt 6.10+ manages wp_color_management_surface_v1
        // internally from QSurfaceFormat::setColorSpace(Bt2100Pq) (binding a
        // second surface raises WP_COLOR_MANAGER_V1_ERROR_SURFACE_EXISTS). On
        // older Qt builds (< 6.10), bind wp_color_management_surface_v1 directly.
#if QT_VERSION < QT_VERSION_CHECK(6, 10, 0)
        if (globals->colorManager != nullptr && globals->colorSupportsParametric &&
            globals->colorSupportsPq && globals->colorSupportsBt2020 &&
            globals->colorSupportsPerceptual) {
            if (colorSurfaceProxy_ == nullptr) {
                colorSurfaceProxy_ = api.proxyMarshalFlags(
                    globals->colorManager, kColorMgrGetSurface,
                    &kWpColorManagementSurfaceV1Interface, 1U, 0U, nullptr, wlSurface);
            }
            if (colorSurfaceProxy_ != nullptr) {
                if (!hdr10Active) {
                    api.proxyMarshalFlags(colorSurfaceProxy_, kColorSurfaceUnsetImageDesc, nullptr,
                                          api.proxyGetVersion(colorSurfaceProxy_), 0U);
                } else {
                    if (pendingImageDesc_ != nullptr) {
                        api.proxyMarshalFlags(pendingImageDesc_, kImageDescDestroy, nullptr,
                                              api.proxyGetVersion(pendingImageDesc_),
                                              kWlMarshalFlagDestroy);
                        pendingImageDesc_ = nullptr;
                    }
                    void* creator = api.proxyMarshalFlags(
                        globals->colorManager, kColorMgrCreateParametricCreator,
                        &kWpImageDescriptionCreatorParamsV1Interface, 1U, 0U, nullptr);
                    if (creator != nullptr) {
                        api.proxyMarshalFlags(creator, kCreatorParamsSetTfNamed, nullptr,
                                              api.proxyGetVersion(creator), 0U,
                                              kColorMgrTfSt2084Pq);
                        api.proxyMarshalFlags(creator, kCreatorParamsSetPrimariesNamed, nullptr,
                                              api.proxyGetVersion(creator), 0U,
                                              kColorMgrPrimariesBt2020);
                        if (globals->colorSupportsLuminances && meta.maxLuminanceNits > 0U) {
                            api.proxyMarshalFlags(
                                creator, kCreatorParamsSetMasteringLuminance, nullptr,
                                api.proxyGetVersion(creator), 0U,
                                static_cast<std::uint32_t>(meta.minLuminanceTenThousandths),
                                static_cast<std::uint32_t>(meta.maxLuminanceNits));
                            if (meta.maxCll > 0U) {
                                api.proxyMarshalFlags(creator, kCreatorParamsSetMaxCll, nullptr,
                                                      api.proxyGetVersion(creator), 0U,
                                                      static_cast<std::uint32_t>(meta.maxCll));
                            }
                            if (meta.maxFall > 0U) {
                                api.proxyMarshalFlags(creator, kCreatorParamsSetMaxFall, nullptr,
                                                      api.proxyGetVersion(creator), 0U,
                                                      static_cast<std::uint32_t>(meta.maxFall));
                            }
                        }
                        // create() destroys the creator proxy on the wire.
                        pendingImageDesc_ = api.proxyMarshalFlags(
                            creator, kCreatorParamsCreate, &kWpImageDescriptionV1Interface, 1U,
                            kWlMarshalFlagDestroy, nullptr);
                        if (pendingImageDesc_ != nullptr) {
                            using VoidFn = void (*)();
                            static std::array<VoidFn, 2> kDescListener{
                                reinterpret_cast<VoidFn>(&onImageDescFailed),
                                reinterpret_cast<VoidFn>(&onImageDescReady),
                            };
                            api.proxyAddListener(pendingImageDesc_, kDescListener.data(), this);
                        }
                    }
                }
            }
        }
#else
        (void)hdr10Active;
        (void)meta;
#endif

        api.displayFlush(globals->display);
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 10, 0)
    void onImageDescriptionReady(void* descProxy) noexcept {
        const WaylandClientApi& api = wlApi();
        if (!api.loaded || descProxy == nullptr || descProxy != pendingImageDesc_) { return; }
        pendingImageDesc_ = nullptr;
        if (colorSurfaceProxy_ != nullptr) {
            api.proxyMarshalFlags(colorSurfaceProxy_, kColorSurfaceSetImageDesc, nullptr,
                                  api.proxyGetVersion(colorSurfaceProxy_), 0U, descProxy,
                                  kColorMgrIntentPerceptual);
            if (activeImageDesc_ != nullptr) {
                api.proxyMarshalFlags(activeImageDesc_, kImageDescDestroy, nullptr,
                                      api.proxyGetVersion(activeImageDesc_), kWlMarshalFlagDestroy);
            }
            activeImageDesc_ = descProxy;
            if (void* dpy = qtWaylandDisplay(); dpy != nullptr) { api.displayFlush(dpy); }
        } else {
            api.proxyMarshalFlags(descProxy, kImageDescDestroy, nullptr,
                                  api.proxyGetVersion(descProxy), kWlMarshalFlagDestroy);
        }
    }

    void onImageDescriptionFailed(void* descProxy) noexcept {
        const WaylandClientApi& api = wlApi();
        if (descProxy == pendingImageDesc_) { pendingImageDesc_ = nullptr; }
        if (api.loaded && descProxy != nullptr) {
            api.proxyMarshalFlags(descProxy, kImageDescDestroy, nullptr,
                                  api.proxyGetVersion(descProxy), kWlMarshalFlagDestroy);
        }
    }
#endif

  private:
    QWindow* window_ = nullptr;
    void* surface_ = nullptr;
    void* tearingProxy_ = nullptr;
    void* colorSurfaceProxy_ = nullptr;
    void* pendingImageDesc_ = nullptr;
    void* activeImageDesc_ = nullptr;
    bool hasDesiredHints_ = false;
    bool desiredHdr_ = false;
    bool desiredTearing_ = false;
    Hdr10MasteringMeta desiredMeta_{};
};

#if QT_VERSION < QT_VERSION_CHECK(6, 10, 0)
void onImageDescFailed(void* data, void* proxy, std::uint32_t, const char*) noexcept {
    if (auto* att = static_cast<WaylandWindowAttachment*>(data)) {
        att->onImageDescriptionFailed(proxy);
    }
}

void onImageDescReady(void* data, void* proxy, std::uint32_t) noexcept {
    if (auto* att = static_cast<WaylandWindowAttachment*>(data)) {
        att->onImageDescriptionReady(proxy);
    }
}
#endif

WaylandWindowAttachment* attachmentFor(QWindow* window) noexcept {
    if (window == nullptr) { return nullptr; }
    if (auto* existing = window->findChild<QObject*>(QStringLiteral("__dishWaylandVideoAttachment"),
                                                     Qt::FindDirectChildrenOnly)) {
        return static_cast<WaylandWindowAttachment*>(existing);
    }
    return new (std::nothrow) WaylandWindowAttachment(window);
}

QSurfaceFormat buildPlaySurfaceFormat(QSurfaceFormat fmt, bool hdr10Active,
                                      bool allowTearing) noexcept {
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
    return fmt;
}

void onProbeRegistryGlobal(void* data, void*, std::uint32_t, const char* interface,
                           std::uint32_t) noexcept {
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

} // namespace

WaylandSurfaceCaps probeWaylandSurfaceCaps() noexcept {
    if (WaylandDisplayGlobals* g = ensureQtDisplayGlobals(); g != nullptr) { return g->caps; }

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

        void* reg = api.proxyMarshalFlags(dpy, 1U, api.registryInterface, 1U, 0U, nullptr);
        if (reg != nullptr) {
            using VoidFn = void (*)();
            static std::array<VoidFn, 2> kListener{
                reinterpret_cast<VoidFn>(&onProbeRegistryGlobal),
                reinterpret_cast<VoidFn>(&onGlobalRemove),
            };
            api.proxyAddListener(reg, kListener.data(), &cached);
            api.displayRoundtrip(dpy);
            api.proxyDestroy(reg);
        }
        api.displayDisconnect(dpy);
    });
    return cached;
}

void configureDefaultSingleWindowFormat(bool hdrRequested, bool allowTearing) noexcept {
    const QScreen* screen = currentGuiApp() != nullptr ? QGuiApplication::primaryScreen() : nullptr;
    const bool tenBitDisplay = (screen != nullptr && screen->depth() >= 30) ||
                               probeWaylandSurfaceCaps().colorManagementSupported;
    const QSurfaceFormat fmt = buildPlaySurfaceFormat(QSurfaceFormat::defaultFormat(),
                                                      hdrRequested && tenBitDisplay, allowTearing);
    QSurfaceFormat::setDefaultFormat(fmt);
}

void applyPlayWindowHints(QWindow* window, bool hdr10Active, bool allowTearing,
                          const Hdr10MasteringMeta& meta) noexcept {
    if (window == nullptr) { return; }

    // Set QSurfaceFormat before the native surface is created (or update the
    // requested format for next recreate); always apply live Wayland protocol
    // hints (wp_tearing_control_v1, wp_color_manager_v1) on the live surface.
    if (!window->isVisible()) {
        window->setFormat(
            buildPlaySurfaceFormat(window->requestedFormat(), hdr10Active, allowTearing));
    }
    window->setProperty("dishHdr10Active", hdr10Active);
    window->setProperty("dishAllowTearing", allowTearing);
    window->setProperty("dishHdrMaxLuminanceNits", static_cast<int>(meta.maxLuminanceNits));
    window->setProperty("dishHdrMaxCll", static_cast<int>(meta.maxCll));
    window->setProperty("dishHdrMaxFall", static_cast<int>(meta.maxFall));

    if (auto* att = attachmentFor(window)) { att->apply(hdr10Active, allowTearing, meta); }
}

void requestPresentationFeedback(QWindow* window) noexcept {
    if (window == nullptr) { return; }
    const WaylandClientApi& api = wlApi();
    if (!api.loaded) { return; }
    WaylandDisplayGlobals* globals = ensureQtDisplayGlobals();
    if (globals == nullptr || globals->presentation == nullptr) { return; }
    void* wlSurface = qtWaylandSurface(window);
    if (wlSurface == nullptr) { return; }

    void* feedback =
        api.proxyMarshalFlags(globals->presentation, kPresentationFeedback,
                              &kWpPresentationFeedbackInterface, 1U, 0U, wlSurface, nullptr);
    if (feedback != nullptr) {
        using VoidFn = void (*)();
        static std::array<VoidFn, 3> kFbListener{
            reinterpret_cast<VoidFn>(&onPresentSyncOutput),
            reinterpret_cast<VoidFn>(&onPresentPresented),
            reinterpret_cast<VoidFn>(&onPresentDiscarded),
        };
        api.proxyAddListener(feedback, kFbListener.data(), nullptr);
        api.displayFlush(globals->display);
    }
}

PresentationTiming latestPresentationTiming() noexcept {
    PresentationTiming t;
    t.valid = gHasPresentSample.load(std::memory_order_acquire);
    if (t.valid) {
        t.presentedNs = gLastPresentedNs.load(std::memory_order_relaxed);
        t.refreshNs = gLastRefreshNs.load(std::memory_order_relaxed);
        t.flags = gLastPresentFlags.load(std::memory_order_relaxed);
    }
    return t;
}

} // namespace dish::source::screen
