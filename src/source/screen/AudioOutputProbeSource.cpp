// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/AudioOutputProbeSource.h"

#include "source/screen/ScreenAudioOutput.h"
#include "source/screen/pipewire/PipeWireBridge.h"

#include <QMetaObject>
#include <QPointer>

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
}

void AudioOutputProbeSource::refreshAsync(std::uint32_t timeoutMs) {
    cancelAndJoin();
    cancelled_.store(false, std::memory_order_release);
    cancelToken_ = dish_pw_probe_cancel_create();
    DishPipeWireProbeCancel* const cancel = cancelToken_;
    const ProbeFn fn = probeFn_;
    QPointer<AudioOutputProbeSource> selfPtr(this);
    thread_ = std::thread([this, selfPtr, cancel, fn, timeoutMs]() {
        const AudioOutputProbeResult res = fn(timeoutMs, cancel);
        if (cancelled_.load(std::memory_order_acquire) || !res.valid) { return; }
        const int ch = (res.channels == 8 || res.channels == 6) ? res.channels : 2;
        const QString desc = res.name;
        QMetaObject::invokeMethod(
            this,
            [selfPtr, ch, desc]() {
                auto* const self = selfPtr.data();
                if (self == nullptr) { return; }
                const AudioOutputProbeSnapshot next{desc, ch};
                if (self->snapshot_ != next) {
                    self->snapshot_ = next;
                    Q_EMIT self->probeChanged();
                }
            },
            Qt::QueuedConnection);
    });
}

} // namespace dish::source::screen
