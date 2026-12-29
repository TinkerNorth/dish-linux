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

// NOLINTBEGIN(modernize-use-using,performance-enum-size)
typedef struct DishPipeWireStream DishPipeWireStream;
typedef struct DishPipeWireProbeCancel DishPipeWireProbeCancel;

typedef enum DishPipeWireLossCause {
    DISH_PW_LOSS_TRANSIENT = 0,
    DISH_PW_LOSS_HEADPHONE_UNPLUGGED = 1,
    DISH_PW_LOSS_PRE_STREAM_ERROR = 2,
} DishPipeWireLossCause;

typedef struct DishPipeWireSinkInfo {
    bool valid;
    bool isRemovableHeadphone;
    bool timedOut;
    uint32_t channels;
    char description[128];
    char nodeName[128];
} DishPipeWireSinkInfo;

typedef void (*DishPipeWirePullFn)(void* userdata, int16_t* dstInterleaved, size_t frames);
typedef void (*DishPipeWireDeviceLostFn)(void* userdata);
typedef void (*DishPipeWireDeviceLostExFn)(void* userdata, DishPipeWireLossCause cause);
typedef bool (*DishPipeWireExtractSinkNameFn)(const char* jsonValue, char* outName, size_t outSize);
// NOLINTEND(modernize-use-using,performance-enum-size)

// Case-insensitive ASCII substring matcher implemented in PipeWireBridge.c
// (always compiled into dish_pw_bridge) to distinguish personal headphone and
// headset sinks (which MUST NOT spill onto speakers on unplug, D-91) from
// HDMI/TV/speaker sinks.
bool dish_pw_is_headphone_hint(const char* formFactor, const char* description,
                               const char* iconName);

// Pure policy helper (DESK-EDGE-11 / DIV-LIN-06): set node.dont-reconnect ONLY
// for RecoverOrStop streams routed to a removable personal headphone/headset.
bool dish_pw_should_set_dont_reconnect(bool recoverOrStopPolicy, bool isRemovableHeadphone);

// Clamps PipeWire registry probe timeout into [10, 250] ms (default 250 ms).
uint32_t dish_pw_clamp_probe_timeout_ms(uint32_t requestedMs);

// Registers the C++ JSON parser callback (backed by QJsonDocument) used by
// dish_pw_extract_metadata_sink_name() to parse default.audio.sink payloads.
void dish_pw_set_metadata_sink_name_extractor(DishPipeWireExtractSinkNameFn fn);

// Parses PipeWire default.audio.sink JSON payload {"name":"<sink>"} into outName.
bool dish_pw_extract_metadata_sink_name(const char* jsonValue, char* outName, size_t outSize);

// Parses PipeWire Audio/Sink channel count from audio.channels or audio.position
// into the normalized Dish channel ladder {2, 6, 8}.
uint32_t dish_pw_parse_sink_channels(const char* audioChannelsProp, const char* audioPositionProp);

// Thread-safe cancellation token for dish_pw_probe_default_sink_cancellable().
// Signalling wakes an active pw_main_loop_run() via pw_loop_signal_event() in
// < 1 ms so owner destructors never stall for the 250 ms probe timeout.
// Destroy strictly after the probe thread has joined.
DishPipeWireProbeCancel* dish_pw_probe_cancel_create(void);
void dish_pw_probe_cancel_signal(DishPipeWireProbeCancel* cancel);
void dish_pw_probe_cancel_destroy(DishPipeWireProbeCancel* cancel);

#ifdef DISH_HAS_PIPEWIRE_HEADERS
// Bounded (<= 250 ms) cold PipeWire default.audio.sink probe. Call strictly off
// the GUI thread and outside real-time audio callbacks.
bool dish_pw_probe_default_sink(DishPipeWireSinkInfo* outInfo, uint32_t timeoutMs);
bool dish_pw_probe_default_sink_cancellable(DishPipeWireSinkInfo* outInfo, uint32_t timeoutMs,
                                            DishPipeWireProbeCancel* cancel);

// Opens a 48 kHz S16LE PipeWire stream with PW_KEY_NODE_LATENCY = "240/48000"
// (5 ms) supporting 2, 6 (5.1), or 8 (7.1) channels. Sets
// node.dont-reconnect = "true" ONLY when allowDontReconnectForHeadphones is
// true AND the active sink is a removable headphone/headset (DESK-EDGE-11).
// Returns NULL if libpipewire-0.3.so.0 or a PipeWire daemon is unavailable.
DishPipeWireStream* dish_pw_stream_open_v2(DishPipeWirePullFn pullFn,
                                           DishPipeWireDeviceLostExFn deviceLostFn, void* userdata,
                                           uint32_t channels, bool allowDontReconnectForHeadphones,
                                           DishPipeWireSinkInfo* outSinkInfo);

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
inline bool dish_pw_probe_default_sink(DishPipeWireSinkInfo* outInfo, uint32_t) noexcept {
    if (outInfo != nullptr) { *outInfo = DishPipeWireSinkInfo{}; }
    return false;
}

inline bool dish_pw_probe_default_sink_cancellable(DishPipeWireSinkInfo* outInfo, uint32_t,
                                                   DishPipeWireProbeCancel*) noexcept {
    if (outInfo != nullptr) { *outInfo = DishPipeWireSinkInfo{}; }
    return false;
}

inline DishPipeWireStream* dish_pw_stream_open_v2(DishPipeWirePullFn, DishPipeWireDeviceLostExFn,
                                                  void*, uint32_t, bool,
                                                  DishPipeWireSinkInfo* outSinkInfo) noexcept {
    if (outSinkInfo != nullptr) { *outSinkInfo = DishPipeWireSinkInfo{}; }
    return nullptr;
}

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
