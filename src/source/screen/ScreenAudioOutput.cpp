// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenAudioOutput.h"

#include "architecture/TrackedMutex.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QLatin1String>

#include <SDL.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <utility>

namespace dish::source::screen {

namespace {

constexpr int kDecodePollMs = 5;
constexpr auto kSdlDeviceWatchStep = std::chrono::milliseconds(200);
constexpr std::size_t kFoldDownChunkFrames = 256U;
std::atomic<bool> gSdlAudioInitAttempted{false};
std::atomic<bool> gSdlAudioReady{false};

std::int16_t clampSampleInt32(std::int32_t v) noexcept {
    constexpr std::int32_t kMin = std::numeric_limits<std::int16_t>::min();
    constexpr std::int32_t kMax = std::numeric_limits<std::int16_t>::max();
    return static_cast<std::int16_t>(std::clamp(v, kMin, kMax));
}

extern "C" bool extractPipeWireSinkNameJson(const char* jsonValue, char* outName,
                                            std::size_t outSize) noexcept {
    if (outName != nullptr && outSize > 0U) { outName[0] = '\0'; }
    if (jsonValue == nullptr || outName == nullptr || outSize < 2U) { return false; }
    try {
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(jsonValue), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) { return false; }
        const QJsonValue nameVal = doc.object().value(QLatin1String("name"));
        if (!nameVal.isString()) { return false; }
        const QByteArray utf8 = nameVal.toString().toUtf8();
        if (utf8.isEmpty()) { return false; }
        const std::size_t copyLen = std::min(static_cast<std::size_t>(utf8.size()), outSize - 1U);
        std::memcpy(outName, utf8.constData(), copyLen);
        outName[copyLen] = '\0';
        return true;
    } catch (...) { return false; }
}

void ensurePipeWireJsonExtractorRegistered() noexcept {
    dish_pw_set_metadata_sink_name_extractor(&extractPipeWireSinkNameJson);
}

[[maybe_unused]] const bool kPipeWireJsonExtractorRegistered = []() noexcept {
    ensurePipeWireJsonExtractorRegistered();
    return true;
}();

int sdlEventWatchThunk(void* userdata, SDL_Event* event) noexcept {
    auto* self = static_cast<ScreenAudioOutput*>(userdata);
    if (self != nullptr && event != nullptr && event->type == SDL_AUDIODEVICEREMOVED &&
        event->adevice.iscapture == 0U) {
        self->onSdlAudioDeviceRemoved(event->adevice.which);
    }
    return 1;
}

} // namespace

void ScreenAudioOutput::foldDownToStereo(const std::int16_t* src, std::size_t srcChannels,
                                         std::int16_t* dstStereo, std::size_t frames) noexcept {
    if (src == nullptr || dstStereo == nullptr || frames == 0U) { return; }
    if (srcChannels <= 2U) {
        if (srcChannels == 2U) {
            std::memcpy(dstStereo, src, frames * 2U * sizeof(std::int16_t));
        } else if (srcChannels == 1U) {
            for (std::size_t i = 0U; i < frames; ++i) {
                dstStereo[i * 2U] = src[i];
                dstStereo[i * 2U + 1U] = src[i];
            }
        }
        return;
    }

    // ITU-R BS.775 coefficients scaled by 1024 (zero float on RT callback):
    // Center & Surrounds at -3 dB (~0.707 -> 724/1024), LFE at -6 dB (~0.5 -> 512/1024).
    constexpr std::int32_t kCenterGain = 724;
    constexpr std::int32_t kSurroundGain = 724;
    constexpr std::int32_t kLfeGain = 512;

    for (std::size_t i = 0U; i < frames; ++i) {
        const std::int16_t* f = src + (i * srcChannels);
        auto l = static_cast<std::int32_t>(f[0]);
        auto r = static_cast<std::int32_t>(f[1]);
        if (srcChannels >= 6U) {
            const std::int32_t c = (static_cast<std::int32_t>(f[2]) * kCenterGain) / 1024;
            const std::int32_t lfe = (static_cast<std::int32_t>(f[3]) * kLfeGain) / 1024;
            const std::int32_t rl = (static_cast<std::int32_t>(f[4]) * kSurroundGain) / 1024;
            const std::int32_t rr = (static_cast<std::int32_t>(f[5]) * kSurroundGain) / 1024;
            l += c + lfe + rl;
            r += c + lfe + rr;
        }
        if (srcChannels >= 8U) {
            const std::int32_t sl = (static_cast<std::int32_t>(f[6]) * kSurroundGain) / 1024;
            const std::int32_t sr = (static_cast<std::int32_t>(f[7]) * kSurroundGain) / 1024;
            l += sl;
            r += sr;
        }
        dstStereo[i * 2U] = clampSampleInt32(l);
        dstStereo[i * 2U + 1U] = clampSampleInt32(r);
    }
}

