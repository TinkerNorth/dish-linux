// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A desktop notification, for the one thing the in-window toast host cannot
// carry: the window is gone by the time this has to be read. Uses
// org.freedesktop.portal.Notification on Flatpak and portal-capable desktops,
// falling back to org.freedesktop.Notifications with interactive "Show Dish"
// actions on non-portal setups.

#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>

namespace dish::source {

// Pure routing decision: prefer the XDG Notification portal inside Flatpak or
// whenever org.freedesktop.portal.Desktop is on the session bus.
inline bool shouldUseNotificationPortal(bool runningInFlatpak, bool portalPresent) noexcept {
    return runningInFlatpak || portalPresent;
}

class DesktopNotifier : public QObject {
    Q_OBJECT
  public:
    explicit DesktopNotifier(QObject* parent = nullptr) : QObject(parent) {}
    ~DesktopNotifier() override = default;

    virtual void notify(const QString& summary, const QString& body) = 0;

  signals:
    void showWindowRequested(const QString& activationToken = QString());
};

class FreedesktopNotifier : public DesktopNotifier {
    Q_OBJECT
  public:
    explicit FreedesktopNotifier(QObject* parent = nullptr);

    void notify(const QString& summary, const QString& body) override;

  private slots:
    void onPortalActionInvoked(const QString& id, const QString& action,
                               const QVariantList& parameter);
    void onFreedesktopActionInvoked(uint id, const QString& actionKey);
    void onFreedesktopActivationToken(uint id, const QString& token);
    void onFreedesktopNotificationClosed(uint id, uint reason);

  private:
    void ensureSubscribed();
    void notifyViaPortal(const QString& summary, const QString& body);
    void notifyViaFreedesktop(const QString& summary, const QString& body);

    bool subscribed_ = false;
    QString lastPortalNotificationId_;
    QSet<uint> activeFreedesktopIds_;
    QHash<uint, QString> pendingFreedesktopTokens_;
};

} // namespace dish::source
