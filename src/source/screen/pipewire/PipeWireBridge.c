// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/pipewire/PipeWireBridge.h"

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
} PipeWireApi;

struct DishPipeWireStream {
    PipeWireApi api;
    struct pw_thread_loop* loop;
    struct pw_stream* stream;
    struct pw_stream_events events;
    DishPipeWirePullFn pullFn;
    DishPipeWireDeviceLostFn deviceLostFn;
    void* userdata;
    uint32_t channels;
    bool everStreaming;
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
#undef DISH_PW_SYM

    return true;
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

static void on_pw_state_changed(void* userdata, enum pw_stream_state oldState,
                                enum pw_stream_state state, const char* error) {
    if (oldState == state) { return; }
    DishPipeWireStream* self = (DishPipeWireStream*)userdata;
    if (state == PW_STREAM_STATE_STREAMING) {
        self->everStreaming = true;
        return;
    }
    const bool closing = atomic_load_explicit(&self->closing, memory_order_acquire);
    const bool lost = (state == PW_STREAM_STATE_ERROR) ||
                      (state == PW_STREAM_STATE_UNCONNECTED) || (error != NULL);
    if (!closing && self->everStreaming && lost) {
        if (self->deviceLostFn != NULL) { self->deviceLostFn(self->userdata); }
    }
}

DishPipeWireStream* dish_pw_stream_open_channels(DishPipeWirePullFn pullFn,
                                                 DishPipeWireDeviceLostFn deviceLostFn,
                                                 void* userdata, uint32_t channels) {
    pthread_once(&g_pw_once, init_pipewire_once);
    if (!g_pw_loaded) { return NULL; }

    const uint32_t ch = (channels == 6U || channels == 8U) ? channels : 2U;

    DishPipeWireStream* self = (DishPipeWireStream*)calloc(1, sizeof(DishPipeWireStream));
    if (self == NULL) { return NULL; }

    self->api = g_pw_api;
    self->pullFn = pullFn;
    self->deviceLostFn = deviceLostFn;
    self->userdata = userdata;
    self->channels = ch;
    atomic_init(&self->closing, false);

    self->loop = self->api.loopNew("dish-screen-audio", NULL);
    if (self->loop == NULL) {
        free(self);
        return NULL;
    }

    self->events.version = PW_VERSION_STREAM_EVENTS;
    self->events.process = on_pw_process;
    self->events.state_changed = on_pw_state_changed;

    struct pw_properties* props = self->api.propsNew(
        PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Game",
        PW_KEY_APP_NAME, "Dish", PW_KEY_NODE_LATENCY, "240/48000", (const char*)NULL);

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

DishPipeWireStream* dish_pw_stream_open(DishPipeWirePullFn pullFn,
                                        DishPipeWireDeviceLostFn deviceLostFn, void* userdata) {
    return dish_pw_stream_open_channels(pullFn, deviceLostFn, userdata, 2U);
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
