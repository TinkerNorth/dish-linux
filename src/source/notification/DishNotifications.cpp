// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/notification/DishNotifications.h"

#include <algorithm>
#include <utility>

namespace dish::source {

DishNotifications::DishNotifications(QObject* parent) : QObject(parent) {}

int DishNotifications::defaultDurationForSeverity(models::DishNotification::Severity severity) {
    switch (severity) {
    case models::DishNotification::Severity::Info:
    case models::DishNotification::Severity::Success:
        return models::DishNotification::kDurationShortMs;
    case models::DishNotification::Severity::Warn:
    case models::DishNotification::Severity::Error:
        return models::DishNotification::kDurationLongMs;
    }
    return models::DishNotification::kDurationShortMs;
}

int DishNotifications::post(models::DishNotification notification) {
    // Assigned centrally so callers hand us a literal struct without threading a
    // counter through every emit site.
    const int id = nextId_++;
    notification.id = id;
    if (notification.durationMs == kUseSeverityDefault) {
        notification.durationMs = defaultDurationForSeverity(notification.severity);
    }
    posts_.push(notification);
    emit notificationPosted(notification);
    return id;
}

int DishNotifications::postActionable(models::DishNotification notification,
                                      ActionCallback onAction) {
    const int id = nextId_++;
    notification.id = id;
    if (notification.durationMs == kUseSeverityDefault) {
        notification.durationMs = defaultDurationForSeverity(notification.severity);
    }
    if (notification.actionToken.isEmpty() && !notification.actionLabel.isEmpty()) {
        notification.actionToken = QStringLiteral("toast-action-%1").arg(id);
    }
    if (!notification.actionToken.isEmpty() && onAction) {
        while (static_cast<int>(actions_.size()) >= kChannelCapacity) { actions_.pop_front(); }
        actions_.push_back(RegisteredAction{id, notification.actionToken, std::move(onAction)});
    }
    posts_.push(notification);
    emit notificationPosted(notification);
    return id;
}

int DishNotifications::postError(const QString& message) {
    models::DishNotification n;
    n.severity = models::DishNotification::Severity::Error;
    n.kind = QStringLiteral("error");
    n.message = message;
    n.durationMs = kUseSeverityDefault;
    return post(std::move(n));
}

bool DishNotifications::invokeAction(const QString& actionToken) {
    if (actionToken.isEmpty()) { return false; }
    const auto it = std::find_if(actions_.begin(), actions_.end(),
                                 [&](const RegisteredAction& a) { return a.token == actionToken; });
    if (it == actions_.end()) { return false; }
    const int id = it->id;
    ActionCallback cb = std::move(it->callback);
    actions_.erase(it);
    if (cb) { cb(); }
    emit actionInvoked(id, actionToken);
    return true;
}

void DishNotifications::dropActionForId(int id) {
    actions_.erase(std::remove_if(actions_.begin(), actions_.end(),
                                  [id](const RegisteredAction& a) { return a.id == id; }),
                   actions_.end());
}

void DishNotifications::dismiss(int id) {
    dropActionForId(id);
    dismissals_.push(id);
    emit notificationDismissed(id);
}

} // namespace dish::source
