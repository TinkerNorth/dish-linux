// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/WaylandVideoHints.h"

#include <QColorSpace>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QHash>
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
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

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

// wp_color_manager_v1 / wp_color_management_output_v1 /
// wp_color_management_surface_v1 / wp_image_description_v1 /
// wp_image_description_info_v1 (color-management-v1.xml)
constexpr std::uint32_t kColorMgrDestroy = 0U;
constexpr std::uint32_t kColorMgrGetOutput = 1U;
constexpr std::uint32_t kColorMgrFeatureParametric = 1U;
constexpr std::uint32_t kColorMgrFeatureSetLuminances = 4U;
constexpr std::uint32_t kColorMgrFeatureSetMasteringDisplayPrimaries = 5U;
constexpr std::uint32_t kColorMgrPrimariesBt2020 = 6U;
constexpr std::uint32_t kColorMgrTfExtLinear = 5U;
constexpr std::uint32_t kColorMgrTfSt2084Pq = 11U;
constexpr std::uint32_t kColorMgrTfHlg = 13U;
constexpr std::uint32_t kColorMgrIntentPerceptual = 0U;
constexpr std::uint32_t kColorOutputDestroy = 0U;
constexpr std::uint32_t kColorOutputGetImageDesc = 1U;
constexpr std::uint32_t kColorSurfaceDestroy = 0U;
constexpr std::uint32_t kImageDescDestroy = 0U;
constexpr std::uint32_t kImageDescGetInformation = 1U;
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

// Gamescope frog_color_management_factory_v1 / frog_color_managed_surface
// (frog-color-management-v1.xml)
constexpr std::uint32_t kFrogFactoryDestroy = 0U;
constexpr std::uint32_t kFrogFactoryGetSurface = 1U;
constexpr std::uint32_t kFrogSurfaceDestroy = 0U;
constexpr std::uint32_t kFrogSurfaceSetKnownTf = 1U;
constexpr std::uint32_t kFrogSurfaceSetKnownPrimaries = 2U;
constexpr std::uint32_t kFrogSurfaceSetRenderIntent = 3U;
constexpr std::uint32_t kFrogSurfaceSetHdrMetadata = 4U;
constexpr std::uint32_t kFrogTfSrgb = 1U;
constexpr std::uint32_t kFrogTfSt2084Pq = 3U;
constexpr std::uint32_t kFrogTfScrgbLinear = 4U;
constexpr std::uint32_t kFrogPrimariesRec709 = 1U;
constexpr std::uint32_t kFrogPrimariesRec2020 = 2U;
constexpr std::uint32_t kFrogIntentPerceptual = 0U;

// BT.2020 CTA-861-G mastering primaries in 0.00002 units (* 50000)
constexpr std::uint32_t kBt2020RedX = 35400U;
constexpr std::uint32_t kBt2020RedY = 14600U;
constexpr std::uint32_t kBt2020GreenX = 8500U;
constexpr std::uint32_t kBt2020GreenY = 39850U;
constexpr std::uint32_t kBt2020BlueX = 6550U;
constexpr std::uint32_t kBt2020BlueY = 2300U;
constexpr std::uint32_t kD65WhiteX = 15635U;
constexpr std::uint32_t kD65WhiteY = 16450U;

// wp_presentation / wp_presentation_feedback (presentation-time.xml)
constexpr std::uint32_t kPresentationDestroy = 0U;
constexpr std::uint32_t kPresentationFeedback = 1U;

// zwp_idle_inhibit_manager_v1 / zwp_idle_inhibitor_v1 (idle-inhibit-unstable-v1.xml)
constexpr std::uint32_t kIdleInhibitMgrDestroy = 0U;
constexpr std::uint32_t kIdleInhibitMgrCreate = 1U;
constexpr std::uint32_t kIdleInhibitorDestroy = 0U;

// Forward-declared interface descriptors matching the official XML signatures.
extern const WlInterface kWpTearingControlV1Interface;
extern const WlInterface kWpTearingControlManagerV1Interface;
extern const WlInterface kWpColorManagementOutputV1Interface;
extern const WlInterface kWpColorManagementSurfaceV1Interface;
extern const WlInterface kWpImageDescriptionInfoV1Interface;
extern const WlInterface kWpImageDescriptionV1Interface;
extern const WlInterface kWpImageDescriptionCreatorParamsV1Interface;
extern const WlInterface kWpColorManagerV1Interface;
extern const WlInterface kFrogColorManagedSurfaceInterface;
extern const WlInterface kFrogColorManagementFactoryV1Interface;
extern const WlInterface kWpPresentationFeedbackInterface;
extern const WlInterface kWpPresentationInterface;
extern const WlInterface kZwpIdleInhibitorV1Interface;
extern const WlInterface kZwpIdleInhibitManagerV1Interface;

const WlInterface* kNullTypes12[12] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                       nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
const WlInterface* kTearingGetTypes[2] = {&kWpTearingControlV1Interface, nullptr};
const WlInterface* kColorGetOutputTypes[2] = {&kWpColorManagementOutputV1Interface, nullptr};
const WlInterface* kColorGetSurfaceTypes[2] = {&kWpColorManagementSurfaceV1Interface, nullptr};
const WlInterface* kColorCreateParamsTypes[1] = {&kWpImageDescriptionCreatorParamsV1Interface};
const WlInterface* kCreatorCreateTypes[1] = {&kWpImageDescriptionV1Interface};
const WlInterface* kImageDescGetInfoTypes[1] = {&kWpImageDescriptionInfoV1Interface};
const WlInterface* kColorSetDescTypes[2] = {&kWpImageDescriptionV1Interface, nullptr};
const WlInterface* kFrogGetSurfaceTypes[2] = {nullptr, &kFrogColorManagedSurfaceInterface};
const WlInterface* kPresentationFeedbackTypes[2] = {nullptr, &kWpPresentationFeedbackInterface};
const WlInterface* kIdleInhibitCreateTypes[2] = {&kZwpIdleInhibitorV1Interface, nullptr};

const WlMessage kWpTearingControlRequests[2] = {
    {"set_presentation_hint", "u", kNullTypes12},
    {"destroy", "", kNullTypes12},
};

const WlInterface kWpTearingControlV1Interface = {
    "wp_tearing_control_v1", 1, 2, kWpTearingControlRequests, 0, nullptr,
};

const WlMessage kWpTearingControlManagerRequests[2] = {
    {"destroy", "", kNullTypes12},
    {"get_tearing_control", "no", kTearingGetTypes},
};

const WlInterface kWpTearingControlManagerV1Interface = {
    "wp_tearing_control_manager_v1", 1, 2, kWpTearingControlManagerRequests, 0, nullptr,
};

