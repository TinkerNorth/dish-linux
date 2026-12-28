// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen PipeWire 5 ms low-latency playback bridge (2.0 / 5.1 / 7.1).
// Compiled only when libpipewire-0.3 headers are found at configure time, with
// ZERO link-time dependency on libpipewire-0.3.so.0 (resolved via dlopen at
// runtime so Flatpak / PulseAudio / ALSA systems fall back seamlessly to SDL2).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DishPipeWireStream DishPipeWireStream;

typedef enum DishPipeWireLossCause {
    DISH_PW_LOSS_TRANSIENT = 0,
    DISH_PW_LOSS_HEADPHONE_UNPLUGGED = 1,
    DISH_PW_LOSS_PRE_STREAM_ERROR = 2,
} DishPipeWireLossCause;

typedef void (*DishPipeWirePullFn)(void* userdata, int16_t* dstInterleaved, size_t frames);
typedef void (*DishPipeWireDeviceLostFn)(void* userdata);
typedef void (*DishPipeWireDeviceLostExFn)(void* userdata, DishPipeWireLossCause cause);

// Case-insensitive ASCII substring matcher used by cold-open PipeWire sink
// inspection and unit tests to distinguish personal headphone/headset sinks
// (which MUST NOT spill onto speakers on unplug, D-91) from HDMI/TV/speaker
// sinks (which MAY transiently recover across mode/EDID switches).
#ifdef __cplusplus
#define DISH_PW_U8(x) static_cast<unsigned char>(x)
#else
#define DISH_PW_U8(x) ((unsigned char)(x))
#endif

static inline bool dish_pw_contains_ci(const char* haystack, const char* needle) {
    if (haystack == NULL || needle == NULL || needle[0] == '\0') { return false; }
    for (const char* h = haystack; *h != '\0'; ++h) {
        const char* p = h;
        const char* q = needle;
        while (*p != '\0' && *q != '\0') {
            unsigned char cp = DISH_PW_U8(*p);
            unsigned char cq = DISH_PW_U8(*q);
            if (cp >= 'A' && cp <= 'Z') { cp = DISH_PW_U8(cp + ('a' - 'A')); }
            if (cq >= 'A' && cq <= 'Z') { cq = DISH_PW_U8(cq + ('a' - 'A')); }
            if (cp != cq) { break; }
            ++p;
            ++q;
        }
        if (*q == '\0') { return true; }
    }
    return false;
}

#undef DISH_PW_U8

static inline bool dish_pw_is_headphone_hint(const char* formFactor, const char* description,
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
// Opens a 48 kHz S16LE PipeWire stream with PW_KEY_NODE_LATENCY = "240/48000"
// (5 ms) and node.dont-reconnect = "true" supporting 2, 6 (5.1), or 8 (7.1)
// channels. Keeps PW_STREAM_FLAG_AUTOCONNECT for initial routing compatibility
// with PipeWire 0.3.48+ / WirePlumber while preventing silent speaker spillover
// on headphone unplug. Returns NULL if libpipewire-0.3.so.0 or a PipeWire
// daemon is unavailable.
DishPipeWireStream* dish_pw_stream_open_ex(DishPipeWirePullFn pullFn,
                                           DishPipeWireDeviceLostExFn deviceLostFn, void* userdata,
                                           uint32_t channels);

DishPipeWireStream* dish_pw_stream_open_channels(DishPipeWirePullFn pullFn,
                                                 DishPipeWireDeviceLostFn deviceLostFn,
                                                 void* userdata, uint32_t channels);

DishPipeWireStream* dish_pw_stream_open(DishPipeWirePullFn pullFn,
                                        DishPipeWireDeviceLostFn deviceLostFn, void* userdata);

void dish_pw_stream_close(DishPipeWireStream* stream);
#elif defined(__cplusplus)
inline DishPipeWireStream* dish_pw_stream_open_ex(DishPipeWirePullFn, DishPipeWireDeviceLostExFn,
                                                  void*, uint32_t) noexcept {
    return nullptr;
}

inline DishPipeWireStream* dish_pw_stream_open_channels(DishPipeWirePullFn,
                                                        DishPipeWireDeviceLostFn, void*,
                                                        uint32_t) noexcept {
    return nullptr;
}

inline DishPipeWireStream* dish_pw_stream_open(DishPipeWirePullFn, DishPipeWireDeviceLostFn,
                                               void*) noexcept {
    return nullptr;
}

inline void dish_pw_stream_close(DishPipeWireStream*) noexcept {}
#endif

#ifdef __cplusplus
}
#endif
