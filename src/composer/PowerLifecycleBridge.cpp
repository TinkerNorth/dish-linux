// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/PowerLifecycleBridge.h"

#include "Models/ScreenModels.h"
#include "core/screen/ScreenTransientClock.h"
#include "source/connection/WakeOnLanSender.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/screen/ScreenControlGateway.h"

#include <QPointer>

#include <utility>

namespace dish::composer {

PowerLifecycleBridge::PowerLifecycleBridge(net::WifiConnectionManager* wifi,
                                           source::moon::MoonlightManager* moonlight,
                                           Callbacks callbacks, QObject* parent)
    : PowerLifecycleBridge(static_cast<source::screen::IScreenControlTransport*>(nullptr),
                           moonlight, std::move(callbacks), nullptr, parent) {
    if (wifi != nullptr) {
        ownedTransport_ = std::make_unique<source::screen::ScreenControlGateway>(wifi, nullptr);
        transport_ = ownedTransport_.get();
    }
}

PowerLifecycleBridge::PowerLifecycleBridge(source::screen::IScreenControlTransport* transport,
                                           source::moon::MoonlightManager* moonlight,
                                           Callbacks callbacks, const ports::IClock* clock,
                                           QObject* parent)
    : QObject(parent), transport_(transport), moonlight_(moonlight),
      clock_(clock != nullptr ? clock : &defaultClock_), callbacks_(std::move(callbacks)) {}

void PowerLifecycleBridge::clearSleepResume() {
    if (!sleepResumeActive_ && sleepResumeConnId_.isEmpty()) { return; }
    sleepResumeActive_ = false;
    sleepResumeConnId_.clear();
    sleepResumeAppId_.clear();
    sleepResumeWasMoonlight_ = false;
    sleepResumeUntilMs_ = 0;
}

void PowerLifecycleBridge::enterSleepResumeWaitForTest(const QString& connId,
                                                       const QString& appId) {
    sleepResumeActive_ = true;
    sleepResumeWasMoonlight_ = false;
    sleepResumeConnId_ = connId;
    sleepResumeAppId_ = appId;
    sleepResumeUntilMs_ = 999'999'999'999LL;
}

void PowerLifecycleBridge::prepareForSleep() {
    clearSleepResume();
    if (!callbacks_.activePlayback) { return; }
    const ActivePlaybackSnapshot snap = callbacks_.activePlayback();
    if (snap.isMoonlight && !snap.connectionId.isEmpty()) {
        sleepResumeConnId_ = snap.connectionId;
        sleepResumeAppId_ = snap.appId;
        sleepResumeWasMoonlight_ = true;
        if (callbacks_.stopLocalPlayback) { callbacks_.stopLocalPlayback(true); }
        Q_EMIT stateChanged();
        return;
    }
    if (snap.isSatellite && snap.hasVideo && !snap.connectionId.isEmpty()) {
        sleepResumeConnId_ = snap.connectionId;
        sleepResumeAppId_ = snap.appId;
        sleepResumeWasMoonlight_ = false;
        if (callbacks_.stopLocalPlayback) { callbacks_.stopLocalPlayback(true); }
        if (transport_ != nullptr) {
            if (snap.speaksV8 && !snap.activeMultiStreamId.isEmpty()) {
                transport_->deleteScreenStream(snap.connectionId, snap.activeMultiStreamId,
                                               /*stopApp=*/false, this,
                                               [](int, bool, const QString&) {});
            } else {
                models::ScreenWriteRequest stopReq;
                stopReq.video = QStringLiteral("none");
                const QString lang =
                    callbacks_.acceptLanguage ? callbacks_.acceptLanguage() : QStringLiteral("en");
                transport_->writeScreen(snap.connectionId, stopReq, lang, this,
                                        [](const models::ScreenResponse&) {});
            }
        }
        Q_EMIT stateChanged();
    }
}

void PowerLifecycleBridge::resumeFromSleep() {
    if (sleepResumeConnId_.isEmpty()) { return; }
    sleepResumeActive_ = true;
    sleepResumeUntilMs_ = nowMs() + dish::screen::kSleepResumeTimeoutMs;
    const auto sendWol = [this](const QString& mac, const QString& ip) {
        return callbacks_.sendWakeOnLan ? callbacks_.sendWakeOnLan(mac, ip)
                                        : source::connection::sendWakeOnLanPacket(mac, ip);
    };
    if (sleepResumeWasMoonlight_) {
        const QString uuid = sleepResumeConnId_;
        const QString appId = sleepResumeAppId_;
        if (moonlight_ != nullptr) {
            if (const auto row = moonlight_->row(uuid);
                row.has_value() && !row->macAddress.isEmpty()) {
                sendWol(row->macAddress, row->address);
            }
            clearSleepResume();
            if (callbacks_.playMoonlightApp) { callbacks_.playMoonlightApp(uuid, appId); }
        }
    } else if (transport_ != nullptr) {
        const QString mac = transport_->macAddressFor(sleepResumeConnId_);
        if (!mac.isEmpty()) { sendWol(mac, transport_->knownIpFor(sleepResumeConnId_)); }
        const auto pc = transport_->knownPc(sleepResumeConnId_);
        if (pc.has_value() && pc->live) {
            const QString id = sleepResumeConnId_;
            const QString app =
                sleepResumeAppId_.isEmpty() ? QStringLiteral("desktop") : sleepResumeAppId_;
            clearSleepResume();
            if (callbacks_.playSatelliteApp) { callbacks_.playSatelliteApp(id, app); }
        }
    }
    Q_EMIT stateChanged();
}

bool PowerLifecycleBridge::canWakePc(const QString& connectionId) const {
    if (connectionId.isEmpty()) { return false; }
    if (transport_ != nullptr && !transport_->macAddressFor(connectionId).isEmpty()) {
        return true;
    }
    if (moonlight_ != nullptr) {
        if (const auto row = moonlight_->row(connectionId);
            row.has_value() && !row->macAddress.isEmpty()) {
            return true;
        }
    }
    return false;
}

bool PowerLifecycleBridge::isWakingPc(const QString& connectionId) const {
    const auto it = wakeRecords_.constFind(connectionId);
    return it != wakeRecords_.constEnd() && it->wakingUntilMs > nowMs();
}

bool PowerLifecycleBridge::wakePc(const QString& connectionId, const QString& andPlayAppId) {
    QString mac;
    QString ip;
    if (transport_ != nullptr) {
        mac = transport_->macAddressFor(connectionId);
        ip = transport_->knownIpFor(connectionId);
    }
    if (mac.isEmpty() && moonlight_ != nullptr) {
        if (const auto row = moonlight_->row(connectionId)) {
            mac = row->macAddress;
            ip = row->address;
        }
    }
    if (mac.isEmpty()) { return false; }
    const bool sent = callbacks_.sendWakeOnLan
                          ? callbacks_.sendWakeOnLan(mac, ip)
                          : source::connection::sendWakeOnLanPacket(mac, ip);
    if (!sent) { return false; }

    WakeRecord& rec = wakeRecords_[connectionId];
    rec.wakingUntilMs = nowMs() + dish::screen::kWakeOnLanTimeoutMs;
    if (!andPlayAppId.isEmpty()) { rec.wakePlayAppId = andPlayAppId; }
    if (transport_ != nullptr) { transport_->connectIfKnown(connectionId); }
    Q_EMIT stateChanged();
    return true;
}

bool PowerLifecycleBridge::cancelWakePc(const QString& connectionId) {
    const auto it = wakeRecords_.find(connectionId);
    if (it == wakeRecords_.end() || it->wakingUntilMs <= nowMs()) {
        if (it != wakeRecords_.end()) { wakeRecords_.erase(it); }
        return false;
    }
    wakeRecords_.erase(it);
    Q_EMIT stateChanged();
    return true;
}

bool PowerLifecycleBridge::putPcToSleep(const QString& connectionId) {
    if (transport_ == nullptr || connectionId.isEmpty()) { return false; }
    if (callbacks_.activePlayback) {
        const auto snap = callbacks_.activePlayback();
        if (snap.isSatellite && snap.connectionId == connectionId && callbacks_.stopLocalPlayback) {
            callbacks_.stopLocalPlayback(true);
        }
    }
    return transport_->putHostToSleep(connectionId, this,
                                      [self = QPointer<PowerLifecycleBridge>(this),
                                       connectionId](int status, bool reachable, const QString&) {
                                          auto* const s = self.data();
                                          if (s == nullptr) { return; }
                                          HostSleepOutcome outcome = HostSleepOutcome::Failed;
                                          if (reachable && status >= 200 && status <= 299) {
                                              outcome = HostSleepOutcome::Succeeded;
                                          } else if (status == 403) {
                                              outcome = HostSleepOutcome::ForbiddenOnHost;
                                          }
                                          Q_EMIT s->hostSleepCompleted(connectionId, outcome);
                                          Q_EMIT s->stateChanged();
                                      });
}

bool PowerLifecycleBridge::onPcBecameLive(const QString& connectionId) {
    bool changed = false;
    if (auto it = wakeRecords_.find(connectionId);
        it != wakeRecords_.end() && it->wakingUntilMs > 0) {
        it->wakingUntilMs = 0;
        const auto wakeApp = it->wakePlayAppId;
        it->wakePlayAppId.reset();
        if (wakeApp.has_value() && !wakeApp->isEmpty() && callbacks_.playSatelliteApp) {
            callbacks_.playSatelliteApp(connectionId, *wakeApp);
        }
        changed = true;
    }
    if (sleepResumeActive_ && !sleepResumeWasMoonlight_ && sleepResumeConnId_ == connectionId) {
        const QString resumeApp =
            sleepResumeAppId_.isEmpty() ? QStringLiteral("desktop") : sleepResumeAppId_;
        clearSleepResume();
        if (callbacks_.playSatelliteApp) { callbacks_.playSatelliteApp(connectionId, resumeApp); }
        changed = true;
    }
    return changed;
}

bool PowerLifecycleBridge::tickTimeouts() {
    const std::int64_t now = nowMs();
    bool changed = false;
    for (auto& rec : wakeRecords_) {
        if (rec.wakingUntilMs > 0 && now >= rec.wakingUntilMs) {
            rec.wakingUntilMs = 0;
            rec.wakePlayAppId.reset();
            changed = true;
        }
    }
    if (sleepResumeActive_ && sleepResumeUntilMs_ > 0 && now >= sleepResumeUntilMs_) {
        clearSleepResume();
        changed = true;
    }
    return changed;
}

void PowerLifecycleBridge::removePc(const QString& connectionId) {
    wakeRecords_.remove(connectionId);
}

void PowerLifecycleBridge::migrateConnectionId(const QString& oldId, const QString& newId) {
    if (oldId == newId) { return; }
    if (wakeRecords_.contains(oldId)) { wakeRecords_.insert(newId, wakeRecords_.take(oldId)); }
    if (sleepResumeConnId_ == oldId) { sleepResumeConnId_ = newId; }
}

bool PowerLifecycleBridge::shutdown(std::function<void()> onDispatchedDone) {
    if (shutDown_) {
        if (onDispatchedDone) { onDispatchedDone(); }
        return false;
    }
    shutDown_ = true;
    const ActivePlaybackSnapshot snap =
        callbacks_.activePlayback ? callbacks_.activePlayback() : ActivePlaybackSnapshot{};
    clearSleepResume();
    if (callbacks_.stopLocalPlayback) { callbacks_.stopLocalPlayback(true); }

    if (transport_ != nullptr && snap.isSatellite && !snap.connectionId.isEmpty()) {
        // MS-LIN-05: on Protocol v8 streams, leave cleanly via
        // DELETE /api/screen/streams/:id?stopApp=false so quitting Dish never
        // kills a shared game for other viewers.
        if (snap.speaksV8 && !snap.activeMultiStreamId.isEmpty()) {
            transport_->deleteScreenStream(
                snap.connectionId, snap.activeMultiStreamId,
                /*stopApp=*/false, nullptr,
                [cb = std::move(onDispatchedDone)](int, bool, const QString&) {
                    if (cb) { cb(); }
                });
            return true;
        }
        models::ScreenWriteRequest stopReq;
        if (snap.hasVideo) { stopReq.video = QStringLiteral("none"); }
        if (snap.hasAudio && !snap.hasVideo) { stopReq.audio = QStringLiteral("none"); }
        if (stopReq.video.has_value() || stopReq.audio.has_value()) {
            const QString lang =
                callbacks_.acceptLanguage ? callbacks_.acceptLanguage() : QStringLiteral("en");
            transport_->writeScreen(
                snap.connectionId, stopReq, lang, nullptr,
                [cb = std::move(onDispatchedDone)](const models::ScreenResponse&) {
                    if (cb) { cb(); }
                });
            return true;
        }
    }
    if (onDispatchedDone) { onDispatchedDone(); }
    return false;
}

} // namespace dish::composer