const WlMessage kWpImageDescriptionInfoEvents[11] = {
    {"done", "", kNullTypes12},
    {"icc_file", "hu", kNullTypes12},
    {"primaries", "iiiiiiii", kNullTypes12},
    {"primaries_named", "u", kNullTypes12},
    {"tf_power", "u", kNullTypes12},
    {"tf_named", "u", kNullTypes12},
    {"luminances", "uuu", kNullTypes12},
    {"target_primaries", "iiiiiiii", kNullTypes12},
    {"target_luminance", "uu", kNullTypes12},
    {"target_max_cll", "u", kNullTypes12},
    {"target_max_fall", "u", kNullTypes12},
};

const WlInterface kWpImageDescriptionInfoV1Interface = {
    "wp_image_description_info_v1", 1, 0, nullptr, 11, kWpImageDescriptionInfoEvents,
};

const WlMessage kWpImageDescriptionRequests[2] = {
    {"destroy", "", kNullTypes12},
    {"get_information", "n", kImageDescGetInfoTypes},
};

const WlMessage kWpImageDescriptionEvents[2] = {
    {"failed", "us", kNullTypes12},
    {"ready", "u", kNullTypes12},
};

const WlInterface kWpImageDescriptionV1Interface = {
    "wp_image_description_v1", 1, 2, kWpImageDescriptionRequests, 2, kWpImageDescriptionEvents,
};

const WlMessage kWpColorOutputRequests[2] = {
    {"destroy", "", kNullTypes12},
    {"get_image_description", "n", kCreatorCreateTypes},
};

const WlMessage kWpColorOutputEvents[1] = {
    {"image_description_changed", "", kNullTypes12},
};

const WlInterface kWpColorManagementOutputV1Interface = {
    "wp_color_management_output_v1", 1, 2, kWpColorOutputRequests, 1, kWpColorOutputEvents,
};

const WlMessage kWpCreatorParamsRequests[10] = {
    {"create", "n", kCreatorCreateTypes},
    {"set_tf_named", "u", kNullTypes12},
    {"set_tf_power", "u", kNullTypes12},
    {"set_primaries_named", "u", kNullTypes12},
    {"set_primaries", "iiiiiiii", kNullTypes12},
    {"set_luminances", "uuu", kNullTypes12},
    {"set_mastering_display_primaries", "iiiiiiii", kNullTypes12},
    {"set_mastering_luminance", "uu", kNullTypes12},
    {"set_max_cll", "u", kNullTypes12},
    {"set_max_fall", "u", kNullTypes12},
};

const WlInterface kWpImageDescriptionCreatorParamsV1Interface = {
    "wp_image_description_creator_params_v1", 1, 10, kWpCreatorParamsRequests, 0, nullptr,
};

const WlMessage kWpColorSurfaceRequests[3] = {
    {"destroy", "", kNullTypes12},
    {"set_image_description", "ou", kColorSetDescTypes},
    {"unset_image_description", "", kNullTypes12},
};

const WlInterface kWpColorManagementSurfaceV1Interface = {
    "wp_color_management_surface_v1", 1, 3, kWpColorSurfaceRequests, 0, nullptr,
};

const WlMessage kWpColorManagerRequests[7] = {
    {"destroy", "", kNullTypes12},
    {"get_output", "no", kColorGetOutputTypes},
    {"get_surface", "no", kColorGetSurfaceTypes},
    {"get_surface_feedback", "no", kNullTypes12},
    {"create_icc_creator", "n", kNullTypes12},
    {"create_parametric_creator", "n", kColorCreateParamsTypes},
    {"create_windows_scrgb", "n", kCreatorCreateTypes},
};

const WlMessage kWpColorManagerEvents[5] = {
    {"supported_intent", "u", kNullTypes12},
    {"supported_feature", "u", kNullTypes12},
    {"supported_tf_named", "u", kNullTypes12},
    {"supported_primaries_named", "u", kNullTypes12},
    {"done", "", kNullTypes12},
};

const WlInterface kWpColorManagerV1Interface = {
    "wp_color_manager_v1", 1, 7, kWpColorManagerRequests, 5, kWpColorManagerEvents,
};

const WlMessage kFrogSurfaceRequests[5] = {
    {"destroy", "", kNullTypes12},
    {"set_known_transfer_function", "u", kNullTypes12},
    {"set_known_container_color_volume", "u", kNullTypes12},
    {"set_render_intent", "u", kNullTypes12},
    {"set_hdr_metadata", "uuuuuuuuuuuu", kNullTypes12},
};

const WlMessage kFrogSurfaceEvents[1] = {
    {"preferred_metadata", "uuuuuuuuuuuu", kNullTypes12},
};

const WlInterface kFrogColorManagedSurfaceInterface = {
    "frog_color_managed_surface", 1, 5, kFrogSurfaceRequests, 1, kFrogSurfaceEvents,
};

const WlMessage kFrogFactoryRequests[2] = {
    {"destroy", "", kNullTypes12},
    {"get_color_managed_surface", "on", kFrogGetSurfaceTypes},
};

const WlInterface kFrogColorManagementFactoryV1Interface = {
    "frog_color_management_factory_v1", 1, 2, kFrogFactoryRequests, 0, nullptr,
};

const WlMessage kWpPresentationFeedbackEvents[3] = {
    {"sync_output", "o", kNullTypes12},
    {"presented", "uuuuuuu", kNullTypes12},
    {"discarded", "", kNullTypes12},
};

const WlInterface kWpPresentationFeedbackInterface = {
    "wp_presentation_feedback", 1, 0, nullptr, 3, kWpPresentationFeedbackEvents,
};

const WlMessage kWpPresentationRequests[2] = {
    {"destroy", "", kNullTypes12},
    {"feedback", "on", kPresentationFeedbackTypes},
};

const WlMessage kWpPresentationEvents[1] = {
    {"clock_id", "u", kNullTypes12},
};

const WlInterface kWpPresentationInterface = {
    "wp_presentation", 1, 2, kWpPresentationRequests, 1, kWpPresentationEvents,
};

const WlMessage kZwpIdleInhibitorRequests[1] = {
    {"destroy", "", kNullTypes12},
};

const WlInterface kZwpIdleInhibitorV1Interface = {
    "zwp_idle_inhibitor_v1", 1, 1, kZwpIdleInhibitorRequests, 0, nullptr,
};

const WlMessage kZwpIdleInhibitManagerRequests[2] = {
    {"destroy", "", kNullTypes12},
    {"create_inhibitor", "no", kIdleInhibitCreateTypes},
};

const WlInterface kZwpIdleInhibitManagerV1Interface = {
    "zwp_idle_inhibit_manager_v1", 1, 2, kZwpIdleInhibitManagerRequests, 0, nullptr,
};

struct WaylandClientApi {
    using DisplayConnectFn = void* (*)(const char*);
    using DisplayDisconnectFn = void (*)(void*);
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