bool ScreenAudioOutput::ensureSdlAudioInitializedOnGuiThread() noexcept {
    if (gSdlAudioReady.load(std::memory_order_acquire)) { return true; }
    if (gSdlAudioInitAttempted.exchange(true, std::memory_order_acq_rel)) {
        return gSdlAudioReady.load(std::memory_order_acquire);
    }
    const bool ok = (SDL_WasInit(SDL_INIT_AUDIO) != 0U) || (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0);
    gSdlAudioReady.store(ok, std::memory_order_release);
    return ok;
}

DishPipeWireSinkInfo ScreenAudioOutput::probeDefaultOutputSink(std::uint32_t timeoutMs) noexcept {
    ensurePipeWireJsonExtractorRegistered();
    DishPipeWireSinkInfo info{};
    info.channels = 2U;
    dish_pw_probe_default_sink(&info, timeoutMs);
    return info;
}

DishPipeWireSinkInfo
ScreenAudioOutput::probeDefaultOutputSinkCancellable(std::uint32_t timeoutMs,
                                                     DishPipeWireProbeCancel* cancel) noexcept {
    ensurePipeWireJsonExtractorRegistered();
    DishPipeWireSinkInfo info{};
    info.channels = 2U;
    dish_pw_probe_default_sink_cancellable(&info, timeoutMs, cancel);
    return info;
}

ScreenAudioOutput::ScreenAudioOutput(dish::screen::SoundLink& link, DeviceLostCallback onDeviceLost,
                                     PriorityRequester* priority, int externalWakeFd,
                                     std::size_t channels, EndpointLossPolicy lossPolicy)
    : link_(link), onDeviceLost_(std::move(onDeviceLost)), priority_(priority),
      channels_(dish::screen::clampSoundChannels(channels)), lossPolicy_(lossPolicy),
      playback_(channels_.load(std::memory_order_relaxed)),
      decoder_(playback_, channels_.load(std::memory_order_relaxed)),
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

void ScreenAudioOutput::pipeWireLostExThunk(void* userdata, DishPipeWireLossCause cause) noexcept {
    auto* self = static_cast<ScreenAudioOutput*>(userdata);
    if (self != nullptr) { self->handleDeviceLost(cause); }
}

void ScreenAudioOutput::sdlAudioCallback(void* userdata, std::uint8_t* stream, int len) noexcept {
    auto* self = static_cast<ScreenAudioOutput*>(userdata);
    if (self == nullptr || stream == nullptr || len <= 0) { return; }
    auto* out = reinterpret_cast<std::int16_t*>(stream);
    const std::size_t ch = self->channels_.load(std::memory_order_acquire);
    if (self->sdlDownmixToStereo_.load(std::memory_order_acquire) && ch > 2U) {
        const std::size_t totalFrames = static_cast<std::size_t>(len) / (sizeof(std::int16_t) * 2U);
        std::array<std::int16_t, kFoldDownChunkFrames * dish::screen::kMaxSoundChannels> scratch{};
        std::size_t offset = 0U;
        while (offset < totalFrames) {
            const std::size_t chunk = std::min(kFoldDownChunkFrames, totalFrames - offset);
            self->pullSamples(scratch.data(), chunk);
            foldDownToStereo(scratch.data(), ch, out + (offset * 2U), chunk);
            offset += chunk;
        }
        return;
    }
    const std::size_t frames = static_cast<std::size_t>(len) / (sizeof(std::int16_t) * ch);
    self->pullSamples(out, frames);
}

