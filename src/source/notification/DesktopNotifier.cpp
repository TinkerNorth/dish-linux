// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/notification/DesktopNotifier.h"

#include "Util/LocalizedCopy.h"
#include "Util/Sandbox.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QList>
#include <QLoggingCategory>
#include <QStringList>
#include <QVariantMap>

#include <mutex>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishNotify, "dish.notify")

constexpr auto kPortalService = "org.freedesktop.portal.Desktop";
constexpr auto kPortalPath = "/org/freedesktop/portal/desktop";
constexpr auto kPortalNotifyInterface = "org.freedesktop.portal.Notification";
constexpr auto kFdoService = "org.freedesktop.Notifications";
constexpr auto kFdoPath = "/org/freedesktop/Notifications";
constexpr auto kFdoInterface = "org.freedesktop.Notifications";
constexpr auto kPortalNotificationId = "dish-running-in-background";
constexpr auto kShowAction = "show";
constexpr auto kDefaultAction = "default";
constexpr int kNotificationTimeoutMs = 6000;
constexpr int kCallTimeoutMs = 3000;

void registerPortalButtonMetaType() {
    static std::once_flag once;
    std::call_once(once, [] { qDBusRegisterMetaType<QList<QVariantMap>>(); });
}

bool portalPresentOnBus(const QDBusConnection& bus) {
    if (!bus.isConnected()) { return false; }
    QDBusConnectionInterface* iface = bus.interface();
    if (iface == nullptr) { return false; }
    return iface->isServiceRegistered(QLatin1String(kPortalService)).value();
}

QString extractTokenFromPortalParams(const QVariantList& parameter) {
    for (const QVariant& item : parameter) {
        if (item.canConvert<QVariantMap>()) {
            const QVariantMap map = item.toMap();
            const QString token = map.value(QStringLiteral("activation-token")).toString();
            if (!token.isEmpty()) { return token; }
        }
    }
    return {};
}

} // namespace

FreedesktopNotifier::FreedesktopNotifier(QObject* parent) : DesktopNotifier(parent) {
    registerPortalButtonMetaType();
}

void FreedesktopNotifier::ensureSubscribed() {
    if (subscribed_) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }
    subscribed_ = true;

    bus.connect(QLatin1String(kPortalService), QLatin1String(kPortalPath),
                QLatin1String(kPortalNotifyInterface), QStringLiteral("ActionInvoked"), this,
                SLOT(onPortalActionInvoked(QString, QString, QVariantList)));

    if (!util::runningInFlatpak()) {
        bus.connect(QLatin1String(kFdoService), QLatin1String(kFdoPath),
                    QLatin1String(kFdoInterface), QStringLiteral("ActionInvoked"), this,
                    SLOT(onFreedesktopActionInvoked(uint, QString)));
        bus.connect(QLatin1String(kFdoService), QLatin1String(kFdoPath),
                    QLatin1String(kFdoInterface), QStringLiteral("ActivationToken"), this,
                    SLOT(onFreedesktopActivationToken(uint, QString)));
        bus.connect(QLatin1String(kFdoService), QLatin1String(kFdoPath),
                    QLatin1String(kFdoInterface), QStringLiteral("NotificationClosed"), this,
                    SLOT(onFreedesktopNotificationClosed(uint, uint)));
    }
}

void FreedesktopNotifier::notify(const QString& summary, const QString& body) {
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        qCDebug(lcDishNotify) << "no session bus; notification dropped";
        return;
    }
    ensureSubscribed();

    if (shouldUseNotificationPortal(util::runningInFlatpak(), portalPresentOnBus(bus))) {
        notifyViaPortal(summary, body);
        return;
    }
    notifyViaFreedesktop(summary, body);
}

void FreedesktopNotifier::notifyViaPortal(const QString& summary, const QString& body) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }

    lastPortalNotificationId_ = QLatin1String(kPortalNotificationId);

    QVariantMap button;
    button.insert(QStringLiteral("label"), util::localizedCopy(util::CopyKey::ShowDish));
    button.insert(QStringLiteral("action"), QLatin1String(kShowAction));
    const QList<QVariantMap> buttons{button};

    QVariantMap payload;
    payload.insert(QStringLiteral("title"), summary);
    payload.insert(QStringLiteral("body"), body);
    payload.insert(QStringLiteral("default-action"), QLatin1String(kShowAction));
    payload.insert(QStringLiteral("buttons"), QVariant::fromValue(buttons));

    QDBusMessage call = QDBusMessage::createMethodCall(
        QLatin1String(kPortalService), QLatin1String(kPortalPath),
        QLatin1String(kPortalNotifyInterface), QStringLiteral("AddNotification"));
    call << lastPortalNotificationId_ << payload;

    auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call, kCallTimeoutMs), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this,
            [this, summary, body](QDBusPendingCallWatcher* watcher) {
                const QDBusPendingReply<> reply = *watcher;
                if (reply.isError()) {
                    qCDebug(lcDishNotify)
                        << "portal AddNotification failed:" << reply.error().message();
                    if (!util::runningInFlatpak()) { notifyViaFreedesktop(summary, body); }
                }
                watcher->deleteLater();
            });
}

void FreedesktopNotifier::notifyViaFreedesktop(const QString& summary, const QString& body) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }

    QDBusMessage call =
        QDBusMessage::createMethodCall(QLatin1String(kFdoService), QLatin1String(kFdoPath),
                                       QLatin1String(kFdoInterface), QStringLiteral("Notify"));
    const QString showLabel = util::localizedCopy(util::CopyKey::ShowDish);
    const QStringList actions{QLatin1String(kDefaultAction), showLabel, QLatin1String(kShowAction),
                              showLabel};
    QVariantMap hints;
    hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("com.tinkernorth.Dish"));
    call << QStringLiteral("Dish") << 0U << QStringLiteral("com.tinkernorth.Dish") << summary
         << body << actions << hints << kNotificationTimeoutMs;

    auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call, kCallTimeoutMs), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher* watcher) {
                const QDBusPendingReply<uint> reply = *watcher;
                if (!reply.isError()) {
                    const uint id = reply.value();
                    if (id != 0U) { activeFreedesktopIds_.insert(id); }
                } else {
                    qCDebug(lcDishNotify) << "notification send failed:" << reply.error().message();
                }
                watcher->deleteLater();
            });
}

void FreedesktopNotifier::onPortalActionInvoked(const QString& id, const QString& action,
                                                const QVariantList& parameter) {
    if (id != lastPortalNotificationId_) { return; }
    if (action != QLatin1String(kShowAction) && action != QLatin1String(kDefaultAction)) { return; }
    emit showWindowRequested(extractTokenFromPortalParams(parameter));
}

void FreedesktopNotifier::onFreedesktopActivationToken(uint id, const QString& token) {
    if (!activeFreedesktopIds_.contains(id)) { return; }
    pendingFreedesktopTokens_.insert(id, token);
}

void FreedesktopNotifier::onFreedesktopActionInvoked(uint id, const QString& actionKey) {
    if (!activeFreedesktopIds_.contains(id)) { return; }
    if (actionKey != QLatin1String(kDefaultAction) && actionKey != QLatin1String(kShowAction)) {
        return;
    }
    const QString token = pendingFreedesktopTokens_.take(id);
    activeFreedesktopIds_.remove(id);
    emit showWindowRequested(token);
}

void FreedesktopNotifier::onFreedesktopNotificationClosed(uint id, uint /*reason*/) {
    activeFreedesktopIds_.remove(id);
    pendingFreedesktopTokens_.remove(id);
}

} // namespace dish::source