    DisplayConnectFn displayConnect = nullptr;
    DisplayDisconnectFn displayDisconnect = nullptr;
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
        static_cast<void>(loadWlSym(lib, "wl_display_create_queue", api.displayCreateQueue));
        static_cast<void>(loadWlSym(lib, "wl_display_roundtrip_queue", api.displayRoundtripQueue));
        static_cast<void>(loadWlSym(lib, "wl_event_queue_destroy", api.eventQueueDestroy));
        static_cast<void>(loadWlSym(lib, "wl_proxy_create_wrapper", api.proxyCreateWrapper));
        static_cast<void>(loadWlSym(lib, "wl_proxy_wrapper_destroy", api.proxyWrapperDestroy));
        static_cast<void>(loadWlSym(lib, "wl_proxy_set_queue", api.proxySetQueue));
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

void* qtWaylandOutput(const QScreen* screen) noexcept {
    if (screen == nullptr) { return nullptr; }
#if defined(DISH_HAS_QT_GUI_PRIVATE)
    if (auto* app = currentGuiApp(); app != nullptr) {
        if (auto* pni = app->platformNativeInterface(); pni != nullptr) {
            return pni->nativeResourceForScreen(QByteArrayLiteral("output"),
                                                const_cast<QScreen*>(screen));
        }
    }
#endif
    return nullptr;
}

std::atomic<std::uint64_t> gLastPresentedNs{0ULL};
std::atomic<std::uint32_t> gLastRefreshNs{0U};
std::atomic<std::uint32_t> gLastPresentFlags{0U};
std::atomic<bool> gHasPresentSample{false};

// Live preferred metadata pushed by Gamescope frog_color_managed_surface.
std::atomic<bool> gHasFrogPreferred{false};
std::atomic<bool> gFrogPreferredHdr{false};
std::atomic<int> gFrogPreferredMaxNits{0};

struct OutputColorCacheEntry {
    bool verified = false;
    bool hdr10 = false;
    int maxLuminanceNits = 0;
};

QHash<QString, OutputColorCacheEntry>& outputColorCache() {
    static QHash<QString, OutputColorCacheEntry> cache;
    return cache;
}

struct DisplayCapsObserverEntry {
    std::uint64_t id = 0ULL;
    std::function<void()> cb;
};

struct DisplayCapsObserverRegistry {
    std::uint64_t nextId = 1ULL;
    std::vector<DisplayCapsObserverEntry> entries;
};

DisplayCapsObserverRegistry& displayCapsObservers() {
    static DisplayCapsObserverRegistry registry;
    return registry;
}

QHash<void*, void*>& persistentColorOutputWatchers() {
    static QHash<void*, void*> watchers;
    return watchers;
}

void destroyPersistentColorOutputWatchers(const WaylandClientApi& api) noexcept {
    auto& watchers = persistentColorOutputWatchers();
    for (auto it = watchers.begin(); it != watchers.end(); ++it) {
        if (api.loaded && it.value() != nullptr) {
            api.proxyMarshalFlags(it.value(), kColorOutputDestroy, nullptr,
                                  api.proxyGetVersion(it.value()), kWlMarshalFlagDestroy);
        }
    }
    watchers.clear();
}

void onPersistentOutputColorChanged(void*, void*) noexcept { notifyWaylandOutputColorChanged(); }

struct WaylandDisplayGlobals {
    void* display = nullptr;
    void* registry = nullptr;
    void* tearingManager = nullptr;
    void* colorManager = nullptr;
    void* frogColorFactory = nullptr;
    void* presentation = nullptr;
    void* idleInhibitManager = nullptr;
    WaylandSurfaceCaps caps{};
    bool colorSupportsParametric = false;
    bool colorSupportsLuminances = false;
    bool colorSupportsMasteringDisplayPrimaries = false;
    bool colorSupportsPq = false;
    bool colorSupportsBt2020 = false;
    bool colorSupportsPerceptual = false;
    std::uint32_t presentationClockId = 0U;

    void reset(const WaylandClientApi& api) noexcept {
        destroyPersistentColorOutputWatchers(api);
        if (idleInhibitManager != nullptr) {
            api.proxyMarshalFlags(idleInhibitManager, kIdleInhibitMgrDestroy, nullptr,
                                  api.proxyGetVersion(idleInhibitManager), kWlMarshalFlagDestroy);
            idleInhibitManager = nullptr;
        }
        if (presentation != nullptr) {
            api.proxyMarshalFlags(presentation, kPresentationDestroy, nullptr,
                                  api.proxyGetVersion(presentation), kWlMarshalFlagDestroy);
            presentation = nullptr;
        }
        if (frogColorFactory != nullptr) {
            api.proxyMarshalFlags(frogColorFactory, kFrogFactoryDestroy, nullptr,
                                  api.proxyGetVersion(frogColorFactory), kWlMarshalFlagDestroy);
            frogColorFactory = nullptr;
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
    if (feature == kColorMgrFeatureSetMasteringDisplayPrimaries) {
        g->colorSupportsMasteringDisplayPrimaries = true;
    }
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
        // Do not claim colorManagementSupported for an unbound experimental
        // global; only wp_color_manager_v1 or frog_color_management_factory_v1
        // provide active color management.
    } else if (std::strcmp(interface, "frog_color_management_factory_v1") == 0) {
        g->caps.frogColorManagementSupported = true;
        g->caps.colorManagementSupported = true;
        if (g->frogColorFactory == nullptr && version >= 1U) {
            g->frogColorFactory = api.proxyMarshalFlags(
                registry, 0U, &kFrogColorManagementFactoryV1Interface, 1U, 0U, name,
                kFrogColorManagementFactoryV1Interface.name, 1U, nullptr);
        }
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
    } else if (std::strcmp(interface, "zwp_idle_inhibit_manager_v1") == 0) {
        if (g->idleInhibitManager == nullptr && version >= 1U) {
            g->idleInhibitManager =
                api.proxyMarshalFlags(registry, 0U, &kZwpIdleInhibitManagerV1Interface, 1U, 0U,
                                      name, kZwpIdleInhibitManagerV1Interface.name, 1U, nullptr);
        }
    }
}

void onGlobalRemove(void*, void*, std::uint32_t) noexcept {}

// Lazily binds Wayland globals on Qt's live wl_display* (GUI thread only).
// Uses a dedicated wl_event_queue (DESK-EDGE-17) so initial registry discovery
// never runs raw wl_display_roundtrip() on Qt's default event queue.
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

