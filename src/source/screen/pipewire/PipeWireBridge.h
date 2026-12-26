// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Runtime-dlopen PipeWire 5 ms low-latency stereo playback bridge.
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

typedef void (*DishPipeWirePullFn)(void* userdata, int16_t* dstInterleavedStereo, size_t frames);
typedef void (*DishPipeWireDeviceLostFn)(void* userdata);

#ifdef DISH_HAS_PIPEWIRE_HEADERS
// Opens a 48 kHz stereo S16LE PipeWire stream with PW_KEY_NODE_LATENCY =
// "240/48000" (5 ms). Returns NULL if libpipewire-0.3.so.0 or a PipeWire daemon
// is unavailable so the caller can fall back seamlessly to SDL2 callback mode.
DishPipeWireStream* dish_pw_stream_open(DishPipeWirePullFn pullFn,
                                        DishPipeWireDeviceLostFn deviceLostFn, void* userdata);

void dish_pw_stream_close(DishPipeWireStream* stream);
#elif defined(__cplusplus)
inline DishPipeWireStream* dish_pw_stream_open(DishPipeWirePullFn, DishPipeWireDeviceLostFn,
                                               void*) noexcept {
    return nullptr;
}

inline void dish_pw_stream_close(DishPipeWireStream*) noexcept {}
#endif

#ifdef __cplusplus
}
#endif
