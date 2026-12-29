// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Localized copy presenter for OS desktop shell surfaces that remain active
// when QML windows are hidden (XDG Background portal, desktop notifications,
// StatusNotifierItem tray menu, MPRIS2). Keeps all non-QML C++ tr() calls at
// the UI edge inside dish_app_qml (zero tr() in composer/ or source/).

#pragma once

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
};

} // namespace dish::ui
