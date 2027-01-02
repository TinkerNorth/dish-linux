// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure repository-layer port for OS keyring storage so repository/ does not
// depend upward on source/system/SecretServiceStore.

#pragma once

#include <QString>

#include <optional>
#include <vector>

namespace dish::repository {

class SecretStorePort {
  public:
    virtual ~SecretStorePort() = default;

    [[nodiscard]] virtual bool available() const = 0;
    [[nodiscard]] virtual std::optional<QString> read(const QString& id) const = 0;
    virtual bool write(const QString& id, const QString& secretHex) = 0;
    virtual bool erase(const QString& id) = 0;
    [[nodiscard]] virtual std::vector<QString> ids() const = 0;
    // Distinguishes a real empty keyring (empty vector) from a transient D-Bus
    // or keyring query error (std::nullopt) so InstallIdentity stays X-15 safe.
    [[nodiscard]] virtual std::optional<std::vector<QString>> tryIds() const { return ids(); }
};

} // namespace dish::repository