    void* queue = api.hasPrivateQueue() ? api.displayCreateQueue(dpy) : nullptr;
    void* dpyTarget = dpy;
    void* dpyWrapper = nullptr;
    if (queue != nullptr) {
        dpyWrapper = api.proxyCreateWrapper(dpy);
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
        reinterpret_cast<VoidFn>(&onGlobalBind),
        reinterpret_cast<VoidFn>(&onGlobalRemove),
    };
    api.proxyAddListener(sGlobals.registry, kRegListener.data(), &sGlobals);
    if (queue != nullptr) {
        api.displayRoundtripQueue(dpy, queue);
        if (sGlobals.colorManager != nullptr || sGlobals.presentation != nullptr) {
            api.displayRoundtripQueue(dpy, queue);
        }
        // Move persistent globals back onto Qt's main queue so async runtime
        // events dispatch normally after our private probe queue is destroyed.
        for (void* proxy :
             {sGlobals.tearingManager, sGlobals.colorManager, sGlobals.frogColorFactory,
              sGlobals.presentation, sGlobals.idleInhibitManager}) {
            if (proxy != nullptr) { api.proxySetQueue(proxy, nullptr); }
        }
        api.proxyDestroy(sGlobals.registry);
        sGlobals.registry = nullptr;
        api.proxyWrapperDestroy(dpyWrapper);
        api.eventQueueDestroy(queue);
    } else {
        api.displayRoundtrip(dpy);
        if (sGlobals.colorManager != nullptr || sGlobals.presentation != nullptr) {
            api.displayRoundtrip(dpy);
        }
    }
    return &sGlobals;
}

// ── Per-output wp_color_management_output_v1 synchronous probe ──────────────
struct OutputDescProbeState {
    bool descReady = false;
    bool descFailed = false;
    bool infoDone = false;
    bool hasTfNamed = false;
    std::uint32_t tfNamed = 0U;
    bool hasPrimariesNamed = false;
    std::uint32_t primariesNamed = 0U;
    std::uint32_t maxLum = 0U;
    std::uint32_t refLum = 0U;
    std::uint32_t targetMaxLum = 0U;
};

void onProbeOutputChanged(void*, void*) noexcept {}

void onProbeDescFailed(void* data, void*, std::uint32_t, const char*) noexcept {
    if (auto* st = static_cast<OutputDescProbeState*>(data)) { st->descFailed = true; }
}

void onProbeDescReady(void* data, void*, std::uint32_t) noexcept {
    if (auto* st = static_cast<OutputDescProbeState*>(data)) { st->descReady = true; }
}

void onInfoDone(void* data, void*) noexcept {
    if (auto* st = static_cast<OutputDescProbeState*>(data)) { st->infoDone = true; }
}

void onInfoIccFile(void*, void*, std::int32_t fd, std::uint32_t) noexcept {
    if (fd >= 0) { ::close(fd); }
}

void onInfoPrimaries(void*, void*, std::int32_t, std::int32_t, std::int32_t, std::int32_t,
                     std::int32_t, std::int32_t, std::int32_t, std::int32_t) noexcept {}

void onInfoPrimariesNamed(void* data, void*, std::uint32_t primaries) noexcept {
    if (auto* st = static_cast<OutputDescProbeState*>(data)) {
        st->hasPrimariesNamed = true;
        st->primariesNamed = primaries;
    }
}

void onInfoTfPower(void*, void*, std::uint32_t) noexcept {}

void onInfoTfNamed(void* data, void*, std::uint32_t tf) noexcept {
    if (auto* st = static_cast<OutputDescProbeState*>(data)) {
        st->hasTfNamed = true;
        st->tfNamed = tf;
    }
}

void onInfoLuminances(void* data, void*, std::uint32_t, std::uint32_t maxLum,
                      std::uint32_t refLum) noexcept {
    if (auto* st = static_cast<OutputDescProbeState*>(data)) {
        st->maxLum = maxLum;
        st->refLum = refLum;
    }
}

void onInfoTargetPrimaries(void*, void*, std::int32_t, std::int32_t, std::int32_t, std::int32_t,
                           std::int32_t, std::int32_t, std::int32_t, std::int32_t) noexcept {}

void onInfoTargetLuminance(void* data, void*, std::uint32_t, std::uint32_t maxLum) noexcept {
    if (auto* st = static_cast<OutputDescProbeState*>(data)) { st->targetMaxLum = maxLum; }
}

void onInfoTargetMaxCll(void*, void*, std::uint32_t) noexcept {}
void onInfoTargetMaxFall(void*, void*, std::uint32_t) noexcept {}

OutputColorCacheEntry probeWaylandOutputColor(const QScreen* screen) noexcept {
    OutputColorCacheEntry result;
    WaylandDisplayGlobals* globals = ensureQtDisplayGlobals();
    const WaylandClientApi& api = wlApi();
    if (globals == nullptr || globals->colorManager == nullptr || !api.loaded) { return result; }
    void* wlOutput = qtWaylandOutput(screen);
    if (wlOutput == nullptr) { return result; }

    using VoidFn = void (*)();
    // Register a persistent wp_color_management_output_v1 listener on Qt's
    // main queue per wl_output so live compositor HDR/SDR mode toggles emit
    // `image_description_changed` and invalidate our cache automatically.
    auto& watchers = persistentColorOutputWatchers();
    if (!watchers.contains(wlOutput)) {
        void* watchProxy =
            api.proxyMarshalFlags(globals->colorManager, kColorMgrGetOutput,
                                  &kWpColorManagementOutputV1Interface, 1U, 0U, nullptr, wlOutput);
        if (watchProxy != nullptr) {
            static std::array<VoidFn, 1> kWatchListener{
                reinterpret_cast<VoidFn>(&onPersistentOutputColorChanged),
            };
            api.proxyAddListener(watchProxy, kWatchListener.data(), nullptr);
            watchers.insert(wlOutput, watchProxy);
        }
    }

    // Run synchronous query strictly on a private wl_event_queue (DESK-EDGE-17)
    // so we never dispatch Qt's pending events reentrantly.
    void* queue = api.hasPrivateQueue() ? api.displayCreateQueue(globals->display) : nullptr;
    void* cmTarget = globals->colorManager;
    void* cmWrapper = nullptr;
    if (queue != nullptr) {
        cmWrapper = api.proxyCreateWrapper(globals->colorManager);
        if (cmWrapper != nullptr) {
            api.proxySetQueue(cmWrapper, queue);
            cmTarget = cmWrapper;
        } else {
            api.eventQueueDestroy(queue);
            queue = nullptr;
        }
    }

    void* colorOutput =
        api.proxyMarshalFlags(cmTarget, kColorMgrGetOutput, &kWpColorManagementOutputV1Interface,
                              1U, 0U, nullptr, wlOutput);
    if (colorOutput == nullptr) {
        if (cmWrapper != nullptr) { api.proxyWrapperDestroy(cmWrapper); }
        if (queue != nullptr) { api.eventQueueDestroy(queue); }
        return result;
    }

    static std::array<VoidFn, 1> kOutListener{reinterpret_cast<VoidFn>(&onProbeOutputChanged)};
    api.proxyAddListener(colorOutput, kOutListener.data(), nullptr);

    const auto roundtrip = [&]() noexcept {
        if (queue != nullptr) {
            api.displayRoundtripQueue(globals->display, queue);
        } else {
            api.displayRoundtrip(globals->display);
        }
    };

    void* imageDesc = api.proxyMarshalFlags(colorOutput, kColorOutputGetImageDesc,
                                            &kWpImageDescriptionV1Interface, 1U, 0U, nullptr);
    if (imageDesc != nullptr) {
        OutputDescProbeState st;
        static std::array<VoidFn, 2> kDescListener{
            reinterpret_cast<VoidFn>(&onProbeDescFailed),
            reinterpret_cast<VoidFn>(&onProbeDescReady),
        };
        api.proxyAddListener(imageDesc, kDescListener.data(), &st);
        roundtrip();

        if (st.descReady && !st.descFailed) {
            void* info =
                api.proxyMarshalFlags(imageDesc, kImageDescGetInformation,
                                      &kWpImageDescriptionInfoV1Interface, 1U, 0U, nullptr);
            if (info != nullptr) {
                static std::array<VoidFn, 11> kInfoListener{
                    reinterpret_cast<VoidFn>(&onInfoDone),
                    reinterpret_cast<VoidFn>(&onInfoIccFile),
                    reinterpret_cast<VoidFn>(&onInfoPrimaries),
                    reinterpret_cast<VoidFn>(&onInfoPrimariesNamed),
                    reinterpret_cast<VoidFn>(&onInfoTfPower),
                    reinterpret_cast<VoidFn>(&onInfoTfNamed),
                    reinterpret_cast<VoidFn>(&onInfoLuminances),
                    reinterpret_cast<VoidFn>(&onInfoTargetPrimaries),
                    reinterpret_cast<VoidFn>(&onInfoTargetLuminance),
                    reinterpret_cast<VoidFn>(&onInfoTargetMaxCll),
                    reinterpret_cast<VoidFn>(&onInfoTargetMaxFall),
                };
                api.proxyAddListener(info, kInfoListener.data(), &st);
                roundtrip();
                api.proxyDestroy(info);
            }
            if (st.infoDone) {
                result.verified = true;
                const OutputColorDescriptor desc{
                    st.hasTfNamed, st.tfNamed, st.hasPrimariesNamed, st.primariesNamed,
                    st.maxLum,     st.refLum,  st.targetMaxLum,
                };
                const OutputColorVerdict verdict = classifyWaylandOutputColor(desc);
                result.hdr10 = verdict.hdr10;
                result.maxLuminanceNits = verdict.maxLuminanceNits;
            }
        }
        api.proxyMarshalFlags(imageDesc, kImageDescDestroy, nullptr, api.proxyGetVersion(imageDesc),
                              kWlMarshalFlagDestroy);
    }

    api.proxyMarshalFlags(colorOutput, kColorOutputDestroy, nullptr,
                          api.proxyGetVersion(colorOutput), kWlMarshalFlagDestroy);
    if (cmWrapper != nullptr) { api.proxyWrapperDestroy(cmWrapper); }
    if (queue != nullptr) { api.eventQueueDestroy(queue); }
    return result;
}

#if QT_VERSION < QT_VERSION_CHECK(6, 10, 0)
void onImageDescFailed(void* data, void* proxy, std::uint32_t, const char*) noexcept;
void onImageDescReady(void* data, void* proxy, std::uint32_t) noexcept;
#endif

void onFrogPreferredMetadata(void*, void*, std::uint32_t transferFunction, std::uint32_t,
                             std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                             std::uint32_t, std::uint32_t, std::uint32_t,
                             std::uint32_t maxLuminance, std::uint32_t, std::uint32_t) noexcept {
    // Only treat explicit HDR transfer functions (PQ / scRGB linear) as HDR10;
    // a bright SDR sRGB panel (kFrogTfSrgb) must never false-positive as HDR10.
    const bool hdr = transferFunction == kFrogTfSt2084Pq || transferFunction == kFrogTfScrgbLinear;
    gFrogPreferredHdr.store(hdr, std::memory_order_relaxed);
    if (hdr && maxLuminance > 0U) {
        gFrogPreferredMaxNits.store(static_cast<int>(std::clamp(maxLuminance, 100U, 10000U)),
                                    std::memory_order_relaxed);
    } else if (!hdr) {
        gFrogPreferredMaxNits.store(0, std::memory_order_relaxed);
    }
    gHasFrogPreferred.store(true, std::memory_order_release);
}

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
                                 if (desiredIdleInhibit_) { setIdleInhibit(true); }
                             });
        }
