// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/AudioOutputProbeSource.h"

#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/pipewire/PipeWireBridge.h"

#include <QMetaObject>

#include <utility>

namespace dish::source::screen {

namespace {

AudioOutputProbeResult defaultPipeWireProbe(std::uint32_t timeoutMs,
                                            DishPipeWireProbeCancel* cancel) {
    const DishPipeWireSinkInfo info =
        ScreenAudioOutput::probeDefaultOutputSinkCancellable(timeoutMs, cancel);
    AudioOutputProbeResult out;
    out.valid = info.valid;
    out.channels =
        (info.channels == 8U || info.channels == 6U) ? static_cast<int>(info.channels) : 2;
    out.name = QString::fromUtf8(info.description);
    return out;
}

} // namespace

AudioOutputProbeSource::AudioOutputProbeSource(QObject* parent, ProbeFn probeFn)
    : QObject(parent), probeFn_(probeFn ? std::move(probeFn) : ProbeFn(&defaultPipeWireProbe)) {}

AudioOutputProbeSource::~AudioOutputProbeSource() { cancelAndJoin(); }

void AudioOutputProbeSource::cancelAndJoin() noexcept {
    cancelled_.store(true, std::memory_order_release);
    if (cancelToken_ != nullptr) { dish_pw_probe_cancel_signal(cancelToken_); }
    if (thread_.joinable()) { thread_.join(); }
    if (cancelToken_ != nullptr) {
        dish_pw_probe_cancel_destroy(cancelToken_);
        cancelToken_ = nullptr;
    }
    pendingReady_.store(false, std::memory_order_relaxed);
}

void AudioOutputProbeSource::drainPendingProbe() {
    if (!pendingReady_.exchange(false, std::memory_order_acquire)) { return; }
    const AudioOutputProbeSnapshot next = pendingSnapshot_;
    if (snapshot_ != next) {
        snapshot_ = next;
        Q_EMIT probeChanged();
    }
}

void AudioOutputProbeSource::refreshAsync(std::uint32_t timeoutMs) {
    cancelAndJoin();
    cancelled_.store(false, std::memory_order_release);
    cancelToken_ = dish_pw_probe_cancel_create();
    DishPipeWireProbeCancel* const cancel = cancelToken_;
    const ProbeFn fn = probeFn_;
    thread_ = std::thread([this, cancel, fn, timeoutMs]() {
        const AudioOutputProbeResult res = fn(timeoutMs, cancel);
        if (cancelled_.load(std::memory_order_acquire) || !res.valid) { return; }
        const int ch = (res.channels == 8 || res.channels == 6) ? res.channels : 2;
        pendingSnapshot_ = AudioOutputProbeSnapshot{res.name, ch};
        pendingReady_.store(true, std::memory_order_release);
        QMetaObject::invokeMethod(this, "drainPendingProbe", Qt::QueuedConnection);
    });
}

} // namespace dish::source::screen
