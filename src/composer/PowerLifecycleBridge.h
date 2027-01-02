// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns D-100 Steam Deck / Linux sleep/resume auto-reconnect, D-101 Wake-on-LAN
// & remote PC sleep, and bounded quit flush (sending DELETE /api/screen/streams/:id?stopApp=false
// for v8 streams so quitting Dish never kills another viewer's game, MS-LIN-05).
// Strictly pure composer layer: ZERO tr(), ZERO QVariantMap, ZERO QML imports.

#pragma once

#include "core/ports/IClock.h"
#include "core/screen/WakeSessionMachine.h"
#include "source/screen/IScreenControlTransport.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::moon {
class MoonlightManager;
} // namespace dish::source::moon

namespace dish::composer {

enum class HostSleepOutcome : std::uint8_t {
    Succeeded = 0,
    ForbiddenOnHost = 1,
    Failed = 2,
};

class PowerLifecycleBridge : public QObject {
    Q_OBJECT

  public:
    struct ActivePlaybackSnapshot {
        bool isMoonlight = false;
        bool isSatellite = false;
        bool hasVideo = false;
        bool hasAudio = false;
        bool speaksV8 = false;
        QString connectionId;
        QString appId;
        QString activeMultiStreamId;
    };

    struct Callbacks {
        std::function<ActivePlaybackSnapshot()> activePlayback;
        std::function<void(bool clearExchange)> stopLocalPlayback;
        std::function<void(const QString& connId, const QString& appId)> playSatelliteApp;
        std::function<void(const QString& hostUuid, const QString& appId)> playMoonlightApp;
        std::function<QString()> acceptLanguage;
        // Optional override for Wake-on-LAN transmission (defaults to WakeOnLanSender).
        std::function<bool(const QString& macAddress, const QString& hintIp)> sendWakeOnLan;
        // Optional override for Moonlight wake probing (defaults to moonlight_->probe()).
        std::function<void(const QString& hostUuid)> probeMoonlightHost;
    };

    PowerLifecycleBridge(net::WifiConnectionManager* wifi,
                         source::moon::MoonlightManager* moonlight, Callbacks callbacks = {},
                         QObject* parent = nullptr);
    PowerLifecycleBridge(source::screen::IScreenControlTransport* transport,
                         source::moon::MoonlightManager* moonlight, Callbacks callbacks = {},
                         const ports::IClock* clock = nullptr, QObject* parent = nullptr);
    ~PowerLifecycleBridge() override = default;

    PowerLifecycleBridge(const PowerLifecycleBridge&) = delete;
    PowerLifecycleBridge& operator=(const PowerLifecycleBridge&) = delete;

    void setCallbacks(Callbacks callbacks) noexcept { callbacks_ = std::move(callbacks); }
    // Detaches parent-owned callbacks during owner teardown.
    void clearCallbacks() noexcept { callbacks_ = {}; }

    // D-100 Sleep/Resume.
    void prepareForSleep();
    void resumeFromSleep();
    bool isReconnectingFromSleep() const noexcept { return sleepResumeActive_; }
    QString sleepResumeConnId() const { return sleepResumeConnId_; }
    QString sleepResumeAppId() const { return sleepResumeAppId_; }
    bool sleepResumeWasMoonlight() const noexcept { return sleepResumeWasMoonlight_; }
    void clearSleepResume();
    void enterSleepResumeWaitForTest(const QString& connId, const QString& appId);

    // D-101 / D-116 Wake-on-LAN & Remote Sleep.
    bool canWakePc(const QString& connectionId) const;
    bool isWakingPc(const QString& connectionId) const;
    bool isStillWaitingPc(const QString& connectionId) const;
    bool isWakeTimedOutPc(const QString& connectionId) const;
    std::uint64_t wakeAttemptToken(const QString& connectionId) const;
    bool matchesWakeAttempt(const QString& connectionId, std::uint64_t token) const;
    bool wakePc(const QString& connectionId, const QString& andPlayAppId = QString());
    bool cancelWakePc(const QString& connectionId);
    bool putPcToSleep(const QString& connectionId);

    // Called when a PC transitions to Live (fires pending WoL/sleep-resume plays).
    bool onPcBecameLive(const QString& connectionId);
    // Called on housekeeping tick to expire wake/sleep-resume windows.
    bool tickTimeouts();
    void removePc(const QString& connectionId);
    void migrateConnectionId(const QString& oldId, const QString& newId);

    // Bounded quit flush: sends DELETE /api/screen/streams/:id?stopApp=false for
    // v8 streams (MS-LIN-05) or sparse video:"none"/audio:"none" for v6 streams.
    bool shutdown(std::function<void()> onDispatchedDone = {});

  Q_SIGNALS:
    void stateChanged();
    void hostSleepCompleted(const QString& connectionId, dish::composer::HostSleepOutcome outcome);
    void wakeTimedOut(const QString& connectionId, const QString& pcName);

  private:
    std::int64_t nowMs() const noexcept { return clock_->nowMs(); }
    void pollMoonlightHost(const QString& hostUuid);
    void checkMoonlightHostOnline(const QString& hostUuid);
    void checkMoonlightHostsOnline();
    QString displayNameFor(const QString& connectionId) const;

    std::unique_ptr<source::screen::IScreenControlTransport> ownedTransport_;
    source::screen::IScreenControlTransport* transport_ = nullptr;
    source::moon::MoonlightManager* moonlight_ = nullptr;
    ports::SteadyClock defaultClock_;
    const ports::IClock* clock_ = nullptr;
    Callbacks callbacks_;

    bool sleepResumeActive_ = false;
    QString sleepResumeConnId_;
    QString sleepResumeAppId_;
    bool sleepResumeWasMoonlight_ = false;
    std::int64_t sleepResumeUntilMs_ = 0;
    QHash<QString, dish::screen::WakeSessionMachine> wakeMachines_;
    bool shutDown_ = false;
};

} // namespace dish::composer
