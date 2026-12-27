// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/audio/SdlAudioGateway.h"

#include "core/model/Protocol.h"

#include <QtGlobal>

#include <SDL.h>

#include <cstring>

namespace dish::source::audio {

namespace {

// One SDL period, in per-channel sample frames. The wire's own window, so on
// the capture side the common case is one callback per wire frame and the
// windower's fast path applies; the playout queue smooths whatever the device
// actually granted.
constexpr int kPeriodSamples = dish::proto::kAudioFrameSamples;

} // namespace

// SDL's capture callback, on the device's audio thread. The format was pinned
// with allowed_changes = 0, so the stream is whole int16 mono samples.
void SdlAudioGateway::captureCallback(void* userdata, std::uint8_t* stream, int len) {
    thread::setThreadRole(thread::ThreadRole::AudioCapture);
    auto* holder = static_cast<CaptureHolder*>(userdata);
    if (holder == nullptr || stream == nullptr || len <= 0) { return; }
    holder->onSamples(reinterpret_cast<const std::int16_t*>(stream),
                      static_cast<std::size_t>(len) / sizeof(std::int16_t));
}

SdlAudioGateway::SdlAudioGateway() {
    // Ref-counted per subsystem, so this coexists with the bridge's
    // GAMECONTROLLER|JOYSTICK init on its own thread. Failure is tolerated:
    // every entry point below degrades to "nothing there".
    audioReady_ = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0;
    if (!audioReady_) {
        qWarning("SdlAudioGateway: SDL audio unavailable (%s); controller audio stays off",
                 SDL_GetError());
    }
}

SdlAudioGateway::~SdlAudioGateway() {
    std::array<std::uint32_t, kMaxPlaybackSlots> playbackToClose{};
    std::size_t playbackCount = 0;
    for (auto& slot : playbackSlots_) {
        const std::uint32_t dev = slot.exchange(0U, std::memory_order_acq_rel);
        if (dev != 0U) { playbackToClose[playbackCount++] = dev; }
    }
    std::map<int, std::uint32_t> capturesToClose;
    std::map<int, std::unique_ptr<CaptureHolder>> holdersToDrop;
    {
        const std::lock_guard<thread::TrackedMutex> lock(mtx_);
        capturesToClose.swap(captureDevices_);
        holdersToDrop.swap(captureHolders_);
    }
    for (const auto& [handle, dev] : capturesToClose) {
        static_cast<void>(handle);
        thread::blockingRegion("sdl.closeAudio");
        SDL_CloseAudioDevice(dev);
    }
    holdersToDrop.clear();
    for (std::size_t i = 0; i < playbackCount; ++i) {
        thread::blockingRegion("sdl.closeAudio");
        SDL_CloseAudioDevice(playbackToClose[i]);
    }
    if (audioReady_) { SDL_QuitSubSystem(SDL_INIT_AUDIO); }
}

std::uint32_t SdlAudioGateway::playbackDeviceOf(int handle) const noexcept {
    if (handle < 1 || static_cast<std::size_t>(handle) > kMaxPlaybackSlots) { return 0U; }
    return playbackSlots_[static_cast<std::size_t>(handle - 1)].load(std::memory_order_acquire);
}

std::vector<std::string> SdlAudioGateway::captureDeviceNames() {
    if (!audioReady_) { return {}; }
    std::vector<std::string> out;
    const int n = SDL_GetNumAudioDevices(SDL_TRUE);
    for (int i = 0; i < n; i++) {
        const char* name = SDL_GetAudioDeviceName(i, SDL_TRUE);
        if (name != nullptr) { out.emplace_back(name); }
    }
    return out;
}

std::vector<std::string> SdlAudioGateway::playbackDeviceNames() {
    if (!audioReady_) { return {}; }
    std::vector<std::string> out;
    const int n = SDL_GetNumAudioDevices(SDL_FALSE);
    for (int i = 0; i < n; i++) {
        const char* name = SDL_GetAudioDeviceName(i, SDL_FALSE);
        if (name != nullptr) { out.emplace_back(name); }
    }
    return out;
}

int SdlAudioGateway::playbackDeviceChannels(const std::string& deviceName) {
    if (!audioReady_ || deviceName.empty()) { return 0; }
    // SDL's preferred spec is the endpoint's own mix format, which on the
    // DualSense is the 4-channel layout the actuator lanes live in.
    const int n = SDL_GetNumAudioDevices(SDL_FALSE);
    for (int i = 0; i < n; i++) {
        const char* name = SDL_GetAudioDeviceName(i, SDL_FALSE);
        if (name == nullptr || deviceName != name) { continue; }
        SDL_AudioSpec spec{};
        if (SDL_GetAudioDeviceSpec(i, SDL_FALSE, &spec) != 0) { return 0; }
        return spec.channels;
    }
    return 0;
}

int SdlAudioGateway::openCapture(const std::string& deviceName,
                                 std::function<void(const std::int16_t*, std::size_t)> onSamples) {
    if (!audioReady_ || deviceName.empty() || !onSamples) { return kNoAudioDevice; }
    auto holder = std::make_unique<CaptureHolder>();
    holder->onSamples = std::move(onSamples);

    SDL_AudioSpec want{};
    want.freq = dish::proto::kAudioSampleRateHz;
    want.format = AUDIO_S16SYS;
    want.channels = static_cast<Uint8>(dish::proto::kAudioMicChannels);
    want.samples = static_cast<Uint16>(kPeriodSamples);
    want.callback = &SdlAudioGateway::captureCallback;
    want.userdata = holder.get();
    SDL_AudioSpec have{};
    // allowed_changes = 0: SDL converts whatever the endpoint really runs to
    // the wire format, so the callback only ever sees 48 kHz mono S16 and no
    // resampler lives in this repo.
    thread::blockingRegion("sdl.openAudio");
    const SDL_AudioDeviceID dev =
        SDL_OpenAudioDevice(deviceName.c_str(), SDL_TRUE, &want, &have, 0);
    if (dev == 0) {
        qWarning("SdlAudioGateway: capture open failed for '%s': %s", deviceName.c_str(),
                 SDL_GetError());
        return kNoAudioDevice;
    }
    int handle = kNoAudioDevice;
    {
        const std::lock_guard<thread::TrackedMutex> lock(mtx_);
        handle = nextCaptureHandle_++;
        captureDevices_[handle] = dev;
        captureHolders_[handle] = std::move(holder);
    }
    thread::blockingRegion("sdl.audioDevice");
    SDL_PauseAudioDevice(dev, 0);
    return handle;
}

void SdlAudioGateway::closeCapture(int handle) {
    std::uint32_t dev = 0;
    std::unique_ptr<CaptureHolder> holder;
    {
        std::lock_guard<thread::TrackedMutex> lock(mtx_);
        const auto it = captureDevices_.find(handle);
        if (it == captureDevices_.end()) { return; }
        dev = it->second;
        captureDevices_.erase(it);
        const auto hit = captureHolders_.find(handle);
        if (hit != captureHolders_.end()) {
            holder = std::move(hit->second);
            captureHolders_.erase(hit);
        }
    }
    // SDL_CloseAudioDevice waits out a callback in flight, which is the join
    // the interface promises: after this returns, no more samples. The holder
    // is destroyed after, so the callback never sees a dead function.
    thread::blockingRegion("sdl.closeAudio");
    SDL_CloseAudioDevice(dev);
}

int SdlAudioGateway::openPlayback(const std::string& deviceName, int channels) {
    if (!audioReady_ || deviceName.empty() || channels <= 0 || channels > 8) {
        return kNoAudioDevice;
    }
    SDL_AudioSpec want{};
    want.freq = dish::proto::kAudioSampleRateHz;
    want.format = AUDIO_S16SYS;
    // allowed_changes stays 0: SDL converts to whatever the endpoint runs,
    // so the engine's frames are always exactly `channels` wide.
    want.channels = static_cast<Uint8>(channels);
    want.samples = static_cast<Uint16>(kPeriodSamples);
    want.callback = nullptr; // queued mode: the engine pushes whole frames
    SDL_AudioSpec have{};
    thread::blockingRegion("sdl.openAudio");
    const SDL_AudioDeviceID dev =
        SDL_OpenAudioDevice(deviceName.c_str(), SDL_FALSE, &want, &have, 0);
    if (dev == 0) {
        qWarning("SdlAudioGateway: playback open failed for '%s': %s", deviceName.c_str(),
                 SDL_GetError());
        return kNoAudioDevice;
    }
    // Opened paused (SDL's default), per the interface: the engine resumes once
    // the start cushion is queued.
    int handle = kNoAudioDevice;
    {
        const std::lock_guard<thread::TrackedMutex> lock(mtx_);
        for (std::size_t i = 0; i < kMaxPlaybackSlots; ++i) {
            std::uint32_t expected = 0U;
            if (playbackSlots_[i].compare_exchange_strong(expected, dev,
                                                          std::memory_order_acq_rel)) {
                handle = static_cast<int>(i + 1U);
                break;
            }
        }
    }
    if (handle == kNoAudioDevice) {
        thread::blockingRegion("sdl.closeAudio");
        SDL_CloseAudioDevice(dev);
    }
    return handle;
}

bool SdlAudioGateway::queuePlayback(int handle, const std::int16_t* samples,
                                    std::size_t sampleCount) {
    if (samples == nullptr || sampleCount == 0) { return false; }
    const std::uint32_t dev = playbackDeviceOf(handle);
    if (dev == 0U) { return false; }
    return SDL_QueueAudio(dev, samples, static_cast<Uint32>(sampleCount * sizeof(std::int16_t))) ==
           0;
}

std::size_t SdlAudioGateway::queuedPlaybackBytes(int handle) {
    const std::uint32_t dev = playbackDeviceOf(handle);
    if (dev == 0U) { return 0; }
    return SDL_GetQueuedAudioSize(dev);
}

void SdlAudioGateway::resumePlayback(int handle) {
    const std::uint32_t dev = playbackDeviceOf(handle);
    if (dev == 0U) { return; }
    SDL_PauseAudioDevice(dev, 0);
}

void SdlAudioGateway::closePlayback(int handle) {
    if (handle < 1 || static_cast<std::size_t>(handle) > kMaxPlaybackSlots) { return; }
    const std::uint32_t dev = playbackSlots_[static_cast<std::size_t>(handle - 1)].exchange(
        0U, std::memory_order_acq_rel);
    if (dev == 0U) { return; }
    thread::blockingRegion("sdl.closeAudio");
    SDL_CloseAudioDevice(dev);
}

} // namespace dish::source::audio
