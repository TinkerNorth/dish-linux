// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/PowerLifecycleBridge.h"

#include "Models/ScreenModels.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "source/connection/WakeOnLanSender.h"
#include "source/moonlight/MoonlightManager.h"

#include <QPointer>

#include <chrono>
#include <utility>

namespace dish::composer {

namespace {

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

PowerLifecycleBridge::PowerLifecycleBridge(net::WifiConnectionManager* wifi,
                                           source::moon::MoonlightManager* moonlight,
                                           Callbacks callbacks, QObject* parent)
    : QObject(parent), wifi_(wifi), moonlight_(moonlight), callbacks_(std::move(callbacks)) {}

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
        if (wifi_ != nullptr) {
            if (snap.speaksV8 && !snap.activeMultiStreamId.isEmpty()) {
                wifi_->deleteScreenStream(snap.connectionId, snap.activeMultiStreamId,
                                          /*stopApp=*/false, [](int, bool, const QString&) {});
            } else {
                models::ScreenWriteRequest stopReq;
                stopReq.video = QStringLiteral("none");
                const QString lang =
                    callbacks_.acceptLanguage ? callbacks_.acceptLanguage() : QStringLiteral("en");
                wifi_->writeScreen(snap.connectionId, stopReq, lang,
                                   [](const models::ScreenResponse&) {});
            }
        }
        Q_EMIT stateChanged();
    }
}

void PowerLifecycleBridge::resumeFromSleep() {
    if (sleepResumeConnId_.isEmpty()) { return; }
    sleepResumeActive_ = true;
    sleepResumeUntilMs_ = steadyNowMs() + 12'000LL;
    if (sleepResumeWasMoonlight_) {
        const QString uuid = sleepResumeConnId_;
        const QString appId = sleepResumeAppId_;
        if (moonlight_ != nullptr) {
            if (const auto row = moonlight_->row(uuid);
                row.has_value() && !row->macAddress.isEmpty()) {
                source::connection::sendWakeOnLanPacket(row->macAddress, row->address);
            }
            clearSleepResume();
            if (callbacks_.playMoonlightApp) { callbacks_.playMoonlightApp(uuid, appId); }
        }
    } else if (wifi_ != nullptr) {
        const QString mac = wifi_->macAddressFor(sleepResumeConnId_);
        if (!mac.isEmpty()) {
            const auto srv = wifi_->resolveKnownServer(sleepResumeConnId_);
            source::connection::sendWakeOnLanPacket(mac, srv.has_value() ? srv->ip : QString());
        }
        const auto* conn = wifi_->get(sleepResumeConnId_);
        if (conn != nullptr && conn->state() == net::SessionState::Live) {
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
    if (wifi_ != nullptr && !wifi_->macAddressFor(connectionId).isEmpty()) { return true; }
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
    return it != wakeRecords_.constEnd() && it->wakingUntilMs > steadyNowMs();
}

bool PowerLifecycleBridge::wakePc(const QString& connectionId, const QString& andPlayAppId) {
    QString mac;
    QString ip;
    if (wifi_ != nullptr) {
        mac = wifi_->macAddressFor(connectionId);
        if (const auto srv = wifi_->resolveKnownServer(connectionId)) { ip = srv->ip; }
    }
    if (mac.isEmpty() && moonlight_ != nullptr) {
        if (const auto row = moonlight_->row(connectionId)) {
            mac = row->macAddress;
            ip = row->address;
        }
    }
    if (mac.isEmpty()) { return false; }
    if (!source::connection::sendWakeOnLanPacket(mac, ip)) { return false; }

    WakeRecord& rec = wakeRecords_[connectionId];
    rec.wakingUntilMs = steadyNowMs() + 35'000LL;
    if (!andPlayAppId.isEmpty()) { rec.wakePlayAppId = andPlayAppId; }
    if (wifi_ != nullptr) {
        if (const auto srv = wifi_->resolveKnownServer(connectionId)) {
            wifi_->connectTo(*srv, net::ConnectIntent::UserInitiated);
        }
    }
    Q_EMIT stateChanged();
    return true;
}

bool PowerLifecycleBridge::putPcToSleep(const QString& connectionId) {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return false; }
    if (callbacks_.activePlayback) {
        const auto snap = callbacks_.activePlayback();
        if (snap.isSatellite && snap.connectionId == connectionId && callbacks_.stopLocalPlayback) {
            callbacks_.stopLocalPlayback(true);
        }
    }
    QPointer<PowerLifecycleBridge> self(this);
    return wifi_->putHostToSleep(connectionId,
                                 [self, connectionId](int status, bool reachable, const QString&) {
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
    const std::int64_t now = steadyNowMs();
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

    if (wifi_ != nullptr && snap.isSatellite && !snap.connectionId.isEmpty()) {
        // MS-LIN-05: on Protocol v8 streams, leave cleanly via
        // DELETE /api/screen/streams/:id?stopApp=false so quitting Dish never
        // kills a shared game for other viewers.
        if (snap.speaksV8 && !snap.activeMultiStreamId.isEmpty()) {
            wifi_->deleteScreenStream(
                snap.connectionId, snap.activeMultiStreamId,
                /*stopApp=*/false, [cb = std::move(onDispatchedDone)](int, bool, const QString&) {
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
            wifi_->writeScreen(snap.connectionId, stopReq, lang,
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
