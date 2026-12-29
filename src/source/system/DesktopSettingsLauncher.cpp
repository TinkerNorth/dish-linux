// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/DesktopSettingsLauncher.h"

#include <QProcess>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <array>

namespace dish::source::system {

bool openSystemBluetoothSettings() {
    struct Candidate {
        const char* program;
        const char* arg;
    };
    const bool isKde =
        qEnvironmentVariable("XDG_CURRENT_DESKTOP").toLower().contains(QLatin1String("kde"));
    constexpr std::array<Candidate, 6> kdeOrder{{
        {"kcmshell6", "kcm_bluetooth"},
        {"kcmshell5", "kcm_bluetooth"},
        {"systemsettings", "kcm_bluetooth"},
        {"gnome-control-center", "bluetooth"},
        {"blueman-manager", nullptr},
        {"blueberry", nullptr},
    }};
    constexpr std::array<Candidate, 6> defaultOrder{{
        {"gnome-control-center", "bluetooth"},
        {"kcmshell6", "kcm_bluetooth"},
        {"kcmshell5", "kcm_bluetooth"},
        {"systemsettings", "kcm_bluetooth"},
        {"blueman-manager", nullptr},
        {"blueberry", nullptr},
    }};
    const auto& candidates = isKde ? kdeOrder : defaultOrder;
    for (const Candidate& c : candidates) {
        const QString exe = QStandardPaths::findExecutable(QLatin1String(c.program));
        if (exe.isEmpty()) { continue; }
        const QStringList args =
            c.arg != nullptr ? QStringList{QLatin1String(c.arg)} : QStringList{};
        if (QProcess::startDetached(exe, args)) { return true; }
    }
    return false;
}

} // namespace dish::source::system
