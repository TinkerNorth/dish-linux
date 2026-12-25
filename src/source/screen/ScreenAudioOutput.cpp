// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenAudioOutput.h"

#include "core/thread/TrackedMutex.h"

#include <SDL.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace dish::source::screen {

namespace {

constexpr int kDecodePollMs = 5;
constexpr int kSdlDeviceWatchStepMs = 200;

} // namespace

ScreenAudioOutput::ScreenAudioOutput(dish::screen::SoundLink& link, DeviceLostCallback onDeviceLost,
                                     PriorityRequester* priority)
    : link_(link), onDeviceLost_(std::move(onDeviceLost)), priority_(priority), decoder_(playback_),
      wakeFd_(openWakeFd()) {}

ScreenAudioOutput::~ScreenAudioOutput() {
    stop();
    if (wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

void ScreenAudioOutput::pipeWirePullThunk(void* userdata, std::int16_t* dst,
                                          std::size_t frames) noexcept {
    auto* self = static_cast<ScreenAudioOutput*>(userdata);
    if (self != nullptr) { self->pullSamples(dst, frames); }
}

void ScreenAudioOutput::pipeWireLostThunk(void* userdata) noexcept {
    auto* self = static_cast<ScreenAudioOutput*>(userdata);
    if (self != nullptr) { self->handleDeviceLost(); }
}

void ScreenAudioOutput::sdlAudioCallback(void* userdata, std::uint8_t* stream, int len) noexcept {
    auto* self = static_cast<ScreenAudioOutput*>(userdata);
    if (self == nullptr || stream == nullptr || len <= 0) { return; }
    const std::size_t frames = static_cast<std::size_t>(len) / (sizeof(std::int16_t) * 2U);
    self->pullSamples(reinterpret_cast<std::int16_t*>(stream), frames);
}

void ScreenAudioOutput::pullSamples(std::int16_t* dstInterleavedStereo,
                                    std::size_t frames) noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::ScreenAudio);
    if (dstInterleavedStereo == nullptr || frames == 0U) { return; }
    playback_.play(dstInterleavedStereo, frames);
}

void ScreenAudioOutput::handleDeviceLost() noexcept {
    if (stopping_.load(std::memory_order_acquire)) { return; }
    if (!deviceLostNotified_.exchange(true, std::memory_order_acq_rel)) {
        if (onDeviceLost_) { onDeviceLost_(); }
    }
}

bool ScreenAudioOutput::openBackend(bool headlessManual) noexcept {
    if (headlessManual) {
        backend_.store(AudioOutputBackend::ManualTest, std::memory_order_release);
        return true;
    }

    // 1. Primary: native PipeWire via runtime dlopen (5 ms = 240/48000).
    pwStream_ = dish_pw_stream_open(&ScreenAudioOutput::pipeWirePullThunk,
                                    &ScreenAudioOutput::pipeWireLostThunk, this);
    if (pwStream_ != nullptr) {
        backend_.store(AudioOutputBackend::PipeWire, std::memory_order_release);
        return true;
    }

    // 2. Fallback: SDL2 callback-mode default device (pipewire-pulse / PulseAudio / ALSA).
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) { return false; }
    sdlAudioInited_ = true;

    SDL_AudioSpec want{};
    want.freq = static_cast<int>(dish::screen::kSoundRateHz);
    want.format = AUDIO_S16SYS;
    want.channels = static_cast<Uint8>(dish::screen::kSoundChannels);
    want.samples = static_cast<Uint16>(dish::screen::kSoundPacketFrames);
    want.callback = &ScreenAudioOutput::sdlAudioCallback;
    want.userdata = this;

    SDL_AudioSpec have{};
    const SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev == 0U) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        sdlAudioInited_ = false;
        return false;
    }
    sdlDeviceId_ = dev;
    initialSdlPlaybackCount_ = SDL_GetNumAudioDevices(SDL_FALSE);
    SDL_PauseAudioDevice(dev, 0);
    backend_.store(AudioOutputBackend::Sdl2, std::memory_order_release);
    return true;
}

void ScreenAudioOutput::closeBackend() noexcept {
    if (pwStream_ != nullptr) {
        dish_pw_stream_close(pwStream_);
        pwStream_ = nullptr;
    }
    if (sdlDeviceId_ != 0U) {
        SDL_CloseAudioDevice(sdlDeviceId_);
        sdlDeviceId_ = 0U;
    }
    if (sdlAudioInited_) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        sdlAudioInited_ = false;
    }
    backend_.store(AudioOutputBackend::None, std::memory_order_release);
}

bool ScreenAudioOutput::start(bool headlessManual) {
    if (wakeFd_ < 0 || !decoder_.isReady() || decodeThread_.joinable()) { return false; }
    playback_.clear();
    decoder_.forget();
    deviceLostNotified_.store(false, std::memory_order_release);
    stopping_.store(false, std::memory_order_release);

    if (!openBackend(headlessManual)) { return false; }
    decodeThread_ = std::thread([this] { decodeLoop(); });
    return true;
}

void ScreenAudioOutput::stop() {
    stopping_.store(true, std::memory_order_release);
    if (decodeThread_.joinable()) {
        wake();
        decodeThread_.join();
    }
    closeBackend();
}

void ScreenAudioOutput::decodeLoop() noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::Playout);
    pthread_setname_np(pthread_self(), "dish-sound-dec");
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::ScreenAudio); }

    int watchElapsedMs = 0;
    dish::screen::SoundPacket packet;
    while (!stopping_.load(std::memory_order_acquire)) {
        bool drainedAny = false;
        while (link_.packets.pop(&packet, 1U) == 1U) {
            decoder_.take(packet);
            drainedAny = true;
        }
        if (drainedAny) {
            watchElapsedMs = 0;
            continue;
        }

        pollfd pfd{};
        pfd.fd = wakeFd_;
        pfd.events = POLLIN;
        const int rc = ::poll(&pfd, 1, kDecodePollMs);
        if (rc > 0 && (static_cast<unsigned>(pfd.revents) & static_cast<unsigned>(POLLIN)) != 0U) {
            drainWakeFd(wakeFd_);
            continue;
        }

        // Detect audio device loss on SDL2 fallback (headphone/sink unplug).
        watchElapsedMs += kDecodePollMs;
        if (sdlDeviceId_ != 0U && watchElapsedMs >= kSdlDeviceWatchStepMs) {
            watchElapsedMs = 0;
            if (SDL_GetAudioDeviceStatus(sdlDeviceId_) == SDL_AUDIO_STOPPED) {
                handleDeviceLost();
            } else if (initialSdlPlaybackCount_ > 0) {
                const int nowCount = SDL_GetNumAudioDevices(SDL_FALSE);
                if (nowCount >= 0 && nowCount < initialSdlPlaybackCount_) {
                    initialSdlPlaybackCount_ = nowCount;
                    handleDeviceLost();
                } else if (nowCount > initialSdlPlaybackCount_) {
                    initialSdlPlaybackCount_ = nowCount;
                }
            }
        }
    }
}

} // namespace dish::source::screen
