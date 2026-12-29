// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/WakeInhibitor.h"

#include "Util/Sandbox.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QLoggingCategory>
#include <QVariantMap>

#include <utility>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishWake, "dish.wake")

constexpr int kWakeCallTimeoutMs = 1500;

QString screenSaverService() { return QStringLiteral("org.freedesktop.ScreenSaver"); }
QString screenSaverPath() { return QStringLiteral("/org/freedesktop/ScreenSaver"); }
QString logindService() { return QStringLiteral("org.freedesktop.login1"); }
QString logindPath() { return QStringLiteral("/org/freedesktop/login1"); }
QString logindManager() { return QStringLiteral("org.freedesktop.login1.Manager"); }
QString portalService() { return QStringLiteral("org.freedesktop.portal.Desktop"); }
QString portalPath() { return QStringLiteral("/org/freedesktop/portal/desktop"); }
QString portalInhibitIface() { return QStringLiteral("org.freedesktop.portal.Inhibit"); }
QString portalRequestIface() { return QStringLiteral("org.freedesktop.portal.Request"); }
QString idleLock() { return QStringLiteral("idle"); }
QString lidLock() { return QStringLiteral("handle-lid-switch"); }

void closePortalHandleAsync(const QString& path) {
    if (path.isEmpty()) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }
    QDBusMessage msg = QDBusMessage::createMethodCall(portalService(), path, portalRequestIface(),
                                                      QStringLiteral("Close"));
    bus.send(msg);
}

void uninhibitScreenSaverAsync(unsigned int cookie) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        screenSaverService(), screenSaverPath(), screenSaverService(), QStringLiteral("UnInhibit"));
    msg << cookie;
    bus.send(msg);
}

} // namespace

FreedesktopWakeInhibitor::FreedesktopWakeInhibitor(QObject* parent)
    : WakeInhibitor(parent), useInjectedLogind_(false),
      useFlatpakPortal_(util::runningInFlatpak()) {}

FreedesktopWakeInhibitor::FreedesktopWakeInhibitor(LogindInhibit inhibit, QObject* parent)
    : WakeInhibitor(parent), inhibit_(std::move(inhibit)), useInjectedLogind_(true),
      useFlatpakPortal_(false) {}

FreedesktopWakeInhibitor::~FreedesktopWakeInhibitor() {
    // RAII: bump generations so any in-flight async reply releases immediately,
    // and release every currently held inhibit cleanly.
    releaseLid();
    releaseDisplay();
    releaseSystem();
    releasePortal();
}

reducer::KeepAwakeHold FreedesktopWakeInhibitor::held() const {
    return reducer::KeepAwakeHold{heldReach(), lidFd_.isValid()};
}

reducer::KeepAwakeReach FreedesktopWakeInhibitor::heldReach() const {
    if (!portalRequestPath_.isEmpty() && portalReach_ != reducer::KeepAwakeReach::None) {
        return portalReach_;
    }
    if (!logindFd_.isValid()) { return reducer::KeepAwakeReach::None; }
    return cookie_.has_value() ? reducer::KeepAwakeReach::SystemAndDisplay
                               : reducer::KeepAwakeReach::System;
}

void FreedesktopWakeInhibitor::apply(const reducer::KeepAwakeHold& hold, const QString& reason) {
    // DESK-EDGE-24: in Flatpak (and never blocking the GUI thread with QDBus::Block),
    // route system + display wake inhibition through org.freedesktop.portal.Inhibit.
    if (useFlatpakPortal_) {
        if (hold.reach == reducer::KeepAwakeReach::None) {
            releasePortal();
        } else {
            acquirePortal(hold.reach, reason);
        }
        return;
    }

    const bool wantSystem = hold.reach != reducer::KeepAwakeReach::None;
    const bool wantDisplay = hold.reach == reducer::KeepAwakeReach::SystemAndDisplay;

    if (wantSystem) {
        acquireSystem(reason);
    } else {
        releaseSystem();
        releasePortal();
    }
    if (wantDisplay) {
        acquireDisplay(reason);
    } else {
        releaseDisplay();
    }
    if (hold.lid) {
        acquireLid(reason);
    } else {
        releaseLid();
    }
}

void FreedesktopWakeInhibitor::acquirePortal(reducer::KeepAwakeReach reach, const QString& reason) {
    if (reach == reducer::KeepAwakeReach::None) {
        releasePortal();
        return;
    }
    if (!portalRequestPath_.isEmpty() && portalReach_ == reach) { return; }
    if (portalInFlight_ && portalReach_ == reach) { return; }

    releasePortal();
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }

    const unsigned int flags = portalInhibitFlagsFor(reach);
    QVariantMap options;
    options.insert(QStringLiteral("reason"), reason);

    QDBusMessage msg = QDBusMessage::createMethodCall(
        portalService(), portalPath(), portalInhibitIface(), QStringLiteral("Inhibit"));
    msg << QString() << flags << options;

    portalReach_ = reach;
    portalInFlight_ = true;
    const std::uint64_t gen = ++portalGen_;
    auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kWakeCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, gen, reach](QDBusPendingCallWatcher* w) {
                const QDBusPendingReply<QDBusObjectPath> reply = *w;
                w->deleteLater();
                if (gen != portalGen_) {
                    if (reply.isValid()) { closePortalHandleAsync(reply.value().path()); }
                    return;
                }
                portalInFlight_ = false;
                if (!reply.isValid()) {
                    portalReach_ = reducer::KeepAwakeReach::None;
                    qCDebug(lcDishWake) << "portal.Inhibit failed:" << reply.error().message();
                    return;
                }
                portalRequestPath_ = reply.value().path();
                portalReach_ = reach;
            });
}

