// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/pipewire/PipeWireBridge.h"

static bool dish_pw_contains_ci(const char* haystack, const char* needle) {
    if (haystack == NULL || needle == NULL || needle[0] == '\0') { return false; }
    for (const char* h = haystack; *h != '\0'; ++h) {
        const char* p = h;
        const char* q = needle;
        while (*p != '\0' && *q != '\0') {
            unsigned char cp = (unsigned char)(*p);
            unsigned char cq = (unsigned char)(*q);
            if (cp >= 'A' && cp <= 'Z') { cp = (unsigned char)(cp + ('a' - 'A')); }
            if (cq >= 'A' && cq <= 'Z') { cq = (unsigned char)(cq + ('a' - 'A')); }
            if (cp != cq) { break; }
            ++p;
            ++q;
        }
        if (*q == '\0') { return true; }
    }
    return false;
}

bool dish_pw_is_headphone_hint(const char* formFactor, const char* description,
                               const char* iconName) {
    const char* fields[3] = {formFactor, description, iconName};
    static const char* const kTokens[9] = {
        "headphone", "headset",    "earphone",  "earbud",  "earpiece",
        "handset",   "hands-free", "handsfree", "airpods",
    };
    for (size_t f = 0; f < 3U; ++f) {
        if (fields[f] == NULL) { continue; }
        for (size_t t = 0; t < 9U; ++t) {
            if (dish_pw_contains_ci(fields[f], kTokens[t])) { return true; }
        }
    }
    return false;
}

#ifdef DISH_HAS_PIPEWIRE_HEADERS

#include <dlfcn.h>
#include <pipewire/pipewire.h>
#include <pipewire/version.h>
#include <pthread.h>
#include <spa/param/audio/format-utils.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef void (*pw_init_fn)(int*, char***);
typedef struct pw_thread_loop* (*pw_thread_loop_new_fn)(const char*, const struct spa_dict*);
typedef void (*pw_thread_loop_destroy_fn)(struct pw_thread_loop*);
typedef int (*pw_thread_loop_start_fn)(struct pw_thread_loop*);
typedef void (*pw_thread_loop_stop_fn)(struct pw_thread_loop*);
typedef void (*pw_thread_loop_lock_fn)(struct pw_thread_loop*);
typedef void (*pw_thread_loop_unlock_fn)(struct pw_thread_loop*);
typedef struct pw_loop* (*pw_thread_loop_get_loop_fn)(struct pw_thread_loop*);
typedef struct pw_properties* (*pw_properties_new_fn)(const char*, ...);
typedef struct pw_stream* (*pw_stream_new_simple_fn)(struct pw_loop*, const char*,
                                                     struct pw_properties*,
                                                     const struct pw_stream_events*, void*);
typedef void (*pw_stream_destroy_fn)(struct pw_stream*);
typedef int (*pw_stream_connect_fn)(struct pw_stream*, enum pw_direction, uint32_t,
                                    enum pw_stream_flags, const struct spa_pod**, uint32_t);
typedef struct pw_buffer* (*pw_stream_dequeue_buffer_fn)(struct pw_stream*);
typedef int (*pw_stream_queue_buffer_fn)(struct pw_stream*, struct pw_buffer*);
typedef const struct pw_properties* (*pw_stream_get_properties_fn)(struct pw_stream*);
typedef struct pw_main_loop* (*pw_main_loop_new_fn)(const struct spa_dict*);
typedef void (*pw_main_loop_destroy_fn)(struct pw_main_loop*);
typedef struct pw_loop* (*pw_main_loop_get_loop_fn)(struct pw_main_loop*);
typedef int (*pw_main_loop_run_fn)(struct pw_main_loop*);
typedef int (*pw_main_loop_quit_fn)(struct pw_main_loop*);
typedef struct pw_context* (*pw_context_new_fn)(struct pw_loop*, struct pw_properties*, size_t);
typedef void (*pw_context_destroy_fn)(struct pw_context*);
typedef struct pw_core* (*pw_context_connect_fn)(struct pw_context*, struct pw_properties*, size_t);
typedef int (*pw_core_disconnect_fn)(struct pw_core*);
typedef void (*pw_proxy_destroy_fn)(struct pw_proxy*);

