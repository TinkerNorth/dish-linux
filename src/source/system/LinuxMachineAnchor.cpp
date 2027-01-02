// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/LinuxMachineAnchor.h"

#include "core/reducer/InstallIdentity.h"

#include <QByteArray>
#include <QFile>

#include <utility>

namespace dish::source::system {

namespace {

constexpr qint64 kMaxMachineIdBytes = 256;

std::optional<std::string> readNormalizedFrom(const QString& path) {
    if (path.isEmpty()) { return std::nullopt; }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { return std::nullopt; }
    const QByteArray raw = file.read(kMaxMachineIdBytes + 1);
    if (raw.isEmpty() || raw.size() > kMaxMachineIdBytes) { return std::nullopt; }
    return reducer::normalizeMachineId(
        std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())));
}

} // namespace

LinuxMachineAnchor::LinuxMachineAnchor(QString primaryPath, QString fallbackPath)
    : primaryPath_(std::move(primaryPath)), fallbackPath_(std::move(fallbackPath)) {}

std::optional<std::string> LinuxMachineAnchor::readMachineId() const {
    if (auto primary = readNormalizedFrom(primaryPath_)) { return primary; }
    return readNormalizedFrom(fallbackPath_);
}

} // namespace dish::source::system