void FreedesktopWakeInhibitor::releasePortal() {
    ++portalGen_;
    portalInFlight_ = false;
    portalReach_ = reducer::KeepAwakeReach::None;
    if (!portalRequestPath_.isEmpty()) {
        closePortalHandleAsync(portalRequestPath_);
        portalRequestPath_.clear();
    }
}

void FreedesktopWakeInhibitor::acquireSystem(const QString& reason) {
    if (logindFd_.isValid() || systemInFlight_) { return; }
    if (useInjectedLogind_) {
        logindFd_ = inhibit_(idleLock(), reason);
        return;
    }

    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        qCDebug(lcDishWake) << "system bus unavailable; falling back to portal.Inhibit";
        acquirePortal(reducer::KeepAwakeReach::System, reason);
        return;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(logindService(), logindPath(),
                                                      logindManager(), QStringLiteral("Inhibit"));
    msg << idleLock() << QStringLiteral("Dish") << reason << QStringLiteral("block");

    systemInFlight_ = true;
    const std::uint64_t gen = ++systemGen_;
    auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kWakeCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, gen, reason](QDBusPendingCallWatcher* w) {
                const QDBusPendingReply<QDBusUnixFileDescriptor> reply = *w;
                w->deleteLater();
                if (gen != systemGen_) { return; }
                systemInFlight_ = false;
                if (!reply.isValid()) {
                    qCDebug(lcDishWake) << "login1.Inhibit idle failed:" << reply.error().message();
                    acquirePortal(reducer::KeepAwakeReach::System, reason);
                    return;
                }
                logindFd_ = reply.value();
            });
}

void FreedesktopWakeInhibitor::releaseSystem() {
    ++systemGen_;
    systemInFlight_ = false;
    logindFd_ = QDBusUnixFileDescriptor();
}

void FreedesktopWakeInhibitor::acquireLid(const QString& reason) {
    if (lidFd_.isValid() || lidInFlight_) { return; }
    if (useInjectedLogind_) {
        lidFd_ = inhibit_(lidLock(), reason);
        if (!lidFd_.isValid()) {
            qCWarning(lcDishWake)
                << "no handle-lid-switch lock; closing the lid will still suspend";
        }
        return;
    }

    QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) { return; }

    QDBusMessage msg = QDBusMessage::createMethodCall(logindService(), logindPath(),
                                                      logindManager(), QStringLiteral("Inhibit"));
    msg << lidLock() << QStringLiteral("Dish") << reason << QStringLiteral("block");

    lidInFlight_ = true;
    const std::uint64_t gen = ++lidGen_;
    auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kWakeCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, gen](QDBusPendingCallWatcher* w) {
                const QDBusPendingReply<QDBusUnixFileDescriptor> reply = *w;
                w->deleteLater();
                if (gen != lidGen_) { return; }
                lidInFlight_ = false;
                if (!reply.isValid()) {
                    qCWarning(lcDishWake)
                        << "no handle-lid-switch lock; closing the lid will still suspend";
                    return;
                }
                lidFd_ = reply.value();
            });
}

void FreedesktopWakeInhibitor::releaseLid() {
    ++lidGen_;
    lidInFlight_ = false;
    lidFd_ = QDBusUnixFileDescriptor();
}

void FreedesktopWakeInhibitor::acquireDisplay(const QString& reason) {
    if (cookie_.has_value() || displayInFlight_) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }

    QDBusMessage msg = QDBusMessage::createMethodCall(
        screenSaverService(), screenSaverPath(), screenSaverService(), QStringLiteral("Inhibit"));
    msg << QStringLiteral("Dish") << reason;

    displayInFlight_ = true;
    const std::uint64_t gen = ++displayGen_;
    auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg, kWakeCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, gen, reason](QDBusPendingCallWatcher* w) {
                const QDBusPendingReply<unsigned int> reply = *w;
                w->deleteLater();
                if (gen != displayGen_) {
                    if (reply.isValid()) { uninhibitScreenSaverAsync(reply.value()); }
                    return;
                }
                displayInFlight_ = false;
                if (!reply.isValid()) {
                    qCDebug(lcDishWake) << "ScreenSaver.Inhibit failed:" << reply.error().message();
                    return;
                }
                cookie_ = reply.value();
                qCDebug(lcDishWake)
                    << "ScreenSaver.Inhibit cookie=" << *cookie_ << "reason=" << reason;
            });
}

void FreedesktopWakeInhibitor::releaseDisplay() {
    ++displayGen_;
    displayInFlight_ = false;
    if (!cookie_.has_value()) { return; }
    uninhibitScreenSaverAsync(*cookie_);
    qCDebug(lcDishWake) << "ScreenSaver.UnInhibit cookie=" << *cookie_;
    cookie_.reset();
}

} // namespace dish::source
