// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Low-latency 48 kHz stereo 5 ms (240 frames) screen-sound audio playback.
// Uses a lock-free SPSC PlaybackBuffer pulled by ThreadRole::ScreenAudio:
//   1. Native PipeWire via runtime dlopen("libpipewire-0.3.so.0") with
//      PW_KEY_NODE_LATENCY = "240/48000".
//   2. Seamless fallback to SDL2 callback-mode default device (covers Flatpak
//      pipewire-pulse, PulseAudio, ALSA with zero extra link dependencies).
// Detects audio device removal / sink loss and triggers onDeviceLost() so the
// coordinator writes POST /api/screen {"audio":"none"} (never "picture").

#pragma once

#include "core/screen/PlaybackBuffer.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/ViewerLink.h"
#include "source/screen/pipewire/PipeWireBridge.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/system/ThreadPriority.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

namespace dish::source::screen {

enum class AudioOutputBackend : std::uint8_t {
    None,
    PipeWire,
    Sdl2,
    ManualTest, // Headless deterministic test mode (pullSamples driven directly)
};

constexpr const char* audioOutputBackendName(AudioOutputBackend backend) noexcept {
    switch (backend) {
    case AudioOutputBackend::None:
        return "none";
    case AudioOutputBackend::PipeWire:
        return "pipewire";
    case AudioOutputBackend::Sdl2:
        return "sdl2";
    case AudioOutputBackend::ManualTest:
        return "manual";
    }
    return "none";
}

class ScreenAudioOutput {
  public:
    enum class EndpointLossPolicy : std::uint8_t {
        // Reopens transiently lost PipeWire/SDL streams (e.g. HDMI mode/EDID switches)
        // up to a bounded retry count before reporting device loss.
        RecoverOrStop,
        // Keeps retrying backend reopen across endpoint/HDMI switches (Moonlight).
        AlwaysRecover,
        // Reports device loss immediately without attempting reopen.
        StopImmediately,
    };

    static constexpr int kMaxTransientRecoverAttempts = 6;

    static constexpr int transientRecoverDelayMs(int failedAttempt) noexcept {
        constexpr int kScheduleMs[kMaxTransientRecoverAttempts] = {100, 200, 400, 800, 1000, 1000};
        if (failedAttempt <= 0) { return kScheduleMs[0]; }
        if (failedAttempt >= kMaxTransientRecoverAttempts) {
            return kScheduleMs[kMaxTransientRecoverAttempts - 1];
        }
        return kScheduleMs[failedAttempt];
    }

    static constexpr bool shouldAttemptReopen(EndpointLossPolicy policy,
                                              int failedAttempts) noexcept {
        if (policy == EndpointLossPolicy::AlwaysRecover) { return true; }
        if (policy == EndpointLossPolicy::RecoverOrStop) {
            return failedAttempts < kMaxTransientRecoverAttempts;
        }
        return false;
    }

    // D-91 privacy guard: headphone unplugs NEVER reopen onto speakers even
    // under RecoverOrStop or AlwaysRecover; pre-stream PipeWire errors always
    // fall back to SDL2 once.
    static constexpr bool shouldReopenForLoss(EndpointLossPolicy policy,
                                              DishPipeWireLossCause cause,
                                              int failedAttempts) noexcept {
        if (cause == DISH_PW_LOSS_HEADPHONE_UNPLUGGED) { return false; }
        if (cause == DISH_PW_LOSS_PRE_STREAM_ERROR) { return true; }
        return shouldAttemptReopen(policy, failedAttempts);
    }

    // DESK-EDGE-11 / DIV-LIN-06: set PipeWire node.dont-reconnect ONLY when
    // RecoverOrStop is routed to a removable headphone/headset sink so HDMI and
    // desktop speakers reconnect cleanly across mode/EDID switches.
    static constexpr bool shouldSetDontReconnect(EndpointLossPolicy policy,
                                                 bool isRemovableHeadphone) noexcept {
        return policy == EndpointLossPolicy::RecoverOrStop && isRemovableHeadphone;
    }

    // DESK-EDGE-12: initializes SDL_INIT_AUDIO once on the GUI thread during
    // startup so dish-sound-dec never races SDL_InitSubSystem/SDL_QuitSubSystem
    // against SdlInput. Idempotent and safe to call multiple times on GUI.
    static bool ensureSdlAudioInitializedOnGuiThread() noexcept;

    // Bounded (<= 250 ms) PipeWire default.audio.sink probe (run off GUI thread).
    static DishPipeWireSinkInfo probeDefaultOutputSink(std::uint32_t timeoutMs = 250U) noexcept;
    static DishPipeWireSinkInfo
    probeDefaultOutputSinkCancellable(std::uint32_t timeoutMs,
                                      DishPipeWireProbeCancel* cancel) noexcept;

