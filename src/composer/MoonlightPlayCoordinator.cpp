// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/MoonlightPlayCoordinator.h"

#include "composer/PowerLifecycleBridge.h"
#include "source/moonlight/MoonlightManager.h"

#include <QSignalBlocker>

namespace dish::composer {

MoonlightPlayCoordinator::MoonlightPlayCoordinator(
    source::moon::MoonlightManager* moonlight, source::PriorityRequester* priority,
    source::screen::VideoFrameExchange* frameExchange,
    const source::screen::VideoCapabilities* videoCaps, QObject* parent)
    : QObject(parent), moonlight_(moonlight), priority_(priority), frameExchange_(frameExchange),
      videoCaps_(videoCaps) {
    if (moonlight_ != nullptr) {
        QObject::connect(moonlight_, &source::moon::MoonlightManager::rowsChanged, this, [this] {
            if (!activeHostUuid_.isEmpty() && moonlight_->activePlayHostUuid() != activeHostUuid_) {
                activeHostUuid_.clear();
                activeAppId_.clear();
                activeAppName_.clear();
                if (frameExchange_ != nullptr) { frameExchange_->clear(); }
            }
            Q_EMIT stateChanged();
        });
        QObject::connect(moonlight_, &source::moon::MoonlightManager::appsChanged, this,
                         [this](const QString& uuid) {
                             Q_EMIT appsChangedForHost(uuid);
                             Q_EMIT stateChanged();
                         });
        QObject::connect(moonlight_, &source::moon::MoonlightManager::playHdrModeChanged, this,
                         [this](const QString& uuid, bool) {
                             if (uuid == activeHostUuid_) { Q_EMIT stateChanged(); }
                         });
        QObject::connect(moonlight_, &source::moon::MoonlightManager::playReconfigureFinished, this,
                         [this](const QString& uuid, bool ok) {
                             if (uuid != activeHostUuid_) { return; }
                             Q_EMIT reconfigureFinished(ok);
                             Q_EMIT stateChanged();
                         });
    }
}

MoonlightPlayCoordinator::~MoonlightPlayCoordinator() {
    const QSignalBlocker block(this);
    if (!activeHostUuid_.isEmpty() || isPlayOpen()) { stopPlay(/*clearExchange=*/false); }
}

bool MoonlightPlayCoordinator::isPlayOpen() const noexcept {
    return !activeHostUuid_.isEmpty() && moonlight_ != nullptr &&
           moonlight_->activePlayHostUuid() == activeHostUuid_;
}

bool MoonlightPlayCoordinator::knowsHost(const QString& connectionId) const {
    return moonlight_ != nullptr && !connectionId.isEmpty() && moonlight_->knows(connectionId);
}

QString MoonlightPlayCoordinator::hostDisplayName(const QString& connectionId) const {
    if (moonlight_ != nullptr && moonlight_->knows(connectionId)) {
        if (const auto row = moonlight_->row(connectionId); row.has_value()) { return row->name; }
    }
    return {};
}

bool MoonlightPlayCoordinator::startPlay(const QString& hostUuid, const QString& appId,
                                         const QString& appName,
                                         const moonrtsp::StreamConfig& cfg) {
    if (moonlight_ == nullptr || hostUuid.isEmpty() || videoCaps_ == nullptr) { return false; }
    QString resolvedName = appName;
    if (resolvedName.isEmpty()) {
        for (const auto& a : moonlight_->apps(hostUuid)) {
            if (a.id == appId) {
                resolvedName = a.title;
                break;
            }
        }
    }
    const bool ok = moonlight_->startPlayApp(hostUuid, appId, resolvedName, cfg, frameExchange_,
                                             *videoCaps_, priority_);
    if (ok) {
        activeHostUuid_ = hostUuid;
        activeAppId_ = appId;
        activeAppName_ = std::move(resolvedName);
    } else {
        activeHostUuid_.clear();
        activeAppId_.clear();
        activeAppName_.clear();
    }
    Q_EMIT stateChanged();
    return ok;
}

bool MoonlightPlayCoordinator::reconfigurePlay(const moonrtsp::StreamConfig& cfg) {
    if (!isPlayOpen() || moonlight_ == nullptr) { return false; }
    return moonlight_->reconfigurePlayApp(activeHostUuid_, cfg);
}

void MoonlightPlayCoordinator::stopPlay(bool clearExchange) {
    if (activeHostUuid_.isEmpty() && !isPlayOpen()) { return; }
    activeHostUuid_.clear();
    activeAppId_.clear();
    activeAppName_.clear();
    if (moonlight_ != nullptr) { moonlight_->stopPlayApp(); }
    if (clearExchange && frameExchange_ != nullptr) { frameExchange_->clear(); }
    Q_EMIT stateChanged();
}

void MoonlightPlayCoordinator::setAudioMuted(bool muted) noexcept {
    if (isPlayOpen() && moonlight_ != nullptr) { moonlight_->setPlayAudioMuted(muted); }
}

void MoonlightPlayCoordinator::quitHostApp(const QString& hostUuid) {
    if (moonlight_ != nullptr && !hostUuid.isEmpty()) { moonlight_->quitHostApp(hostUuid); }
}

MoonlightPlayProjectionInput MoonlightPlayCoordinator::projectionInput() const {
    MoonlightPlayProjectionInput in;
    in.open = isPlayOpen();
    if (!in.open || moonlight_ == nullptr) { return in; }
    in.hostUuid = activeHostUuid_;
    in.appId = activeAppId_;
    in.appName = activeAppName_;
    in.pcName = hostDisplayName(activeHostUuid_);
    if (in.pcName.isEmpty()) { in.pcName = activeHostUuid_; }
    in.hdrActive = moonlight_->activePlayHdr10();
    in.hdrMeta = moonlight_->activePlayHdrMetadata();
    in.reconfiguring = moonlight_->activePlayReconfiguring();
    in.counters = moonlight_->activePlayCounters();
    return in;
}

std::vector<PcRecordView>
MoonlightPlayCoordinator::pairedPcViews(const QSet<QString>& excludeIps,
                                        const PowerLifecycleBridge* power) const {
    std::vector<PcRecordView> out;
    if (moonlight_ == nullptr) { return out; }
    for (const auto& mrow : moonlight_->rows()) {
        if (!mrow.paired) { continue; }
        if (!mrow.address.isEmpty() && excludeIps.contains(mrow.address)) { continue; }
        const bool online = mrow.reachable();
        PcRecordView v;
        v.connectionId = mrow.uuid;
        v.name = mrow.name;
        v.address = mrow.address;
        v.live = online;
        v.isMoonlight = true;
        v.moonlightVendor = mrow.vendor;
        v.moonlightDiscovered = online;
        v.moonlightMacAddress = mrow.macAddress;
        v.moonlightLastAppId = mrow.lastAppId;
        v.moonlightLastAppName = mrow.lastAppName;
        v.canWake = !online && !mrow.macAddress.isEmpty();
        v.waking = power != nullptr && power->isWakingPc(mrow.uuid);
        v.wakeStillWaiting = power != nullptr && power->isStillWaitingPc(mrow.uuid);
        v.wakeTimedOut = power != nullptr && power->isWakeTimedOutPc(mrow.uuid);
        out.push_back(std::move(v));
    }
    return out;
}

} // namespace dish::composer
