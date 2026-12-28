// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenAudioOutput.h"

#include "core/thread/TrackedMutex.h"

#include <SDL.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace dish::source::screen {

namespace {

constexpr int kDecodePollMs = 5;
constexpr auto kSdlDeviceWatchStep = std::chrono::milliseconds(200);
constexpr auto kReopenBackoffStep = std::chrono::milliseconds(120);

int sdlEventWatchThunk(void* userdata, SDL_Event* event) noexcept {
    auto* self = static_cast<ScreenAudioOutput*>(userdata);
    if (self != nullptr && event != nullptr && event->type == SDL_AUDIODEVICEREMOVED &&
        event->adevice.iscapture == 0U) {
        self->onSdlAudioDeviceRemoved(event->adevice.which);
    }
    return 1;
}

} // namespace

ScreenAudioOutput::ScreenAudioOutput(dish::screen::SoundLink& link, DeviceLostCallback onDeviceLost,
                                     PriorityRequester* priority, int externalWakeFd,
                                     std::size_t channels, EndpointLossPolicy lossPolicy)
    : link_(link), onDeviceLost_(std::move(onDeviceLost)), priority_(priority),
      channels_(dish::screen::clampSoundChannels(channels)), lossPolicy_(lossPolicy),
      playback_(channels_), decoder_(playback_, channels_),
      wakeFd_(externalWakeFd >= 0 ? externalWakeFd : openWakeFd()),
      ownsWakeFd_(externalWakeFd < 0) {}

ScreenAudioOutput::~ScreenAudioOutput() {
    stop();
    if (ownsWakeFd_ && wakeFd_ >= 0) {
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
    const std::size_t frames =
        static_cast<std::size_t>(len) / (sizeof(std::int16_t) * self->channels_);
    self->pullSamples(reinterpret_cast<std::int16_t*>(stream), frames);
}

void ScreenAudioOutput::onSdlAudioDeviceRemoved(std::uint32_t deviceId) noexcept {
    const std::uint32_t devId = sdlDeviceId_.load(std::memory_order_acquire);
    if (devId != 0U && deviceId == devId) { handleDeviceLost(); }
}

void ScreenAudioOutput::pullSamples(std::int16_t* dstInterleavedStereo,
                                    std::size_t frames) noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::ScreenAudio);
    if (dstInterleavedStereo == nullptr || frames == 0U) { return; }
    playback_.play(dstInterleavedStereo, frames);
    if (localMuted_.load(std::memory_order_acquire)) {
        std::memset(dstInterleavedStereo, 0, frames * channels_ * sizeof(std::int16_t));
    }
}

void ScreenAudioOutput::notifyDeviceLostOnce() noexcept {
    if (!deviceLostNotified_.exchange(true, std::memory_order_acq_rel)) {
        if (onDeviceLost_) { onDeviceLost_(); }
    }
}

void ScreenAudioOutput::handleDeviceLost() noexcept {
    if (stopping_.load(std::memory_order_acquire)) { return; }
    if (backend() != AudioOutputBackend::ManualTest && shouldAttemptReopen(lossPolicy_, 0)) {
        reopenRequested_.store(true, std::memory_order_release);
        wake();
        return;
    }
    notifyDeviceLostOnce();
}

bool ScreenAudioOutput::openBackend(bool headlessManual) noexcept {
    if (headlessManual) {
        backend_.store(AudioOutputBackend::ManualTest, std::memory_order_release);
        return true;
    }

    // 1. Primary: native PipeWire via runtime dlopen (5 ms = 240/48000, 2.0/5.1/7.1).
    pwStream_ = dish_pw_stream_open_channels(&ScreenAudioOutput::pipeWirePullThunk,
                                             &ScreenAudioOutput::pipeWireLostThunk, this,
                                             static_cast<std::uint32_t>(channels_));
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
    want.channels = static_cast<Uint8>(channels_);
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
    sdlDeviceId_.store(dev, std::memory_order_release);
    SDL_AddEventWatch(&sdlEventWatchThunk, this);
    sdlWatchRegistered_ = true;
    SDL_PauseAudioDevice(dev, 0);
    backend_.store(AudioOutputBackend::Sdl2, std::memory_order_release);
    return true;
}

