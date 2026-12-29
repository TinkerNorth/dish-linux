// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/BackgroundPortal.h"

#include "Util/Sandbox.h"
#include "core/reducer/BackgroundMode.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QStringList>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishBgPortal, "dish.background.portal")

constexpr auto kPortalService = "org.freedesktop.portal.Desktop";
constexpr auto kPortalPath = "/org/freedesktop/portal/desktop";
constexpr auto kBackgroundInterface = "org.freedesktop.portal.Background";
constexpr auto kRequestInterface = "org.freedesktop.portal.Request";
constexpr int kPortalCallTimeoutMs = 5000;

QString resolvedAppImagePath(const QString& overridePath) {
    if (!overridePath.isNull()) { return overridePath.trimmed(); }
    return qEnvironmentVariable("APPIMAGE").trimmed();
}

QString escapeDesktopExecArg(const QString& arg) {
    bool needsQuotes = arg.isEmpty();
    QString out;
    out.reserve(arg.size() + 4);
    for (const QChar c : arg) {
        if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\n') ||
            c == QLatin1Char('"') || c == QLatin1Char('\\') || c == QLatin1Char('$') ||
            c == QLatin1Char('`') || c == QLatin1Char('\'') || c == QLatin1Char(';')) {
            needsQuotes = true;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\\') || c == QLatin1Char('$') ||
            c == QLatin1Char('`')) {
            out.append(QLatin1Char('\\'));
        }
        out.append(c);
    }
    return needsQuotes ? (QLatin1Char('"') + out + QLatin1Char('"')) : out;
}

QString defaultAutostartPath() {
    return BackgroundPortal::autostartDesktopPath(qEnvironmentVariable("XDG_CONFIG_HOME"),
                                                  QDir::homePath());
}

} // namespace

BackgroundPortal::BackgroundPortal(QObject* parent) : QObject(parent) {}

BackgroundPortal::~BackgroundPortal() { disconnectPendingRequest(); }

QString BackgroundPortal::autostartDesktopPath(const QString& xdgConfigHome,
                                               const QString& homeDir) {
    const QString trimmedConfig = xdgConfigHome.trimmed();
    const QString trimmedHome = homeDir.trimmed();
    if (trimmedConfig.isEmpty() && trimmedHome.isEmpty()) { return {}; }
    const QString configBase = trimmedConfig.isEmpty()
                                   ? QDir(trimmedHome).filePath(QStringLiteral(".config"))
                                   : trimmedConfig;
    return QDir(configBase).filePath(QStringLiteral("autostart/com.tinkernorth.Dish.desktop"));
}

QStringList BackgroundPortal::autostartCommandLine(const QString& appImagePath) {
    const QString appImage = resolvedAppImagePath(appImagePath);
    if (!appImage.isEmpty()) { return QStringList{appImage, QStringLiteral("--background")}; }
    return QStringList{QStringLiteral("dish"), QStringLiteral("--background")};
}

QString BackgroundPortal::autostartDesktopContents(const QString& appImagePath) {
    const QString appImage = resolvedAppImagePath(appImagePath);
    const QString execBin =
        appImage.isEmpty() ? QStringLiteral("dish") : escapeDesktopExecArg(appImage);
    return QStringLiteral("[Desktop Entry]\n"
                          "Type=Application\n"
                          "Name=Dish\n"
                          "Comment=Stream a gamepad to a Satellite server over the LAN\n"
                          "Exec=%1 --background\n"
                          "Icon=com.tinkernorth.Dish\n"
                          "Terminal=false\n"
                          "Categories=Game;Utility;\n"
                          "X-GNOME-Autostart-enabled=true\n")
        .arg(execBin);
}

bool BackgroundPortal::applyNativeAutostart(const QString& filePath, bool enabled) {
    if (filePath.isEmpty()) { return false; }
    if (!enabled) {
        if (!QFile::exists(filePath)) { return true; }
        return QFile::remove(filePath);
    }
    const QFileInfo info(filePath);
    QDir dir = info.dir();
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) { return false; }
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) { return false; }
    const QByteArray payload = autostartDesktopContents().toUtf8();
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool BackgroundPortal::nativeAutostartExists(const QString& filePath) {
    return !filePath.isEmpty() && QFileInfo::exists(filePath);
}

void BackgroundPortal::setStatus(const QString& message) {
    const std::string utf8 =
        reducer::truncateUtf8Bytes(message.toStdString(), reducer::kBackgroundStatusMaxUtf8Bytes);
    const QString capped = QString::fromStdString(utf8);
    if (capped == lastStatus_) { return; }
    lastStatus_ = capped;

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }

    QDBusMessage call = QDBusMessage::createMethodCall(
        QLatin1String(kPortalService), QLatin1String(kPortalPath),
        QLatin1String(kBackgroundInterface), QStringLiteral("SetStatus"));
    QVariantMap options;
    options.insert(QStringLiteral("message"), capped);
    call << options;

    auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call, kPortalCallTimeoutMs), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this,
            [](QDBusPendingCallWatcher* watcher) {
                const QDBusPendingReply<> reply = *watcher;
                if (reply.isError()) {
                    qCDebug(lcDishBgPortal) << "SetStatus skipped:" << reply.error().message();
                }
                watcher->deleteLater();
            });
}