#endif
    }

    ~WaylandWindowAttachment() override { detachSurfaceProxies(); }

    bool usesFrogSurface() const noexcept { return frogSurfaceProxy_ != nullptr; }
    bool isSurfaceTaggedPq() const noexcept { return frogPqActive_ || wpColorPqActive_; }

    void setIdleInhibit(bool inhibit) noexcept {
        desiredIdleInhibit_ = inhibit;
        const WaylandClientApi& api = wlApi();
        if (!api.loaded || window_ == nullptr) { return; }
        if (!inhibit) {
            if (idleInhibitorProxy_ != nullptr) {
                api.proxyMarshalFlags(idleInhibitorProxy_, kIdleInhibitorDestroy, nullptr,
                                      api.proxyGetVersion(idleInhibitorProxy_),
                                      kWlMarshalFlagDestroy);
                idleInhibitorProxy_ = nullptr;
                if (void* dpy = qtWaylandDisplay(); dpy != nullptr) { api.displayFlush(dpy); }
            }
            return;
        }
        WaylandDisplayGlobals* globals = ensureQtDisplayGlobals();
        if (globals == nullptr || globals->idleInhibitManager == nullptr) { return; }
        void* wlSurface = qtWaylandSurface(window_);
        if (wlSurface == nullptr) { return; }
        if (surface_ != wlSurface) {
            detachSurfaceProxies();
            surface_ = wlSurface;
        }
        if (idleInhibitorProxy_ == nullptr) {
            idleInhibitorProxy_ =
                api.proxyMarshalFlags(globals->idleInhibitManager, kIdleInhibitMgrCreate,
                                      &kZwpIdleInhibitorV1Interface, 1U, 0U, nullptr, wlSurface);
            api.displayFlush(globals->display);
        }
    }

    void detachSurfaceProxies() noexcept {
        ++imageDescGen_;
        pendingImageDescGen_ = 0ULL;
        frogPqActive_ = false;
        wpColorPqActive_ = false;
        const WaylandClientApi& api = wlApi();
        if (!api.loaded) {
            surface_ = nullptr;
            tearingProxy_ = nullptr;
            frogSurfaceProxy_ = nullptr;
            colorSurfaceProxy_ = nullptr;
            pendingImageDesc_ = nullptr;
            activeImageDesc_ = nullptr;
            idleInhibitorProxy_ = nullptr;
            return;
        }
        if (idleInhibitorProxy_ != nullptr) {
            api.proxyMarshalFlags(idleInhibitorProxy_, kIdleInhibitorDestroy, nullptr,
                                  api.proxyGetVersion(idleInhibitorProxy_), kWlMarshalFlagDestroy);
            idleInhibitorProxy_ = nullptr;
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
        if (frogSurfaceProxy_ != nullptr) {
            api.proxyMarshalFlags(frogSurfaceProxy_, kFrogSurfaceDestroy, nullptr,
                                  api.proxyGetVersion(frogSurfaceProxy_), kWlMarshalFlagDestroy);
            frogSurfaceProxy_ = nullptr;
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

        // 2. Gamescope frog_color_management_factory_v1 (live HDR10 <-> SDR
        // toggle on Steam Deck OLED 90 Hz HDR & docked 4K HDR TVs). Only bind
        // when wp_color_manager_v1 is absent so Qt 6.10+'s wp_color_manager_v1
        // surface never collides with frog on dual-protocol compositors.
        if (globals->frogColorFactory != nullptr && globals->colorManager == nullptr) {
            if (frogSurfaceProxy_ == nullptr) {
                frogSurfaceProxy_ = api.proxyMarshalFlags(
                    globals->frogColorFactory, kFrogFactoryGetSurface,
                    &kFrogColorManagedSurfaceInterface, 1U, 0U, wlSurface, nullptr);
                if (frogSurfaceProxy_ != nullptr) {
                    using VoidFn = void (*)();
                    static std::array<VoidFn, 1> kFrogListener{
                        reinterpret_cast<VoidFn>(&onFrogPreferredMetadata),
                    };
                    api.proxyAddListener(frogSurfaceProxy_, kFrogListener.data(), this);
                }
            }
            if (frogSurfaceProxy_ != nullptr) {
                const std::uint32_t ver = api.proxyGetVersion(frogSurfaceProxy_);
                api.proxyMarshalFlags(frogSurfaceProxy_, kFrogSurfaceSetRenderIntent, nullptr, ver,
                                      0U, kFrogIntentPerceptual);
                if (hdr10Active) {
                    api.proxyMarshalFlags(frogSurfaceProxy_, kFrogSurfaceSetKnownTf, nullptr, ver,
                                          0U, kFrogTfSt2084Pq);
                    api.proxyMarshalFlags(frogSurfaceProxy_, kFrogSurfaceSetKnownPrimaries, nullptr,
                                          ver, 0U, kFrogPrimariesRec2020);
                    api.proxyMarshalFlags(
                        frogSurfaceProxy_, kFrogSurfaceSetHdrMetadata, nullptr, ver, 0U,
                        kBt2020RedX, kBt2020RedY, kBt2020GreenX, kBt2020GreenY, kBt2020BlueX,
                        kBt2020BlueY, kD65WhiteX, kD65WhiteY,
                        static_cast<std::uint32_t>(
                            meta.maxLuminanceNits > 0U ? meta.maxLuminanceNits : 1000U),
                        static_cast<std::uint32_t>(meta.minLuminanceTenThousandths),
                        static_cast<std::uint32_t>(meta.maxCll),
                        static_cast<std::uint32_t>(meta.maxFall));
                    frogPqActive_ = true;
                } else {
                    // Cleanly revert Gamescope to SDR (Law S-1: zero one-way HDR10 latch).
                    api.proxyMarshalFlags(frogSurfaceProxy_, kFrogSurfaceSetKnownTf, nullptr, ver,
                                          0U, kFrogTfSrgb);
                    api.proxyMarshalFlags(frogSurfaceProxy_, kFrogSurfaceSetKnownPrimaries, nullptr,
                                          ver, 0U, kFrogPrimariesRec709);
                    frogPqActive_ = false;
                }
            }
        }

        // 3. wp_color_manager_v1: Qt 6.10+ manages wp_color_management_surface_v1
        // internally from QSurfaceFormat::setColorSpace(Bt2100Pq/SRgb). On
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
                    // Law S-1: bump generation and destroy any in-flight/active
                    // image descriptions so a delayed `ready` event can NEVER
                    // re-enable HDR10 after reverting to SDR.
                    ++imageDescGen_;
                    pendingImageDescGen_ = 0ULL;
                    wpColorPqActive_ = false;
                    if (pendingImageDesc_ != nullptr) {
                        api.proxyMarshalFlags(pendingImageDesc_, kImageDescDestroy, nullptr,
                                              api.proxyGetVersion(pendingImageDesc_),
                                              kWlMarshalFlagDestroy);
                        pendingImageDesc_ = nullptr;
                    }
                    api.proxyMarshalFlags(colorSurfaceProxy_, kColorSurfaceUnsetImageDesc, nullptr,
                                          api.proxyGetVersion(colorSurfaceProxy_), 0U);
                    if (activeImageDesc_ != nullptr) {
                        api.proxyMarshalFlags(activeImageDesc_, kImageDescDestroy, nullptr,
                                              api.proxyGetVersion(activeImageDesc_),
                                              kWlMarshalFlagDestroy);
                        activeImageDesc_ = nullptr;
                    }
                } else {
                    ++imageDescGen_;
                    pendingImageDescGen_ = 0ULL;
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
                        // Upstream color-management-v1.xml gates opcode 7
                        // (set_mastering_luminance) strictly on feature 5
                        // (set_mastering_display_primaries), NOT feature 4
                        // (set_luminances).
                        if (canSendMasteringLuminance(
                                globals->colorSupportsMasteringDisplayPrimaries, meta)) {
                            api.proxyMarshalFlags(
                                creator, kCreatorParamsSetMasteringLuminance, nullptr,
                                api.proxyGetVersion(creator), 0U,
                                static_cast<std::uint32_t>(meta.minLuminanceTenThousandths),
                                static_cast<std::uint32_t>(meta.maxLuminanceNits));
                        }
                        if (canSendMaxCllFall(globals->colorSupportsMasteringDisplayPrimaries,
                                              globals->colorSupportsLuminances, meta)) {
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
                        pendingImageDesc_ = api.proxyMarshalFlags(
                            creator, kCreatorParamsCreate, &kWpImageDescriptionV1Interface, 1U,
                            kWlMarshalFlagDestroy, nullptr);
                        if (pendingImageDesc_ != nullptr) {
                            pendingImageDescGen_ = imageDescGen_;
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
#endif

        api.displayFlush(globals->display);
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 10, 0)
    void onImageDescriptionReady(void* descProxy) noexcept {
        const WaylandClientApi& api = wlApi();
        if (!api.loaded || descProxy == nullptr || descProxy != pendingImageDesc_) { return; }
        const std::uint64_t readyGen = pendingImageDescGen_;
        pendingImageDesc_ = nullptr;
        pendingImageDescGen_ = 0ULL;
        if (!desiredHdr_ || readyGen != imageDescGen_ || colorSurfaceProxy_ == nullptr) {
            api.proxyMarshalFlags(descProxy, kImageDescDestroy, nullptr,
                                  api.proxyGetVersion(descProxy), kWlMarshalFlagDestroy);
            return;
        }
        api.proxyMarshalFlags(colorSurfaceProxy_, kColorSurfaceSetImageDesc, nullptr,
                              api.proxyGetVersion(colorSurfaceProxy_), 0U, descProxy,
                              kColorMgrIntentPerceptual);
        if (activeImageDesc_ != nullptr) {
            api.proxyMarshalFlags(activeImageDesc_, kImageDescDestroy, nullptr,
                                  api.proxyGetVersion(activeImageDesc_), kWlMarshalFlagDestroy);
        }
        activeImageDesc_ = descProxy;
        wpColorPqActive_ = true;
        if (void* dpy = qtWaylandDisplay(); dpy != nullptr) { api.displayFlush(dpy); }
    }

    void onImageDescriptionFailed(void* descProxy) noexcept {
        const WaylandClientApi& api = wlApi();
        if (descProxy == pendingImageDesc_) {
            pendingImageDesc_ = nullptr;
            pendingImageDescGen_ = 0ULL;
        }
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
    void* frogSurfaceProxy_ = nullptr;
    void* colorSurfaceProxy_ = nullptr;
    void* pendingImageDesc_ = nullptr;
    void* activeImageDesc_ = nullptr;
    void* idleInhibitorProxy_ = nullptr;
    std::uint64_t imageDescGen_ = 0ULL;
    std::uint64_t pendingImageDescGen_ = 0ULL;
    bool hasDesiredHints_ = false;
    bool desiredHdr_ = false;
    bool desiredTearing_ = false;
    bool desiredIdleInhibit_ = false;
    bool frogPqActive_ = false;
    bool wpColorPqActive_ = false;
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
    } else if (std::strcmp(interface, "wp_color_manager_v1") == 0) {
        caps->colorManagementSupported = true;
    } else if (std::strcmp(interface, "frog_color_management_factory_v1") == 0) {
        caps->frogColorManagementSupported = true;
        caps->colorManagementSupported = true;
    } else if (std::strcmp(interface, "wp_presentation") == 0) {
        caps->presentationTimeSupported = true;
    } else if (std::strcmp(interface, "zwp_linux_dmabuf_v1") == 0) {
        caps->linuxDmaBufSupported = true;
    }
}

bool envTruthy(const char* name) noexcept {
    const char* val = std::getenv(name);
    if (val == nullptr || val[0] == '\0') { return false; }
    return std::strcmp(val, "1") == 0 || std::strcmp(val, "true") == 0 ||
           std::strcmp(val, "TRUE") == 0 || std::strcmp(val, "yes") == 0;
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

void invalidateDisplayColorProbeCache() noexcept {
    outputColorCache().clear();
    gHasFrogPreferred.store(false, std::memory_order_release);
}

DisplayCapsSubscription::~DisplayCapsSubscription() { reset(); }

void DisplayCapsSubscription::reset() noexcept {
    if (id_ == 0ULL) { return; }
    const std::uint64_t targetId = id_;
    id_ = 0ULL;
    auto& entries = displayCapsObservers().entries;
    entries.erase(
        std::remove_if(entries.begin(), entries.end(),
                       [targetId](const DisplayCapsObserverEntry& e) { return e.id == targetId; }),
        entries.end());
}

DisplayCapsSubscription addDisplayCapabilitiesChangedObserver(std::function<void()> cb) {
    if (!cb) { return {}; }
    auto& reg = displayCapsObservers();
    const std::uint64_t id = reg.nextId++;
    reg.entries.push_back(DisplayCapsObserverEntry{id, std::move(cb)});
    return DisplayCapsSubscription{id};
}

void notifyWaylandOutputColorChanged() noexcept {
    invalidateDisplayColorProbeCache();
    // Snapshot callbacks so an observer that subscribes or unsubscribes during
    // notification cannot invalidate iteration.
    std::vector<std::function<void()>> snapshot;
    const auto& entries = displayCapsObservers().entries;
    snapshot.reserve(entries.size());
    for (const auto& entry : entries) {
        if (entry.cb) { snapshot.push_back(entry.cb); }
    }
    for (const auto& cb : snapshot) { cb(); }
}

DisplayColorProbeInfo probeDisplayColorForScreen(const QScreen* screen) noexcept {
    DisplayColorProbeInfo info;
    const QScreen* target =
        screen != nullptr
            ? screen
            : (currentGuiApp() != nullptr ? QGuiApplication::primaryScreen() : nullptr);
    if (target != nullptr) {
        const QSize logical = target->size();
        const PhysicalScreenSize phys = computePhysicalScreenSize(logical.width(), logical.height(),
                                                                  target->devicePixelRatio());
        if (phys.width > 0 && phys.height > 0) {
            info.width = phys.width;
            info.height = phys.height;
        }
        const double rate = target->refreshRate();
        if (rate >= 24.0 && rate <= 480.0) { info.refreshHz = static_cast<int>(std::lround(rate)); }
    }

    const WaylandSurfaceCaps caps = probeWaylandSurfaceCaps();
    info.gamescopeFrogColor = caps.frogColorManagementSupported;

    // 1. Per-output wp_color_management_output_v1 (accurate per-monitor HDR state
    //    on KDE Plasma 6, GNOME Mutter, Hyprland, and Gamescope with wp-color).
    if (target != nullptr && caps.colorManagementSupported) {
        const QString key = QStringLiteral("%1@%2x%3@%4")
                                .arg(target->name())
                                .arg(info.width)
                                .arg(info.height)
                                .arg(info.refreshHz);
        auto& cache = outputColorCache();
        auto it = cache.constFind(key);
        if (it == cache.constEnd()) {
            const OutputColorCacheEntry probed = probeWaylandOutputColor(target);
            it = cache.insert(key, probed);
        }
        if (it->verified) {
            info.perOutputColorVerified = true;
            info.hdr10 = it->hdr10;
            info.maxLuminanceNits = it->maxLuminanceNits;
            return info;
        }
    }

    // 2. Gamescope frog_color_management_factory_v1 preferred_metadata callback
    //    (Steam Deck OLED 90 Hz HDR & docked 4K HDR TVs).
    if (caps.frogColorManagementSupported && gHasFrogPreferred.load(std::memory_order_acquire)) {
        info.perOutputColorVerified = true;
        info.hdr10 = gFrogPreferredHdr.load(std::memory_order_relaxed);
        info.maxLuminanceNits =
            info.hdr10 ? gFrogPreferredMaxNits.load(std::memory_order_relaxed) : 0;
        if (info.hdr10 && info.maxLuminanceNits <= 0) { info.maxLuminanceNits = 1000; }
        return info;
    }

    // 3. Fallback when per-output query is unavailable (only explicit HDR env
    //    opt-in; never infer HDR10 from compositor global presence alone).
    const bool envHdr = envTruthy("ENABLE_HDR_WSI") || envTruthy("DXVK_HDR");
    const OutputColorVerdict fallback = resolveFallbackDisplayHdr10(caps, envHdr);
    info.hdr10 = fallback.hdr10;
    info.maxLuminanceNits = fallback.maxLuminanceNits;
    return info;
}

OutputColorVerdict classifyWaylandOutputColor(const OutputColorDescriptor& desc) noexcept {
    OutputColorVerdict verdict{};
    const bool explicitHdrTf =
        desc.hasTfNamed && (desc.tfNamed == kColorMgrTfSt2084Pq || desc.tfNamed == kColorMgrTfHlg ||
                            desc.tfNamed == kColorMgrTfExtLinear);
    const bool trueHdrHeadroom = desc.refLum > 0U && desc.maxLum > desc.refLum;
    verdict.hdr10 = explicitHdrTf || trueHdrHeadroom;
    if (verdict.hdr10) {
        const std::uint32_t peakNits = desc.targetMaxLum > 0U ? desc.targetMaxLum : desc.maxLum;
        verdict.maxLuminanceNits =
            peakNits > 0U ? static_cast<int>(std::clamp(peakNits, 300U, 10000U)) : 1000;
    }
    return verdict;
}

OutputColorVerdict resolveFallbackDisplayHdr10(const WaylandSurfaceCaps& /*caps*/,
                                               bool envHdr) noexcept {
    OutputColorVerdict verdict{};
    if (envHdr) {
        verdict.hdr10 = true;
        verdict.maxLuminanceNits = 1000;
    }
    return verdict;
}

bool canSendMasteringLuminance(bool supportsMasteringDisplayPrimaries,
                               const Hdr10MasteringMeta& meta) noexcept {
    if (!supportsMasteringDisplayPrimaries || meta.maxLuminanceNits == 0U) { return false; }
    // color-management-v1.xml: max L (cd/m^2) must strictly exceed min L (cd/m^2 * 10000).
    return (static_cast<std::uint64_t>(meta.maxLuminanceNits) * 10000ULL) >
           static_cast<std::uint64_t>(meta.minLuminanceTenThousandths);
}

bool canSendMaxCllFall(bool supportsMasteringDisplayPrimaries, bool supportsLuminances,
                       const Hdr10MasteringMeta& meta) noexcept {
    if (!supportsMasteringDisplayPrimaries || !supportsLuminances) { return false; }
    return meta.maxCll > 0U || meta.maxFall > 0U;
}

PhysicalScreenSize computePhysicalScreenSize(int logicalW, int logicalH, double dpr) noexcept {
    if (logicalW <= 0 || logicalH <= 0) { return {}; }
    const double safeDpr = (dpr > 0.25 && dpr <= 8.0) ? dpr : 1.0;
    int physW = static_cast<int>(std::lround(static_cast<double>(logicalW) * safeDpr));
    int physH = static_cast<int>(std::lround(static_cast<double>(logicalH) * safeDpr));
    // Under Wayland fractional scaling (e.g. 1.25x, 1.5x, 1.75x), Qt rounds
    // logical QScreen::size() down to integer DIPs, producing odd pixel counts
    // like 1706 * 1.5 = 2559 instead of 2560. Snap odd fractional results up to
    // the even physical mode width/height.
    const bool fractional = std::abs(safeDpr - std::round(safeDpr)) > 1e-3;
    if (fractional) {
        if ((physW % 2) != 0) { ++physW; }
        if ((physH % 2) != 0) { ++physH; }
    }
    return PhysicalScreenSize{physW, physH};
}

bool isSurfaceTaggedPq(const QWindow* window) noexcept {
    if (window == nullptr) { return false; }
    if (auto* existing = window->findChild<QObject*>(QStringLiteral("__dishWaylandVideoAttachment"),
                                                     Qt::FindDirectChildrenOnly)) {
        return static_cast<const WaylandWindowAttachment*>(existing)->isSurfaceTaggedPq();
    }
    return false;
}

void setPlaySurfaceIdleInhibit(QWindow* window, bool inhibit) noexcept {
    if (window == nullptr) { return; }
    if (WaylandWindowAttachment* att = attachmentFor(window); att != nullptr) {
        att->setIdleInhibit(inhibit);
    }
}

void* resolveQtWaylandDisplay() noexcept { return qtWaylandDisplay(); }

void* resolveQtWaylandSurface(QWindow* window) noexcept { return qtWaylandSurface(window); }

void configureDefaultSingleWindowFormat(bool hdrRequested, bool allowTearing) noexcept {
    const DisplayColorProbeInfo probe = probeDisplayColorForScreen(nullptr);
    const QSurfaceFormat fmt = buildPlaySurfaceFormat(QSurfaceFormat::defaultFormat(),
                                                      hdrRequested && probe.hdr10, allowTearing);
    QSurfaceFormat::setDefaultFormat(fmt);
}

void applyPlayWindowHints(QWindow* window, bool hdr10Active, bool allowTearing,
                          const Hdr10MasteringMeta& meta) noexcept {
    if (window == nullptr) { return; }

    const bool hadPrevHdr = window->property("dishHdr10Active").isValid();
    const bool prevHdr = window->property("dishHdr10Active").toBool();
    const bool hdrFlippedWhileVisible =
        window->isVisible() && hadPrevHdr && (prevHdr != hdr10Active);
    const bool hadPrevTearing = window->property("dishAllowTearing").isValid();
    const bool prevTearing = window->property("dishAllowTearing").toBool();
    const bool tearingFlippedWhileVisible =
        window->isVisible() && hadPrevTearing && (prevTearing != allowTearing);

    const QSurfaceFormat desiredFmt =
        buildPlaySurfaceFormat(window->requestedFormat(), hdr10Active, allowTearing);

    if (!window->isVisible() || hdrFlippedWhileVisible || tearingFlippedWhileVisible) {
        window->setFormat(desiredFmt);
    }

    window->setProperty("dishHdr10Active", hdr10Active);
    window->setProperty("dishAllowTearing", allowTearing);
    window->setProperty("dishHdrMaxLuminanceNits", static_cast<int>(meta.maxLuminanceNits));
    window->setProperty("dishHdrMaxCll", static_cast<int>(meta.maxCll));
    window->setProperty("dishHdrMaxFall", static_cast<int>(meta.maxFall));

    WaylandWindowAttachment* att = attachmentFor(window);
    if (att != nullptr) { att->apply(hdr10Active, allowTearing, meta); }

    // DESK-EDGE-17 / DIV-LIN-05: NEVER destroy and recreate the native QWindow
    // (window->destroy(); window->create();) on live HDR10 <-> SDR toggles.
    // Surface depth is pre-requested at startup (QmlEntryPoint.cpp) and HDR
    // color metadata switches strictly in-place via QSurfaceFormat +
    // wp_color_management_surface_v1 / frog_color_managed_surface so Gamescope
    // inlinePlay and Wayland pointer lock are never torn down mid-stream.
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