void ScreenAudioOutput::onSdlAudioDeviceRemoved(std::uint32_t deviceId) noexcept {
    const std::uint32_t devId = sdlDeviceId_.load(std::memory_order_acquire);
    if (devId != 0U && deviceId == devId) { handleDeviceLost(DISH_PW_LOSS_TRANSIENT); }
}

void ScreenAudioOutput::pullSamples(std::int16_t* dstInterleavedStereo,
                                    std::size_t frames) noexcept {
    const thread::ScopedThreadRole role(thread::ThreadRole::ScreenAudio);
    if (dstInterleavedStereo == nullptr || frames == 0U) { return; }
    playback_.play(dstInterleavedStereo, frames);
    if (localMuted_.load(std::memory_order_acquire)) {
        const std::size_t ch = channels_.load(std::memory_order_acquire);
        std::memset(dstInterleavedStereo, 0, frames * ch * sizeof(std::int16_t));
    }
}

void ScreenAudioOutput::notifyDeviceLostOnce() noexcept {
    if (!deviceLostNotified_.exchange(true, std::memory_order_acq_rel)) {
        if (onDeviceLost_) { onDeviceLost_(); }
    }
}

void ScreenAudioOutput::handleDeviceLost(DishPipeWireLossCause cause) noexcept {
    if (stopping_.load(std::memory_order_acquire)) { return; }
    if (cause == DISH_PW_LOSS_PRE_STREAM_ERROR) {
        forceSdlFallback_.store(true, std::memory_order_release);
        reopenRequested_.store(true, std::memory_order_release);
        wake();
        return;
    }
    if (backend() != AudioOutputBackend::ManualTest && shouldReopenForLoss(lossPolicy_, cause, 0)) {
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

    sdlDownmixToStereo_.store(false, std::memory_order_release);
    const std::size_t ch = channels_.load(std::memory_order_acquire);

    // 1. Primary: native PipeWire via runtime dlopen (5 ms = 240/48000, 2.0/5.1/7.1)
    // unless a pre-streaming PipeWire ERROR forced SDL2 fallback.
    if (!forceSdlFallback_.load(std::memory_order_acquire)) {
        DishPipeWireSinkInfo sinkInfo{};
        const bool allowDontReconnect = (lossPolicy_ == EndpointLossPolicy::RecoverOrStop);
        pwStream_ = dish_pw_stream_open_v2(
            &ScreenAudioOutput::pipeWirePullThunk, &ScreenAudioOutput::pipeWireLostExThunk, this,
            static_cast<std::uint32_t>(ch), allowDontReconnect, &sinkInfo);
        if (pwStream_ != nullptr) {
            if (sinkInfo.valid && sinkInfo.channels >= 2U) {
                endpointChannels_.store(sinkInfo.channels, std::memory_order_release);
            }
            backend_.store(AudioOutputBackend::PipeWire, std::memory_order_release);
            return true;
        }
    }

    // 2. Fallback: SDL2 callback-mode default device (pipewire-pulse / PulseAudio / ALSA).
    // DESK-EDGE-12: never call SDL_InitSubSystem/SDL_QuitSubSystem(SDL_INIT_AUDIO)
    // from dish-sound-dec; SDL audio is initialized once on the GUI thread.
    if (!gSdlAudioReady.load(std::memory_order_acquire) && SDL_WasInit(SDL_INIT_AUDIO) == 0U) {
        return false;
    }

    SDL_AudioSpec want{};
    want.freq = static_cast<int>(dish::screen::kSoundRateHz);
    want.format = AUDIO_S16SYS;
    want.channels = static_cast<Uint8>(ch);
    want.samples = static_cast<Uint16>(dish::screen::kSoundPacketFrames);
    want.callback = &ScreenAudioOutput::sdlAudioCallback;
    want.userdata = this;

    SDL_AudioSpec have{};
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev == 0U && ch > 2U) {
        // Stereo fold-down fallback when the SDL2 sink rejects 5.1/7.1.
        want.channels = 2U;
        dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (dev != 0U) { sdlDownmixToStereo_.store(true, std::memory_order_release); }
    }
    if (dev == 0U) { return false; }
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
    backend_.store(AudioOutputBackend::None, std::memory_order_release);
}

