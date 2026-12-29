// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the ApplyBindingMachine sequencer, deterministic path/bind/tick timers
// over ports::ITimerScheduler, and atomic binding rollback snapshot.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "Models/Models.h"
#include "composer/QtTimerScheduler.h"
#include "core/ports/IClock.h"
#include "core/reducer/ApplyBindingMachine.h"
#include "repository/MoonlightHostRepository.h"

#include <QObject>
#include <QString>

#include <functional>
#include <optional>
#include <string>

namespace dish::composer {

struct ApplyBindingDraft {
    QString slotId;
    QString connectionId;
    int type = 0;
    QString desiredPath;
    bool motionOn = true;
    bool rumbleOn = true;
    int touchpadMode = 0;
    bool micOn = false;
    bool speakerOn = true;
};

struct ApplyBindSnapshot {
    bool active = false;
    QString slotId;
    QString effSlotId;
    QString targetConnectionId;
    bool hadPriorRememberedType = false;
    int priorRememberedType = 0;
    std::optional<std::string> priorTouchpadMode;
    bool priorMotionOn = true;
    bool priorRumbleOn = true;
    bool priorMicOn = false;
    bool priorSpeakerOn = true;
    QString priorHubHostId;
    QString priorDisplacedSlotId;
    std::optional<repository::MoonlightBinding> priorMoonlightBinding;
};

class ApplyBindingCoordinator : public QObject {
    Q_OBJECT

  public:
    static constexpr int kPathBudgetMs = 20'000;
    static constexpr int kBindBudgetMs = 8'000;
    static constexpr int kApplyTickMs = 250;

    struct Callbacks {
        std::function<QString(const QString& slotId)> resolveSlotIdForBind;
        std::function<QString(const QString& slotId)> effectiveSlotId;
        std::function<const models::ControllerSlot*(const QString& slotId)> slotById;
        std::function<bool(const QString& connectionId)> isMoonlightHost;
        std::function<void(const QString& slotId, const QString& desiredPath)> setSlotPath;
        std::function<ApplyBindSnapshot(const QString& slotId, const QString& connectionId)>
            captureRollbackSnapshot;
        std::function<void(const ApplyBindSnapshot& snap)> restoreRollbackSnapshot;
        std::function<void(const ApplyBindingDraft& draft, bool isMoonlight)> writeDraftSettings;
        std::function<void(const QString& slotId, const QString& connectionId)> bindSatellite;
        std::function<void(const QString& slotId, const QString& connectionId, int type)>
            bindMoonlight;
        std::function<void(const QString& connectionId, int type)> setMoonlightTypeSeed;
    };

    explicit ApplyBindingCoordinator(Callbacks callbacks = {},
                                     ports::ITimerScheduler* scheduler = nullptr,
                                     QObject* parent = nullptr);
    ~ApplyBindingCoordinator() override;

    ApplyBindingCoordinator(const ApplyBindingCoordinator&) = delete;
    ApplyBindingCoordinator& operator=(const ApplyBindingCoordinator&) = delete;

    void setCallbacks(Callbacks callbacks) noexcept { callbacks_ = std::move(callbacks); }
    void clearCallbacks() noexcept { callbacks_ = {}; }

    const reducer::ApplyState& state() const noexcept { return apply_; }
    bool inFlight() const noexcept { return reducer::applyInFlight(apply_); }
    bool cancellable() const noexcept { return reducer::applyCancellable(apply_); }

    void start(const ApplyBindingDraft& draft);
    void cancel();
    void onSlotRegistrationFailed(const QString& slotId);
    void onBindRejected(bool unreachable = false);

  Q_SIGNALS:
    void applyChanged();
    void applyFinished(bool ok, const QString& failureToken, bool directFellBack);

  private:
    void beginBind();
    void dispatch(const reducer::ApplyEvent& event);
    void checkPathSettled();
    void checkBindReadback(const models::ControllerSlot& slot);
    void onTick();
    void stopTimers();

    Callbacks callbacks_;
    QtTimerScheduler defaultScheduler_;
    ports::ITimerScheduler* scheduler_ = nullptr;

    reducer::ApplyState apply_;
    ApplyBindingDraft draft_;
    bool isMoonlight_ = false;
    ApplyBindSnapshot rollbackSnapshot_;

    ports::TimerHandle pathTimer_{};
    ports::TimerHandle bindTimer_{};
    ports::TimerHandle tickTimer_{};
};

} // namespace dish::composer
