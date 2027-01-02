// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Narrow repository-layer port supplying this Linux machine's raw anchor input
// (e.g., /etc/machine-id in production via source/system/LinuxMachineAnchor).
// Injected through AppModel::Surroundings so hermetic tests always supply a
// fake anchor and never touch the developer's or CI host's /etc/machine-id.

#pragma once

#include <optional>
#include <string>
#include <utility>

namespace dish::repository {

class IMachineAnchorPort {
  public:
    virtual ~IMachineAnchorPort() = default;

    // Returns the raw machine identifier string, or std::nullopt when
    // unavailable or unreadable.
    [[nodiscard]] virtual std::optional<std::string> readMachineId() const = 0;
};

// Deterministic in-memory implementation for hermetic tests.
class StaticMachineAnchor final : public IMachineAnchorPort {
  public:
    explicit StaticMachineAnchor(std::optional<std::string> machineId)
        : machineId_(std::move(machineId)) {}

    [[nodiscard]] std::optional<std::string> readMachineId() const override { return machineId_; }

  private:
    std::optional<std::string> machineId_;
};

} // namespace dish::repository