bool ScreenAudioOutput::start(bool headlessManual) {
    if (wakeFd_ < 0 || !decoder_.isReady() || decodeThread_.joinable()) { return false; }
    headlessManual_ = headlessManual;
    if (!headlessManual) { static_cast<void>(ensureSdlAudioInitializedOnGuiThread()); }
    playback_.clear();
    decoder_.forget();
    reopenRequested_.store(false, std::memory_order_release);
    forceSdlFallback_.store(false, std::memory_order_release);
    sdlDownmixToStereo_.store(false, std::memory_order_release);
    deviceLostNotified_.store(false, std::memory_order_release);
    stopping_.store(false, std::memory_order_release);

    // Headless unit/lock-law tests open ManualTest deterministically right away.
    // Live PipeWire/SDL2 backends open on decodeThread_ so startup NEVER blocks
    // the Qt GUI thread on PipeWire registry probing (<= 250 ms) or audio open!
    if (headlessManual_) {
        if (!openBackend(true)) { return false; }
    }
    decodeThread_ = std::thread([this] { decodeLoop(); });
    return true;
}

void ScreenAudioOutput::reconfigureChannelLayout(std::size_t targetChannels) noexcept {
    // ERR-WIRE-17: ALWAYS stop the OS audio callback BEFORE updating
    // PlaybackBuffer::channels_ and switching the pre-allocated SoundDecoder
    // bank so there is zero TSan race with pullSamples() / sdlAudioCallback().
    closeBackend();
    channels_.store(targetChannels, std::memory_order_release);
    playback_.setChannels(targetChannels);
    decoder_.reconfigureChannels(targetChannels);
    if (!stopping_.load(std::memory_order_acquire)) {
        if (!openBackend(headlessManual_)) {
            reopenRequested_.store(true, std::memory_order_release);
        }
    }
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

    if (!headlessManual_ && !stopping_.load(std::memory_order_acquire)) {
        if (!openBackend(false)) {
            ++consecutiveReopenFailures;
            if (shouldAttemptReopen(lossPolicy_, consecutiveReopenFailures)) {
                nextReopenAt = std::chrono::steady_clock::now() +
                               std::chrono::milliseconds(transientRecoverDelayMs(0));
                reopenRequested_.store(true, std::memory_order_release);
            } else {
                notifyDeviceLostOnce();
            }
        }
    }
    dish::screen::SoundPacket packet;
    while (!stopping_.load(std::memory_order_acquire)) {
        if (reopenRequested_.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= nextReopenAt) {
                reopenRequested_.store(false, std::memory_order_release);
                closeBackend();
                playback_.clear();
                decoder_.forget();
                if (!stopping_.load(std::memory_order_acquire) && openBackend(headlessManual_)) {
                    consecutiveReopenFailures = 0;
                    nextReopenAt = std::chrono::steady_clock::time_point::min();
                } else if (!stopping_.load(std::memory_order_acquire)) {
                    const int delayMs = transientRecoverDelayMs(consecutiveReopenFailures);
                    ++consecutiveReopenFailures;
                    if (shouldAttemptReopen(lossPolicy_, consecutiveReopenFailures)) {
                        nextReopenAt = now + std::chrono::milliseconds(delayMs);
                        reopenRequested_.store(true, std::memory_order_release);
                    } else {
                        notifyDeviceLostOnce();
                    }
                }
            }
        }

        bool drainedAny = false;
        while (link_.packets.pop(&packet, 1U) == 1U) {
            const std::size_t curCh = channels_.load(std::memory_order_acquire);
            const std::size_t targetCh = dish::screen::clampSoundChannels(
                packet.channels != 0U ? static_cast<std::size_t>(packet.channels) : curCh);
            if (targetCh != curCh) { reconfigureChannelLayout(targetCh); }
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
