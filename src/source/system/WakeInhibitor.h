// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Holds the machine — and optionally the panel and the lid — awake while Dish
// streams. A Gateway: fully asynchronous D-Bus inhibits (zero QDBus::Block on
// the GUI thread) across:
//   - Flatpak / sandboxed sessions: org.freedesktop.portal.Inhibit (flags 8|4)
//   - Native sessions: org.freedesktop.login1 ("idle", "handle-lid-switch")
//     and org.freedesktop.ScreenSaver.Inhibit.
// Releases all active holds cleanly on destruction.

#pragma once

#include "core/reducer/KeepAwake.h"

#include <QDBusUnixFileDescriptor>
#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <optional>

namespace dish::source {

// Abstract so tests can pin the lifecycle without a live session bus.
class WakeInhibitor : public QObject {
    Q_OBJECT
  public:
    explicit WakeInhibitor(QObject* parent = nullptr) : QObject(parent) {}
    ~WakeInhibitor() override = default;

    // Idempotent and absolute: callers pass the hold they want, not a delta.
    virtual void apply(const reducer::KeepAwakeHold& hold, const QString& reason) = 0;
    // What was actually achieved, which a refused lock makes less than asked.
    virtual reducer::KeepAwakeHold held() const = 0;
};

// One logind Manager.Inhibit(what, "Dish", reason, "block") call: the lock's
// fd, or an invalid one when logind is absent or refuses. Used by tests to
// drive deterministic lock grants without a live system bus.
using LogindInhibit =
    std::function<QDBusUnixFileDescriptor(const QString& what, const QString& reason)>;

// Pure policy helpers (DESK-EDGE-24):
//   - Prefer org.freedesktop.portal.Inhibit inside Flatpak or when logind is
//     unavailable.
//   - Portal Inhibit flags: 4 = Suspend, 8 = Idle (8 | 4 = 12 for display+system).
constexpr bool shouldUseInhibitPortal(bool runningInFlatpak, bool logindAvailable) noexcept {
    return runningInFlatpak || !logindAvailable;
}

constexpr unsigned int portalInhibitFlagsFor(reducer::KeepAwakeReach reach) noexcept {
    switch (reach) {
    case reducer::KeepAwakeReach::SystemAndDisplay:
        return 8U | 4U; // Idle | Suspend
    case reducer::KeepAwakeReach::System:
        return 4U; // Suspend
    case reducer::KeepAwakeReach::None:
    default:
        return 0U;
    }
}

class FreedesktopWakeInhibitor : public WakeInhibitor {
    Q_OBJECT
  public:
    // Async live D-Bus backend (portal in Flatpak, async logind + ScreenSaver natively).
    explicit FreedesktopWakeInhibitor(QObject* parent = nullptr);
    // Injected synchronous logind gateway for deterministic unit tests.
    explicit FreedesktopWakeInhibitor(LogindInhibit inhibit, QObject* parent = nullptr);
    ~FreedesktopWakeInhibitor() override;

    void apply(const reducer::KeepAwakeHold& hold, const QString& reason) override;
    reducer::KeepAwakeHold held() const override;

  private:
    reducer::KeepAwakeReach heldReach() const;
    void acquireSystem(const QString& reason);
    void releaseSystem();
    void acquireDisplay(const QString& reason);
    void releaseDisplay();
    void acquireLid(const QString& reason);
    void releaseLid();
    void acquirePortal(reducer::KeepAwakeReach reach, const QString& reason);
    void releasePortal();

    LogindInhibit inhibit_;
    bool useInjectedLogind_ = false;
    bool useFlatpakPortal_ = false;

    std::uint64_t systemGen_ = 0ULL;
    std::uint64_t displayGen_ = 0ULL;
    std::uint64_t lidGen_ = 0ULL;
    std::uint64_t portalGen_ = 0ULL;

    bool systemInFlight_ = false;
    bool displayInFlight_ = false;
    bool lidInFlight_ = false;
    bool portalInFlight_ = false;

    std::optional<unsigned int> cookie_;
    QString portalRequestPath_;
    reducer::KeepAwakeReach portalReach_ = reducer::KeepAwakeReach::None;
    // Each held open for its inhibit's lifetime: logind releases when it closes.
    QDBusUnixFileDescriptor logindFd_;
    QDBusUnixFileDescriptor lidFd_;
};

} // namespace dish::source