typedef struct PipeWireApi {
    void* lib;
    pw_init_fn init;
    pw_thread_loop_new_fn loopNew;
    pw_thread_loop_destroy_fn loopDestroy;
    pw_thread_loop_start_fn loopStart;
    pw_thread_loop_stop_fn loopStop;
    pw_thread_loop_lock_fn loopLock;
    pw_thread_loop_unlock_fn loopUnlock;
    pw_thread_loop_get_loop_fn loopGetLoop;
    pw_properties_new_fn propsNew;
    pw_stream_new_simple_fn streamNewSimple;
    pw_stream_destroy_fn streamDestroy;
    pw_stream_connect_fn streamConnect;
    pw_stream_dequeue_buffer_fn dequeueBuffer;
    pw_stream_queue_buffer_fn queueBuffer;
    // Optional cold-open symbols used to detect headphone/headset default sinks.
    pw_stream_get_properties_fn streamGetProps;
    pw_main_loop_new_fn mainLoopNew;
    pw_main_loop_destroy_fn mainLoopDestroy;
    pw_main_loop_get_loop_fn mainLoopGetLoop;
    pw_main_loop_run_fn mainLoopRun;
    pw_main_loop_quit_fn mainLoopQuit;
    pw_context_new_fn contextNew;
    pw_context_destroy_fn contextDestroy;
    pw_context_connect_fn contextConnect;
    pw_core_disconnect_fn coreDisconnect;
    pw_proxy_destroy_fn proxyDestroy;
    bool hasRegistryProbe;
} PipeWireApi;

struct DishPipeWireStream {
    PipeWireApi api;
    struct pw_thread_loop* loop;
    struct pw_stream* stream;
    struct pw_stream_events events;
    DishPipeWirePullFn pullFn;
    DishPipeWireDeviceLostFn deviceLostFn;
    DishPipeWireDeviceLostExFn deviceLostExFn;
    void* userdata;
    uint32_t channels;
    bool everStreaming;
    bool routedToHeadphones;
    _Atomic bool closing;
};

// libpipewire-0.3.so.0 + pw_init() are process-lifetime singletons: unloading
// libpipewire via dlclose() while SPA global state exists crashes subsequent
// stream opens. Load and initialize once per process.
static pthread_once_t g_pw_once = PTHREAD_ONCE_INIT;
static PipeWireApi g_pw_api;
static bool g_pw_loaded = false;

