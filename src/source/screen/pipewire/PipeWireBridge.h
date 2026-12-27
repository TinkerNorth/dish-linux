// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen PipeWire 5 ms low-latency playback bridge (2.0 / 5.1 / 7.1).
// Compiled only when libpipewire-0.3 headers are found at configure time, with
// ZERO link-time dependency on libpipewire-0.3.so.0 (resolved via dlopen at
// runtime so Flatpak / PulseAudio / ALSA systems fall back seamlessly to SDL2).

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DishPipeWireStream DishPipeWireStream;

typedef void (*DishPipeWirePullFn)(void* userdata, int16_t* dstInterleaved, size_t frames);
typedef void (*DishPipeWireDeviceLostFn)(void* userdata);

#ifdef DISH_HAS_PIPEWIRE_HEADERS
// Opens a 48 kHz S16LE PipeWire stream with PW_KEY_NODE_LATENCY = "240/48000"
// (5 ms) supporting 2, 6 (5.1), or 8 (7.1) channels. Returns NULL if
// libpipewire-0.3.so.0 or a PipeWire daemon is unavailable.
DishPipeWireStream* dish_pw_stream_open_channels(DishPipeWirePullFn pullFn,
                                                 DishPipeWireDeviceLostFn deviceLostFn,
                                                 void* userdata, uint32_t channels);

DishPipeWireStream* dish_pw_stream_open(DishPipeWirePullFn pullFn,
                                        DishPipeWireDeviceLostFn deviceLostFn, void* userdata);

void dish_pw_stream_close(DishPipeWireStream* stream);
#elif defined(__cplusplus)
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
