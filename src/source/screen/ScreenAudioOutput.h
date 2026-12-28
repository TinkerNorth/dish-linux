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

    static constexpr int kMaxTransientRecoverAttempts = 2;

    static constexpr bool shouldAttemptReopen(EndpointLossPolicy policy,
                                              int failedAttempts) noexcept {
        if (policy == EndpointLossPolicy::AlwaysRecover) { return true; }
        if (policy == EndpointLossPolicy::RecoverOrStop) {
            return failedAttempts < kMaxTransientRecoverAttempts;
        }
        return false;
    }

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
    std::size_t channels() const noexcept { return channels_; }
    double driftRatio() const noexcept { return playback_.currentDriftRatio(); }

  private:
    void decodeLoop() noexcept;
    bool openBackend(bool headlessManual) noexcept;
    void closeBackend() noexcept;
    void handleDeviceLost() noexcept;
    void notifyDeviceLostOnce() noexcept;

    static void pipeWirePullThunk(void* userdata, std::int16_t* dst, std::size_t frames) noexcept;
    static void pipeWireLostThunk(void* userdata) noexcept;
    static void sdlAudioCallback(void* userdata, std::uint8_t* stream, int len) noexcept;

    dish::screen::SoundLink& link_;
    DeviceLostCallback onDeviceLost_;
    PriorityRequester* priority_ = nullptr;
    std::size_t channels_ = dish::screen::kSoundChannels;
    EndpointLossPolicy lossPolicy_ = EndpointLossPolicy::RecoverOrStop;

    dish::screen::PlaybackBuffer playback_;
    dish::screen::SoundDecoder decoder_;
    int wakeFd_ = -1;
    bool ownsWakeFd_ = true;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> localMuted_{false};
    std::atomic<bool> reopenRequested_{false};
    std::atomic<bool> deviceLostNotified_{false};
    std::atomic<AudioOutputBackend> backend_{AudioOutputBackend::None};
    std::thread decodeThread_;

    DishPipeWireStream* pwStream_ = nullptr;
    std::atomic<std::uint32_t> sdlDeviceId_{0U};
    bool sdlWatchRegistered_ = false;
    bool sdlAudioInited_ = false;
};

} // namespace dish::source::screen
