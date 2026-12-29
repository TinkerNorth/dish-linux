// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns D-Bus Settings portal subscription and kdeglobals disk fallback so
// src/qml/chrome/ bridges carry zero QDBusConnection/QSettings IO.

#pragma once

#include <QObject>
#include <QString>
#include <QVariant>

#include <optional>

class QDBusVariant;

namespace dish::source::system {

class DesktopPortalWatcher : public QObject {
    Q_OBJECT

  public:
    explicit DesktopPortalWatcher(bool portalAvailable, QObject* parent = nullptr);
    ~DesktopPortalWatcher() override = default;

    DesktopPortalWatcher(const DesktopPortalWatcher&) = delete;
    DesktopPortalWatcher& operator=(const DesktopPortalWatcher&) = delete;

    bool subscribed() const noexcept { return subscribed_; }

  Q_SIGNALS:
    void settingChanged(const QString& ns, const QString& key, const QVariant& value);

  private Q_SLOTS:
    void onPortalSettingChanged(const QString& ns, const QString& key, const QDBusVariant& value);

  private:
    bool subscribed_ = false;
};

// Reads KDE/AnimationDurationFactor from disk kdeglobals (returns nullopt if absent/non-numeric).
std::optional<double> readKdeDiskAnimationDurationFactor();

} // namespace dish::source::system
