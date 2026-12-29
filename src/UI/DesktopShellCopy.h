// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Localized copy presenter for OS desktop shell surfaces and domain copy keys
// (XDG Background portal, desktop notifications, StatusNotifierItem tray menu,
// MPRIS2, Steam shortcut installer, and network/model status copy). Keeps ALL
// non-QML C++ tr() calls strictly at the UI edge inside dish_app_qml.

#pragma once

#include "Util/LocalizedCopy.h"
#include "core/reducer/TrayPresentation.h"

#include <QObject>
#include <QString>

#include <utility>

namespace dish::ui {

class DesktopShellCopy : public QObject {
    Q_OBJECT
  public:
    explicit DesktopShellCopy(QObject* parent = nullptr) : QObject(parent) {}

    [[nodiscard]] static QString backgroundAutostartReason();
    [[nodiscard]] static QString backgroundPortalStatus(const reducer::TrayPresentation& p);
    [[nodiscard]] static std::pair<QString, QString> backgroundStillRunningNotice();
    [[nodiscard]] static QString resolveCopy(util::CopyKey key, const QString& arg1,
                                             const QString& arg2, int count);

  private:
    [[nodiscard]] static QString resolveDesktopAndTray(util::CopyKey key, const QString& arg1,
                                                       int count);
    [[nodiscard]] static QString resolveAppAndSteam(util::CopyKey key, const QString& arg1);
    [[nodiscard]] static QString resolveNetwork(util::CopyKey key, const QString& arg1);
};

} // namespace dish::ui
