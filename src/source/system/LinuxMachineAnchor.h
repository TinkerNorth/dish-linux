// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// LinuxMachineAnchor — production IMachineAnchorPort reading /etc/machine-id
// with /var/lib/dbus/machine-id fallback. Constructed only in
// AppModel::Surroundings::ofThisPc() (enforced by ARCH-12).

#pragma once

#include "repository/MachineAnchorPort.h"

#include <QString>

#include <optional>
#include <string>

namespace dish::source::system {

class LinuxMachineAnchor final : public repository::IMachineAnchorPort {
  public:
    static inline constexpr const char* kPrimaryMachineIdPath = "/etc/machine-id";
    static inline constexpr const char* kFallbackMachineIdPath = "/var/lib/dbus/machine-id";

    explicit LinuxMachineAnchor(QString primaryPath = QString::fromLatin1(kPrimaryMachineIdPath),
                                QString fallbackPath = QString::fromLatin1(kFallbackMachineIdPath));

    [[nodiscard]] std::optional<std::string> readMachineId() const override;

  private:
    QString primaryPath_;
    QString fallbackPath_;
};

} // namespace dish::source::system
