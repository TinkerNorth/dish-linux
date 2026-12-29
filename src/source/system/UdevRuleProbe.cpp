// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/UdevRuleProbe.h"

#include <QFile>
#include <QSysInfo>

namespace dish::source::system {

bool isHidrawUdevRuleInstalled() {
    return QFile::exists(QStringLiteral("/etc/udev/rules.d/70-dish-hidraw.rules")) ||
           QFile::exists(QStringLiteral("/usr/lib/udev/rules.d/70-dish-hidraw.rules")) ||
           QFile::exists(QStringLiteral("/lib/udev/rules.d/70-dish-hidraw.rules"));
}

QString localMachineHostName() {
    const QString host = QSysInfo::machineHostName();
    return host.isEmpty() ? QStringLiteral("Linux") : host;
}

} // namespace dish::source::system
