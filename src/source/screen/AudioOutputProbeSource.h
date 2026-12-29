// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Cold off-GUI PipeWire default-sink probe source with instant (< 1 ms)
// destructor cancellation via pw_loop_signal_event (H7).

#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>

struct DishPipeWireProbeCancel;

namespace dish::source::screen {

struct AudioOutputProbeResult {
    bool valid = false;
    int channels = 2;
    QString name;
};

struct AudioOutputProbeSnapshot {
    QString name;
    int channels = 2;

    bool operator==(const AudioOutputProbeSnapshot&) const = default;
};

class AudioOutputProbeSource : public QObject {
    Q_OBJECT

  public:
    using ProbeFn = std::function<AudioOutputProbeResult(std::uint32_t timeoutMs,
                                                         DishPipeWireProbeCancel* cancel)>;

    explicit AudioOutputProbeSource(QObject* parent = nullptr, ProbeFn probeFn = {});
    ~AudioOutputProbeSource() override;

    AudioOutputProbeSource(const AudioOutputProbeSource&) = delete;
    AudioOutputProbeSource& operator=(const AudioOutputProbeSource&) = delete;

    void refreshAsync(std::uint32_t timeoutMs = 250U);
    void cancelAndJoin() noexcept;

    AudioOutputProbeSnapshot snapshot() const { return snapshot_; }
    QString name() const { return snapshot_.name; }
    int channels() const noexcept { return snapshot_.channels; }

  Q_SIGNALS:
    void probeChanged();

  private:
    Q_INVOKABLE void drainPendingProbe();

    ProbeFn probeFn_;
    AudioOutputProbeSnapshot snapshot_;
    std::atomic<bool> cancelled_{false};
    DishPipeWireProbeCancel* cancelToken_ = nullptr;
    AudioOutputProbeSnapshot pendingSnapshot_;
    std::atomic<bool> pendingReady_{false};
    std::thread thread_;
};

} // namespace dish::source::screen
