// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/ApplyBindingCoordinator.h"

#include "core/reducer/SlotPathFields.h"

#include <utility>

namespace dish::composer {

namespace {

QString applyFailureWireToken(reducer::ApplyFailure failure) {
    switch (failure) {
    case reducer::ApplyFailure::SlotGone:
        return QStringLiteral("slotGone");
    case reducer::ApplyFailure::PathClaimTimeout:
        return QStringLiteral("pathClaimTimeout");
    case reducer::ApplyFailure::HostUnreachable:
        return QStringLiteral("hostUnreachable");
    case reducer::ApplyFailure::BindRejected:
        return QStringLiteral("bindRejected");
    case reducer::ApplyFailure::BackendUnavailable:
        return QStringLiteral("backendUnavailable");
    case reducer::ApplyFailure::ReplugFailed:
        return QStringLiteral("replugFailed");
    case reducer::ApplyFailure::NoSlots:
        return QStringLiteral("noSlots");
    case reducer::ApplyFailure::Cancelled:
        return QStringLiteral("cancelled");
    }
    return QStringLiteral("bindRejected");
}

} // namespace

ApplyBindingCoordinator::ApplyBindingCoordinator(Callbacks callbacks,
                                                 ports::ITimerScheduler* scheduler, QObject* parent)
    : QObject(parent), callbacks_(std::move(callbacks)),
      scheduler_(scheduler != nullptr ? scheduler : &defaultScheduler_) {}

ApplyBindingCoordinator::~ApplyBindingCoordinator() {
    stopTimers();
    callbacks_ = {};
}

void ApplyBindingCoordinator::stopTimers() {
    if (scheduler_ == nullptr) { return; }
    if (pathTimer_.valid()) {
        scheduler_->cancel(pathTimer_);
        pathTimer_ = {};
    }
    if (bindTimer_.valid()) {
        scheduler_->cancel(bindTimer_);
        bindTimer_ = {};
    }
    if (tickTimer_.valid()) {
        scheduler_->cancel(tickTimer_);
        tickTimer_ = {};
    }
}

void ApplyBindingCoordinator::start(const ApplyBindingDraft& draft) {
    if (inFlight()) { return; }

    const QString resolved = callbacks_.resolveSlotIdForBind
                                 ? callbacks_.resolveSlotIdForBind(draft.slotId)
                                 : draft.slotId;
    if (resolved.isEmpty()) {
        apply_ = reducer::ApplyState{};
        Q_EMIT applyChanged();
        Q_EMIT applyFinished(false, QStringLiteral("slotGone"), false);
        return;
    }

    draft_ = draft;
    draft_.slotId = resolved;
    isMoonlight_ = callbacks_.isMoonlightHost && callbacks_.isMoonlightHost(draft_.connectionId);
    rollbackSnapshot_ = ApplyBindSnapshot{};

    const models::ControllerSlot* slot =
        callbacks_.slotById ? callbacks_.slotById(resolved) : nullptr;
    const bool wantsDirect = draft_.desiredPath == QLatin1String("direct");
    bool needsPathSwitch = false;
    if (slot != nullptr && slot->pathSupported && !slot->bluetooth &&
        (draft_.desiredPath == QLatin1String("direct") ||
         draft_.desiredPath == QLatin1String("standard"))) {
        const bool currentlyDirect = slot->desiredPath == reducer::PathChoice::Direct;
        needsPathSwitch = currentlyDirect != wantsDirect;
    }

    dispatch(reducer::apply_event::Start{needsPathSwitch, wantsDirect});
    tickTimer_ = scheduler_->scheduleRepeating(kApplyTickMs, [this] { onTick(); });
    if (needsPathSwitch) {
        pathTimer_ = scheduler_->scheduleOnce(
            kPathBudgetMs, [this] { dispatch(reducer::apply_event::PathTimedOut{}); });
        if (callbacks_.setSlotPath) { callbacks_.setSlotPath(resolved, draft_.desiredPath); }
        return;
    }
    beginBind();
}

void ApplyBindingCoordinator::beginBind() {
    if (!isMoonlight_ && callbacks_.captureRollbackSnapshot) {
        rollbackSnapshot_ = callbacks_.captureRollbackSnapshot(draft_.slotId, draft_.connectionId);
    }
    if (callbacks_.writeDraftSettings) { callbacks_.writeDraftSettings(draft_, isMoonlight_); }
    if (isMoonlight_) {
        if (callbacks_.bindMoonlight) {
            callbacks_.bindMoonlight(draft_.slotId, draft_.connectionId, draft_.type);
        }
        dispatch(reducer::apply_event::BindAccepted{});
        return;
    }
    if (callbacks_.bindSatellite) { callbacks_.bindSatellite(draft_.slotId, draft_.connectionId); }
    bindTimer_ = scheduler_->scheduleOnce(
        kBindBudgetMs, [this] { dispatch(reducer::apply_event::BindTimedOut{}); });
}

void ApplyBindingCoordinator::cancel() {
    const reducer::ApplyState before = apply_;
    const auto plan = reducer::planApplyCancel(before, rollbackSnapshot_.active);
    if (!plan.acceptCancel) { return; }

    const QString slotId = draft_.slotId;
    apply_ = reducer::reduceApply(before, reducer::apply_event::Cancel{});
    stopTimers();

    if (plan.undoBinding && rollbackSnapshot_.active) {
        const ApplyBindSnapshot snap = std::move(rollbackSnapshot_);
        rollbackSnapshot_ = ApplyBindSnapshot{};
        if (callbacks_.restoreRollbackSnapshot) { callbacks_.restoreRollbackSnapshot(snap); }
    } else {
        rollbackSnapshot_ = ApplyBindSnapshot{};
    }

    if (plan.revertDirectToStandard && !slotId.isEmpty() && callbacks_.setSlotPath) {
        const QString resolvedId =
            callbacks_.resolveSlotIdForBind ? callbacks_.resolveSlotIdForBind(slotId) : slotId;
        callbacks_.setSlotPath(resolvedId.isEmpty() ? slotId : resolvedId,
                               QStringLiteral("standard"));
    }

    Q_EMIT applyChanged();
    Q_EMIT applyFinished(false,
                         apply_.failure.has_value() ? applyFailureWireToken(*apply_.failure)
                                                    : QStringLiteral("cancelled"),
                         apply_.directFellBack);
}

void ApplyBindingCoordinator::onSlotRegistrationFailed(const QString& slotId) {
    if (apply_.phase != reducer::ApplyPhase::Binding || slotId != draft_.slotId) { return; }
    dispatch(reducer::apply_event::BindRejected{false});
}

void ApplyBindingCoordinator::onBindRejected(bool unreachable) {
    dispatch(reducer::apply_event::BindRejected{unreachable});
}

void ApplyBindingCoordinator::dispatch(const reducer::ApplyEvent& event) {
    const reducer::ApplyState before = apply_;
    apply_ = reducer::reduceApply(before, event);
    if (apply_.phase == before.phase && apply_.connection == before.connection &&
        apply_.destination == before.destination &&
        apply_.elapsedMsOnStep == before.elapsedMsOnStep &&
        apply_.directFellBack == before.directFellBack) {
        return;
    }

    const bool enteredBinding = before.phase == reducer::ApplyPhase::SwitchingPath &&
                                apply_.phase == reducer::ApplyPhase::Binding;
    if (before.phase == reducer::ApplyPhase::SwitchingPath &&
        apply_.phase != reducer::ApplyPhase::SwitchingPath && pathTimer_.valid()) {
        scheduler_->cancel(pathTimer_);
        pathTimer_ = {};
    }
    if (!reducer::applyInFlight(apply_)) {
        stopTimers();
        rollbackSnapshot_ = ApplyBindSnapshot{};
    }

    Q_EMIT applyChanged();
    if (enteredBinding) { beginBind(); }

    switch (apply_.phase) {
    case reducer::ApplyPhase::Succeeded:
        Q_EMIT applyFinished(true, QString(), apply_.directFellBack);
        break;
    case reducer::ApplyPhase::Failed:
    case reducer::ApplyPhase::Cancelled:
        Q_EMIT applyFinished(false,
                             apply_.failure.has_value() ? applyFailureWireToken(*apply_.failure)
                                                        : QStringLiteral("bindRejected"),
                             apply_.directFellBack);
        break;
    default:
        break;
    }
}

void ApplyBindingCoordinator::checkPathSettled() {
    if (callbacks_.resolveSlotIdForBind) {
        const QString liveId = callbacks_.resolveSlotIdForBind(draft_.slotId);
        if (liveId != draft_.slotId && !liveId.isEmpty()) { draft_.slotId = liveId; }
    }
    const models::ControllerSlot* live =
        callbacks_.slotById ? callbacks_.slotById(draft_.slotId) : nullptr;
    if (live == nullptr) { return; }
    const bool switching = reducer::slotPathSwitching(
        live->pathPhase, live->desiredPath, live->usbDirect, live->liveRates.directPollHz,
        live->directFailure.has_value(), live->waitingForController);
    if (switching) { return; }
    dispatch(reducer::apply_event::PathSettled{live->pathPhase == reducer::UsbPhase::Direct});
}

void ApplyBindingCoordinator::checkBindReadback(const models::ControllerSlot& slot) {
    if (apply_.elapsedMsOnStep <= 0) { return; }
    const bool stillBound =
        slot.boundConnectionId.has_value() && *slot.boundConnectionId == draft_.connectionId;
    if (!stillBound) {
        dispatch(reducer::apply_event::BindRejected{false});
        return;
    }
    if (slot.connected()) { dispatch(reducer::apply_event::BindReadback{slot.bindingResult}); }
}

void ApplyBindingCoordinator::onTick() {
    dispatch(reducer::apply_event::Tick{kApplyTickMs});
    if (!inFlight()) { return; }

    const models::ControllerSlot* slot =
        callbacks_.slotById ? callbacks_.slotById(draft_.slotId) : nullptr;
    const QString resolved = callbacks_.resolveSlotIdForBind
                                 ? callbacks_.resolveSlotIdForBind(draft_.slotId)
                                 : QString();
    if (slot == nullptr && resolved.isEmpty()) {
        dispatch(reducer::apply_event::SlotVanished{});
        return;
    }
    if (apply_.phase == reducer::ApplyPhase::SwitchingPath) {
        checkPathSettled();
        return;
    }
    if (isMoonlight_) {
        if (callbacks_.setMoonlightTypeSeed) {
            callbacks_.setMoonlightTypeSeed(draft_.connectionId, draft_.type);
        }
        return;
    }
    if (slot != nullptr) { checkBindReadback(*slot); }
}

} // namespace dish::composer
