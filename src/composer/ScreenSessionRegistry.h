// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns per-PC Protocol 6/7/8 screen & multi-stream state records, epoch & pool
// synchronization, ScreenTransientClock deadline ticks, and receiver-scoped
// GET /api/screen, /api/screen/streams, /api/screen/displays calls over
// IScreenControlTransport (ZERO QVariant*, ZERO tr(), ZERO WifiConnectionManager).

#pragma once

#include "architecture/Observable.h"
#include "composer/MultiStreamTypes.h"
#include "core/ports/IClock.h"
#include "source/screen/IScreenControlTransport.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>

#include <cstdint>
#include <optional>
#include <vector>

namespace dish::composer {

class ScreenSessionRegistry : public QObject {
    Q_OBJECT

  public:
    ScreenSessionRegistry(source::screen::IScreenControlTransport* transport,
                          const ports::IClock* clock = nullptr, QObject* parent = nullptr,
                          const arch::Observable<ActivePlayTarget>* targetObs = nullptr);
    ~ScreenSessionRegistry() override = default;

    ScreenSessionRegistry(const ScreenSessionRegistry&) = delete;
    ScreenSessionRegistry& operator=(const ScreenSessionRegistry&) = delete;

    void setTargetObservable(const arch::Observable<ActivePlayTarget>* targetObs) noexcept {
        targetObs_ = targetObs;
    }

    std::int64_t nowMs() const noexcept { return clock_->nowMs(); }

    const QHash<QString, ScreenPcRecord>& records() const noexcept { return records_; }
    QHash<QString, ScreenPcRecord>& records() noexcept { return records_; }
    const ScreenPcRecord* find(const QString& connectionId) const;
    ScreenPcRecord& ensure(const QString& connectionId) { return records_[connectionId]; }
    bool contains(const QString& connectionId) const { return records_.contains(connectionId); }

    QString pcDisplayName(const QString& connectionId) const;
    bool supportsMultiStream(const QString& connectionId) const;

    // Network fetches (receiver-scoped via IScreenControlTransport).
    void fetchScreenState(const QString& connectionId, const QString& acceptLanguage);
    void refreshMultiStreamState(const QString& connectionId, const QString& acceptLanguage);

    // State application & pool/epoch/migration synchronization.
    void onScreenEpochChanged(const QString& connectionId, std::uint32_t epoch,
                              const QString& acceptLanguage);
    bool syncWithPool(const QString& activeStreamConnId, bool activeStreamHasVideo,
                      const QString& acceptLanguage);
    void migrateConnectionId(const QString& oldId, const QString& newId);

    void applyMultiStreamList(const QString& connectionId,
                              const models::MultiStreamListResponseDto& ms,
                              const QString& activeStreamConnId, std::uint32_t activeStreamNum);
    void applyScreenResponse(const QString& connectionId, const models::ScreenResponse& resp,
                             bool fromSoundOnlyAct, const QString& activeStreamConnId,
                             bool activeStreamHasVideo);
    void applyWriteFailure(const QString& connectionId, int httpStatus, const QString& errCode,
                           bool soundOnlyAct, bool videoAct, const QString& activeStreamConnId,
                           bool activeStreamHasVideo);

    // Deterministic transient timeout pass driven by ScreenTransientClock.
    bool tickTransientTimeouts(const QString& activeVideoConnId);

    void dismissStillRunningBanner(const QString& connectionId);
    void cancelPendingPlay(const QString& connectionId);
    void setMainWindowVisible(bool visible);
    void emitSoundEnding(dish::screen::SoundEndNotice notice);
    void clearPendingSoundEndNotice() noexcept;

  Q_SIGNALS:
    void stateChanged();
    void streamReconcileRequested(const QString& connectionId,
                                  const dish::models::ScreenStateDto& state);
    void screenGrantRevoked(const QString& connectionId);
    void pcDisconnected(const QString& connectionId, bool hadVideo);
    void pcRemoved(const QString& connectionId);
    void pendingPlayReady(const QString& connectionId, const QString& appId);
    void pcBecameLive(const QString& connectionId);
    void adminStoppedStream(const QString& connectionId, const QString& pcName);
    void soundEndedNotice(dish::screen::SoundEndNotice notice);
    void castTargetUnavailable(const QString& connectionId, const QString& targetName);
    void autoInputModeHint(bool isDesktop);
    void clearPausedSoundRequested(const QString& connectionId);

  private:
    source::screen::IScreenControlTransport* transport_ = nullptr;
    ports::SteadyClock defaultClock_;
    const ports::IClock* clock_ = nullptr;
    const arch::Observable<ActivePlayTarget>* targetObs_ = nullptr;

    QHash<QString, ScreenPcRecord> records_;
    bool mainWindowVisible_ = true;
    dish::screen::SoundEndNotice pendingSoundEndNotice_ = dish::screen::SoundEndNotice::None;
    std::int64_t pendingSoundEndAtMs_ = 0;
};

} // namespace dish::composer