void ScreenAudioOutput::closeBackend() noexcept {
    if (pwStream_ != nullptr) {
        dish_pw_stream_close(pwStream_);
        pwStream_ = nullptr;
    }
    if (sdlWatchRegistered_) {
        SDL_DelEventWatch(&sdlEventWatchThunk, this);
        sdlWatchRegistered_ = false;
    }
    const std::uint32_t devId = sdlDeviceId_.exchange(0U, std::memory_order_acq_rel);
    if (devId != 0U) { SDL_CloseAudioDevice(devId); }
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
    reopenRequested_.store(false, std::memory_order_release);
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
    const thread::ScopedThreadRole role(thread::ThreadRole::ScreenAudio);
    pthread_setname_np(pthread_self(), "dish-sound-dec");
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::ScreenAudio); }

    auto lastDeviceWatch = std::chrono::steady_clock::now();
    auto nextReopenAt = std::chrono::steady_clock::time_point::min();
    int consecutiveReopenFailures = 0;
    dish::screen::SoundPacket packet;
    while (!stopping_.load(std::memory_order_acquire)) {
        if (reopenRequested_.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextReopenAt) {
                reopenRequested_.store(false, std::memory_order_release);
                closeBackend();
                playback_.clear();
                decoder_.forget();
                if (!stopping_.load(std::memory_order_acquire) && openBackend(false)) {
                    consecutiveReopenFailures = 0;
                    nextReopenAt = std::chrono::steady_clock::time_point::min();
                } else if (!stopping_.load(std::memory_order_acquire)) {
                    ++consecutiveReopenFailures;
                    if (shouldAttemptReopen(lossPolicy_, consecutiveReopenFailures)) {
                        nextReopenAt = now + kReopenBackoffStep;
                        reopenRequested_.store(true, std::memory_order_release);
                    } else {
                        notifyDeviceLostOnce();
                    }
                }
            }
        }

        bool drainedAny = false;
        while (link_.packets.pop(&packet, 1U) == 1U) {
            decoder_.take(packet);
            drainedAny = true;
        }

        // Check SDL2 output device status on steady_clock cadence independent
        // of incoming audio packets so unplugging headphones while playing is
        // always detected, without reacting to unrelated USB audio devices.
        const std::uint32_t devId = sdlDeviceId_.load(std::memory_order_acquire);
        if (devId != 0U) {
            const auto now = std::chrono::steady_clock::now();
            if ((now - lastDeviceWatch) >= kSdlDeviceWatchStep) {
                lastDeviceWatch = now;
                if (SDL_GetAudioDeviceStatus(devId) == SDL_AUDIO_STOPPED) { handleDeviceLost(); }
            }
        }

        if (drainedAny) { continue; }

        pollfd pfd{};
        pfd.fd = wakeFd_;
        pfd.events = POLLIN;
        // In PipeWire / ManualTest mode, device loss arrives via callback and
        // audio packets ring wakeFd_ — sleep without periodic 200 Hz wakeups
        // unless a bounded transient reopen retry is armed.
        const bool pendingReopen = reopenRequested_.load(std::memory_order_acquire);
        const int pollTimeoutMs = (devId != 0U) ? kDecodePollMs : (pendingReopen ? 50 : -1);
        const int rc = ::poll(&pfd, 1, pollTimeoutMs);
        if (rc > 0 && (static_cast<unsigned>(pfd.revents) & static_cast<unsigned>(POLLIN)) != 0U) {
            drainWakeFd(wakeFd_);
        }
    }
}

} // namespace dish::source::screen