static bool load_pipewire_api(PipeWireApi* api) {
    memset(api, 0, sizeof(*api));
    api->lib = dlopen("libpipewire-0.3.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (api->lib == NULL) { return false; }

#define DISH_PW_SYM(field, name)                                                                   \
    do {                                                                                           \
        void* sym = dlsym(api->lib, name);                                                         \
        if (sym == NULL) {                                                                         \
            dlclose(api->lib);                                                                     \
            api->lib = NULL;                                                                       \
            return false;                                                                          \
        }                                                                                          \
        memcpy(&api->field, &sym, sizeof(sym));                                                    \
    } while (0)

#define DISH_PW_OPT_SYM(field, name)                                                               \
    do {                                                                                           \
        void* sym = dlsym(api->lib, name);                                                         \
        if (sym != NULL) { memcpy(&api->field, &sym, sizeof(sym)); }                               \
    } while (0)

    DISH_PW_SYM(init, "pw_init");
    DISH_PW_SYM(loopNew, "pw_thread_loop_new");
    DISH_PW_SYM(loopDestroy, "pw_thread_loop_destroy");
    DISH_PW_SYM(loopStart, "pw_thread_loop_start");
    DISH_PW_SYM(loopStop, "pw_thread_loop_stop");
    DISH_PW_SYM(loopLock, "pw_thread_loop_lock");
    DISH_PW_SYM(loopUnlock, "pw_thread_loop_unlock");
    DISH_PW_SYM(loopGetLoop, "pw_thread_loop_get_loop");
    DISH_PW_SYM(propsNew, "pw_properties_new");
    DISH_PW_SYM(streamNewSimple, "pw_stream_new_simple");
    DISH_PW_SYM(streamDestroy, "pw_stream_destroy");
    DISH_PW_SYM(streamConnect, "pw_stream_connect");
    DISH_PW_SYM(dequeueBuffer, "pw_stream_dequeue_buffer");
    DISH_PW_SYM(queueBuffer, "pw_stream_queue_buffer");

    DISH_PW_OPT_SYM(streamGetProps, "pw_stream_get_properties");
    DISH_PW_OPT_SYM(mainLoopNew, "pw_main_loop_new");
    DISH_PW_OPT_SYM(mainLoopDestroy, "pw_main_loop_destroy");
    DISH_PW_OPT_SYM(mainLoopGetLoop, "pw_main_loop_get_loop");
    DISH_PW_OPT_SYM(mainLoopRun, "pw_main_loop_run");
    DISH_PW_OPT_SYM(mainLoopQuit, "pw_main_loop_quit");
    DISH_PW_OPT_SYM(contextNew, "pw_context_new");
    DISH_PW_OPT_SYM(contextDestroy, "pw_context_destroy");
    DISH_PW_OPT_SYM(contextConnect, "pw_context_connect");
    DISH_PW_OPT_SYM(coreDisconnect, "pw_core_disconnect");
    DISH_PW_OPT_SYM(proxyDestroy, "pw_proxy_destroy");
#undef DISH_PW_OPT_SYM
#undef DISH_PW_SYM

    api->hasRegistryProbe = (api->mainLoopNew != NULL) && (api->mainLoopDestroy != NULL) &&
                            (api->mainLoopGetLoop != NULL) && (api->mainLoopRun != NULL) &&
                            (api->mainLoopQuit != NULL) && (api->contextNew != NULL) &&
                            (api->contextDestroy != NULL) && (api->contextConnect != NULL) &&
                            (api->coreDisconnect != NULL) && (api->proxyDestroy != NULL);
    return true;
}

typedef struct DishPwSinkProbe {
    const PipeWireApi* api;
    struct pw_main_loop* loop;
    int syncSeq;
    long bestPriority;
    bool bestIsHeadphone;
} DishPwSinkProbe;

static void on_probe_global(void* data, uint32_t id, uint32_t permissions, const char* type,
                            uint32_t version, const struct spa_dict* props) {
    (void)id;
    (void)permissions;
    (void)version;
    DishPwSinkProbe* probe = (DishPwSinkProbe*)data;
    if (probe == NULL || type == NULL || props == NULL) { return; }
    if (strcmp(type, PW_TYPE_INTERFACE_Node) != 0) { return; }

    const char* mediaClass = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    if (mediaClass == NULL || strcmp(mediaClass, "Audio/Sink") != 0) { return; }

    const char* prioStr = spa_dict_lookup(props, "priority.session");
    long prio = 0;
    if (prioStr != NULL) { prio = strtol(prioStr, NULL, 10); }

    const char* formFactor = spa_dict_lookup(props, "device.form-factor");
    const char* desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
    const char* icon = spa_dict_lookup(props, "device.icon-name");
    const bool isHeadphone = dish_pw_is_headphone_hint(formFactor, desc, icon);

    if (prio > probe->bestPriority) {
        probe->bestPriority = prio;
        probe->bestIsHeadphone = isHeadphone;
    }
}

static void on_probe_core_done(void* data, uint32_t id, int seq) {
    DishPwSinkProbe* probe = (DishPwSinkProbe*)data;
    if (probe != NULL && id == PW_ID_CORE && seq == probe->syncSeq) {
        probe->api->mainLoopQuit(probe->loop);
    }
}

static void on_probe_core_error(void* data, uint32_t id, int seq, int res, const char* message) {
    (void)id;
    (void)seq;
    (void)res;
    (void)message;
    DishPwSinkProbe* probe = (DishPwSinkProbe*)data;
    if (probe != NULL) { probe->api->mainLoopQuit(probe->loop); }
}

// Cold-open sink probe (runs strictly outside on_pw_process): inspects the
// highest-priority Audio/Sink's device.form-factor / description / icon-name so
// an unplug of personal headphones pauses instead of spilling onto speakers.
static bool probe_default_sink_is_headphone(const PipeWireApi* api) {
    if (api == NULL || !api->hasRegistryProbe) { return false; }

    struct pw_main_loop* loop = api->mainLoopNew(NULL);
    if (loop == NULL) { return false; }

    struct pw_context* ctx = api->contextNew(api->mainLoopGetLoop(loop), NULL, 0);
    if (ctx == NULL) {
        api->mainLoopDestroy(loop);
        return false;
    }

    struct pw_core* core = api->contextConnect(ctx, NULL, 0);
    if (core == NULL) {
        api->contextDestroy(ctx);
        api->mainLoopDestroy(loop);
        return false;
    }

    struct pw_registry* reg = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
    if (reg == NULL) {
        api->coreDisconnect(core);
        api->contextDestroy(ctx);
        api->mainLoopDestroy(loop);
        return false;
    }

    DishPwSinkProbe probe;
    memset(&probe, 0, sizeof(probe));
    probe.api = api;
    probe.loop = loop;
    probe.bestPriority = -1;
    probe.bestIsHeadphone = false;

    static const struct pw_registry_events kRegEvents = {
        PW_VERSION_REGISTRY_EVENTS,
        .global = on_probe_global,
    };
    static const struct pw_core_events kCoreEvents = {
        PW_VERSION_CORE_EVENTS,
        .done = on_probe_core_done,
        .error = on_probe_core_error,
    };

    struct spa_hook regListener;
    struct spa_hook coreListener;
    memset(&regListener, 0, sizeof(regListener));
    memset(&coreListener, 0, sizeof(coreListener));
    pw_registry_add_listener(reg, &regListener, &kRegEvents, &probe);
    pw_core_add_listener(core, &coreListener, &kCoreEvents, &probe);

    probe.syncSeq = pw_core_sync(core, PW_ID_CORE, 0);
    if (probe.syncSeq >= 0) { api->mainLoopRun(loop); }

    spa_hook_remove(&coreListener);
    spa_hook_remove(&regListener);
    api->proxyDestroy((struct pw_proxy*)reg);
    api->coreDisconnect(core);
    api->contextDestroy(ctx);
    api->mainLoopDestroy(loop);
    return probe.bestIsHeadphone;
}

static void init_pipewire_once(void) {
    if (load_pipewire_api(&g_pw_api)) {
        g_pw_api.init(NULL, NULL);
        g_pw_loaded = true;
    }
}

static void on_pw_process(void* userdata) {
    DishPipeWireStream* self = (DishPipeWireStream*)userdata;
    struct pw_buffer* pwBuf = self->api.dequeueBuffer(self->stream);
    if (pwBuf == NULL) { return; }

    struct spa_buffer* spaBuf = pwBuf->buffer;
    if (spaBuf == NULL || spaBuf->n_datas == 0 || spaBuf->datas[0].data == NULL) {
        self->api.queueBuffer(self->stream, pwBuf);
        return;
    }

    const uint32_t stride = (uint32_t)(sizeof(int16_t) * self->channels);
    const uint32_t maxFrames = spaBuf->datas[0].maxsize / stride;
    uint32_t wantFrames = 240U;
#if defined(PW_CHECK_VERSION) && PW_CHECK_VERSION(0, 3, 49)
    if (pwBuf->requested > 0) {
        wantFrames =
            pwBuf->requested > (uint64_t)maxFrames ? maxFrames : (uint32_t)pwBuf->requested;
    }
#endif
    if (wantFrames > maxFrames) { wantFrames = maxFrames; }

    if (wantFrames > 0 && self->pullFn != NULL) {
        self->pullFn(self->userdata, (int16_t*)spaBuf->datas[0].data, wantFrames);
    }

    spaBuf->datas[0].chunk->offset = 0;
    spaBuf->datas[0].chunk->stride = (int32_t)stride;
    spaBuf->datas[0].chunk->size = wantFrames * stride;
    self->api.queueBuffer(self->stream, pwBuf);
}

static void notify_stream_lost(DishPipeWireStream* self, DishPipeWireLossCause cause) {
    if (self->deviceLostExFn != NULL) {
        self->deviceLostExFn(self->userdata, cause);
    } else if (self->deviceLostFn != NULL) {
        self->deviceLostFn(self->userdata);
    }
}

static void on_pw_state_changed(void* userdata, enum pw_stream_state oldState,
                                enum pw_stream_state state, const char* error) {
    if (oldState == state) { return; }
    DishPipeWireStream* self = (DishPipeWireStream*)userdata;
    if (state == PW_STREAM_STATE_STREAMING) {
        self->everStreaming = true;
        if (self->api.streamGetProps != NULL) {
            const struct pw_properties* props = self->api.streamGetProps(self->stream);
            if (props != NULL) {
                const struct spa_dict* d = &props->dict;
                if (dish_pw_is_headphone_hint(spa_dict_lookup(d, "device.form-factor"),
                                              spa_dict_lookup(d, PW_KEY_NODE_DESCRIPTION),
                                              spa_dict_lookup(d, "device.icon-name"))) {
                    self->routedToHeadphones = true;
                }
            }
        }
        return;
    }
    const bool closing = atomic_load_explicit(&self->closing, memory_order_acquire);
    if (closing) { return; }

    if (!self->everStreaming) {
        // Pre-streaming ERROR (e.g. daemon unreachable or format rejected):
        // signal immediate fallback to SDL2 rather than hanging silently.
        if (state == PW_STREAM_STATE_ERROR || error != NULL) {
            notify_stream_lost(self, DISH_PW_LOSS_PRE_STREAM_ERROR);
        }
        return;
    }

    const bool lost = (state == PW_STREAM_STATE_ERROR) || (state == PW_STREAM_STATE_UNCONNECTED) ||
                      (error != NULL);
    if (lost) {
        const DishPipeWireLossCause cause =
            self->routedToHeadphones ? DISH_PW_LOSS_HEADPHONE_UNPLUGGED : DISH_PW_LOSS_TRANSIENT;
        notify_stream_lost(self, cause);
    }
}

static DishPipeWireStream* open_stream_impl(DishPipeWirePullFn pullFn,
                                            DishPipeWireDeviceLostFn deviceLostFn,
                                            DishPipeWireDeviceLostExFn deviceLostExFn,
                                            void* userdata, uint32_t channels) {
    pthread_once(&g_pw_once, init_pipewire_once);
    if (!g_pw_loaded) { return NULL; }

    const uint32_t ch = (channels == 6U || channels == 8U) ? channels : 2U;

    DishPipeWireStream* self = (DishPipeWireStream*)calloc(1, sizeof(DishPipeWireStream));
    if (self == NULL) { return NULL; }

    self->api = g_pw_api;
    self->pullFn = pullFn;
    self->deviceLostFn = deviceLostFn;
    self->deviceLostExFn = deviceLostExFn;
    self->userdata = userdata;
    self->channels = ch;
    self->routedToHeadphones = probe_default_sink_is_headphone(&self->api);
    atomic_init(&self->closing, false);

    self->loop = self->api.loopNew("dish-screen-audio", NULL);
    if (self->loop == NULL) {
        free(self);
        return NULL;
    }

    self->events.version = PW_VERSION_STREAM_EVENTS;
    self->events.process = on_pw_process;
    self->events.state_changed = on_pw_state_changed;

    // node.dont-reconnect = "true" keeps WirePlumber from silently moving the
    // stream onto built-in speakers when headphones disappear (D-91), while
    // retaining PW_STREAM_FLAG_AUTOCONNECT for initial routing on PipeWire
    // 0.3.48 (Ubuntu 22.04 AppImage) and Flatpak.
    struct pw_properties* props =
        self->api.propsNew(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
                           PW_KEY_MEDIA_ROLE, "Game", PW_KEY_APP_NAME, "Dish", PW_KEY_NODE_LATENCY,
                           "240/48000", "node.dont-reconnect", "true", (const char*)NULL);

    self->stream = self->api.streamNewSimple(self->api.loopGetLoop(self->loop), "Dish PC sound",
                                             props, &self->events, self);
    if (self->stream == NULL) {
        self->api.loopDestroy(self->loop);
        free(self);
        return NULL;
    }

    uint8_t podBuf[384];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(podBuf, sizeof(podBuf));
    struct spa_audio_info_raw info;
    memset(&info, 0, sizeof(info));
    info.format = SPA_AUDIO_FORMAT_S16;
    info.channels = ch;
    info.rate = 48000;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    if (ch == 6U) {
        info.position[2] = SPA_AUDIO_CHANNEL_FC;
        info.position[3] = SPA_AUDIO_CHANNEL_LFE;
        info.position[4] = SPA_AUDIO_CHANNEL_RL;
        info.position[5] = SPA_AUDIO_CHANNEL_RR;
    } else if (ch == 8U) {
        info.position[2] = SPA_AUDIO_CHANNEL_FC;
        info.position[3] = SPA_AUDIO_CHANNEL_LFE;
        info.position[4] = SPA_AUDIO_CHANNEL_RL;
        info.position[5] = SPA_AUDIO_CHANNEL_RR;
        info.position[6] = SPA_AUDIO_CHANNEL_SL;
        info.position[7] = SPA_AUDIO_CHANNEL_SR;
    }

    const struct spa_pod* params[1];
    params[0] = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);

    const enum pw_stream_flags flags = (enum pw_stream_flags)(
        PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS);
    if (self->api.streamConnect(self->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) <
        0) {
        self->api.streamDestroy(self->stream);
        self->api.loopDestroy(self->loop);
        free(self);
        return NULL;
    }

    if (self->api.loopStart(self->loop) < 0) {
        self->api.streamDestroy(self->stream);
        self->api.loopDestroy(self->loop);
        free(self);
        return NULL;
    }

    return self;
}

DishPipeWireStream* dish_pw_stream_open_ex(DishPipeWirePullFn pullFn,
                                           DishPipeWireDeviceLostExFn deviceLostFn, void* userdata,
                                           uint32_t channels) {
    return open_stream_impl(pullFn, NULL, deviceLostFn, userdata, channels);
}

DishPipeWireStream* dish_pw_stream_open_channels(DishPipeWirePullFn pullFn,
                                                 DishPipeWireDeviceLostFn deviceLostFn,
                                                 void* userdata, uint32_t channels) {
    return open_stream_impl(pullFn, deviceLostFn, NULL, userdata, channels);
}

DishPipeWireStream* dish_pw_stream_open(DishPipeWirePullFn pullFn,
                                        DishPipeWireDeviceLostFn deviceLostFn, void* userdata) {
    return open_stream_impl(pullFn, deviceLostFn, NULL, userdata, 2U);
}

void dish_pw_stream_close(DishPipeWireStream* stream) {
    if (stream == NULL) { return; }
    atomic_store_explicit(&stream->closing, true, memory_order_release);
    stream->api.loopStop(stream->loop);
    stream->api.streamDestroy(stream->stream);
    stream->api.loopDestroy(stream->loop);
    free(stream);
}

#endif