void BackgroundPortal::clearStatus() {
    if (lastStatus_.isEmpty()) { return; }
    setStatus(QString());
}

void BackgroundPortal::requestAutostart(bool enabled, const QString& reason) {
    previousAutostart_ = !enabled;
    pendingAutostart_ = enabled;

    QDBusConnection bus = QDBusConnection::sessionBus();
    // DESK-EDGE-24: only sandboxed Flatpak packages use the Background portal
    // for login autostart; AppImage and native .deb/.rpm/Arch packages write
    // ~/.config/autostart/com.tinkernorth.Dish.desktop directly.
    const bool usePortal =
        shouldUseBackgroundPortalForAutostart(util::runningInFlatpak()) && bus.isConnected();
    if (!usePortal) {
        applyNativeFallback(enabled);
        return;
    }

    disconnectPendingRequest();
    ++requestCounter_;
    const QString handleToken = QStringLiteral("dish_bg_%1_%2")
                                    .arg(QCoreApplication::applicationPid())
                                    .arg(requestCounter_);
    QString sender = bus.baseService();
    if (sender.startsWith(QLatin1Char(':'))) { sender.remove(0, 1); }
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    activeRequestPath_ =
        QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, handleToken);

    bus.connect(QLatin1String(kPortalService), activeRequestPath_, QLatin1String(kRequestInterface),
                QStringLiteral("Response"), this, SLOT(onPortalRequestResponse(uint, QVariantMap)));

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), handleToken);
    options.insert(QStringLiteral("reason"), reason);
    options.insert(QStringLiteral("autostart"), enabled);
    options.insert(QStringLiteral("commandline"), autostartCommandLine());
    options.insert(QStringLiteral("dbus-activatable"), false);

    QDBusMessage call = QDBusMessage::createMethodCall(
        QLatin1String(kPortalService), QLatin1String(kPortalPath),
        QLatin1String(kBackgroundInterface), QStringLiteral("RequestBackground"));
    call << QString() << options;

    auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call, kPortalCallTimeoutMs), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this,
            [this, enabled](QDBusPendingCallWatcher* watcher) {
                const QDBusPendingReply<QDBusObjectPath> reply = *watcher;
                if (reply.isError()) {
                    qCDebug(lcDishBgPortal)
                        << "RequestBackground failed:" << reply.error().message();
                    disconnectPendingRequest();
                    if (!util::runningInFlatpak()) {
                        applyNativeFallback(enabled);
                    } else {
                        emit autostartResolved(previousAutostart_);
                    }
                } else {
                    const QString actualPath = reply.value().path();
                    if (!actualPath.isEmpty() && actualPath != activeRequestPath_) {
                        disconnectPendingRequest();
                        activeRequestPath_ = actualPath;
                        QDBusConnection::sessionBus().connect(
                            QLatin1String(kPortalService), activeRequestPath_,
                            QLatin1String(kRequestInterface), QStringLiteral("Response"), this,
                            SLOT(onPortalRequestResponse(uint, QVariantMap)));
                    }
                }
                watcher->deleteLater();
            });
}

void BackgroundPortal::onPortalRequestResponse(uint response, const QVariantMap& results) {
    disconnectPendingRequest();
    if (response == 0u) {
        const bool granted = results.value(QStringLiteral("autostart"), pendingAutostart_).toBool();
        emit autostartResolved(granted);
        return;
    }
    if (!util::runningInFlatpak()) {
        applyNativeFallback(pendingAutostart_);
        return;
    }
    emit autostartResolved(previousAutostart_);
}

void BackgroundPortal::disconnectPendingRequest() {
    if (activeRequestPath_.isEmpty()) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        bus.disconnect(QLatin1String(kPortalService), activeRequestPath_,
                       QLatin1String(kRequestInterface), QStringLiteral("Response"), this,
                       SLOT(onPortalRequestResponse(uint, QVariantMap)));
    }
    activeRequestPath_.clear();
}

void BackgroundPortal::applyNativeFallback(bool enabled) {
    const QString path = defaultAutostartPath();
    const bool ok = applyNativeAutostart(path, enabled);
    if (!ok) {
        qCWarning(lcDishBgPortal) << "failed updating native autostart entry at" << path;
        emit autostartResolved(previousAutostart_);
        return;
    }
    emit autostartResolved(enabled);
}

} // namespace dish::source