    // Zero-allocation ITU-R BS.775 stereo fold-down used when SDL2 fallback
    // cannot open a 6- or 8-channel device.
    static void foldDownToStereo(const std::int16_t* src, std::size_t srcChannels,
                                 std::int16_t* dstStereo, std::size_t frames) noexcept;

    using DeviceLostCallback = std::function<void()>;

    ScreenAudioOutput(dish::screen::SoundLink& link, DeviceLostCallback onDeviceLost = {},
                      PriorityRequester* priority = nullptr, int externalWakeFd = -1,
                      std::size_t channels = dish::screen::kSoundChannels,
                      EndpointLossPolicy lossPolicy = EndpointLossPolicy::RecoverOrStop);
    ~ScreenAudioOutput();

    ScreenAudioOutput(const ScreenAudioOutput&) = delete;
    ScreenAudioOutput& operator=(const ScreenAudioOutput&) = delete;

    // Starts the decode pump and opens PipeWire (or SDL2 fallback).
    // If `headlessManual` is true, skips OS audio device open so unit tests and
    // DishLockLawTests can drive pullSamples() directly on ThreadRole::ScreenAudio.
    bool start(bool headlessManual = false);
    void stop();

    // Non-blocking wake called by ScreenMediaReceiver::wakes.soundReady.
    void wake() const noexcept { signalWakeFd(wakeFd_); }

    // Hot-path audio callback entrypoint (runs on ThreadRole::ScreenAudio with
    // zero locks and zero heap allocations).
    void pullSamples(std::int16_t* dstInterleavedStereo, std::size_t frames) noexcept;

    // Invoked by the SDL2 event watch on SDL_AUDIODEVICEREMOVED.
    void onSdlAudioDeviceRemoved(std::uint32_t deviceId) noexcept;

    AudioOutputBackend backend() const noexcept { return backend_.load(std::memory_order_acquire); }
    bool isPlaying() const noexcept {
        return backend() != AudioOutputBackend::None &&
               !localMuted_.load(std::memory_order_acquire);
    }
    void setLocalMuted(bool muted) noexcept { localMuted_.store(muted, std::memory_order_release); }
    bool isLocalMuted() const noexcept { return localMuted_.load(std::memory_order_acquire); }
    std::size_t waitingFrames() const noexcept { return playback_.waitingFrames(); }
    std::uint32_t wantedFrames() const noexcept { return playback_.wantedFrames(); }
    std::uint32_t underruns() const noexcept { return playback_.timesDry(); }
    std::size_t channels() const noexcept { return channels_.load(std::memory_order_acquire); }
    double driftRatio() const noexcept { return playback_.currentDriftRatio(); }
    std::uint32_t activeEndpointChannels() const noexcept {
        return endpointChannels_.load(std::memory_order_acquire);
    }

  private:
    void decodeLoop() noexcept;
    void reconfigureChannelLayout(std::size_t targetChannels) noexcept;
    bool openBackend(bool headlessManual) noexcept;
    void closeBackend() noexcept;
    void handleDeviceLost(DishPipeWireLossCause cause = DISH_PW_LOSS_TRANSIENT) noexcept;
    void notifyDeviceLostOnce() noexcept;

    static void pipeWirePullThunk(void* userdata, std::int16_t* dst, std::size_t frames) noexcept;
    static void pipeWireLostExThunk(void* userdata, DishPipeWireLossCause cause) noexcept;
    static void sdlAudioCallback(void* userdata, std::uint8_t* stream, int len) noexcept;

    dish::screen::SoundLink& link_;
    DeviceLostCallback onDeviceLost_;
    PriorityRequester* priority_ = nullptr;
    std::atomic<std::size_t> channels_{dish::screen::kSoundChannels};
    std::atomic<std::uint32_t> endpointChannels_{2U};
    EndpointLossPolicy lossPolicy_ = EndpointLossPolicy::RecoverOrStop;
    bool headlessManual_ = false;

    dish::screen::PlaybackBuffer playback_;
    dish::screen::SoundDecoder decoder_;
    int wakeFd_ = -1;
    bool ownsWakeFd_ = true;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> localMuted_{false};
    std::atomic<bool> reopenRequested_{false};
    std::atomic<bool> forceSdlFallback_{false};
    std::atomic<bool> sdlDownmixToStereo_{false};
    std::atomic<bool> deviceLostNotified_{false};
    std::atomic<AudioOutputBackend> backend_{AudioOutputBackend::None};
    std::thread decodeThread_;

    DishPipeWireStream* pwStream_ = nullptr;
    std::atomic<std::uint32_t> sdlDeviceId_{0U};
    bool sdlWatchRegistered_ = false;
};

} // namespace dish::source::screen
