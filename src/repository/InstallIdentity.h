// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// InstallIdentity — the single owner of this Linux installation's device-bound
// identity (`deviceId` and `install_machine_anchor`, enforced by ARCH-12).
//
// Settles once at startup before WifiConnectionManager or MoonlightManager read
// any identifier or pairing secret, covering all four canonical cases:
//   1. FirstRun            — mints fresh deviceId + stores machine-bound anchor.
//   2. Keep                — anchor matches; preserves deviceId + all secrets.
//   3. Renew               — anchor missing/mismatched while roaming identity or
//                            keys exist; mints fresh deviceId, clears device-bound
//                            Satellite & Moonlight secrets, keeps remembered host
//                            metadata (so Satellites reconcile into Found, never
//                            auto-dialing), and updates anchor once keyring clears.
//   4. PreserveUnavailable — transient unreadable machine-id, QSettings error, or
//                            SecretService error; never wipes pairings (X-15 safe).

#pragma once

#include "core/reducer/InstallIdentity.h"
#include "repository/MachineAnchorPort.h"
#include "repository/SecretStorePort.h"

#include <QSettings>
#include <QString>

#include <cstdint>
#include <memory>

namespace dish::repository {

enum class InstallStanding : std::uint8_t {
    // Whatever the stores and keyring hold belongs to this Linux machine.
    Own = 0,
    // A cloned install could not erase all SecretService entries; copied keys
    // are blocked for this run via MixedStandingSecretStore and retried next boot.
    Mixed = 1,
};

struct InstallSettleResult {
    reducer::InstallIdentityVerdict verdict = reducer::InstallIdentityVerdict::PreserveUnavailable;
    InstallStanding standing = InstallStanding::Own;
    QString deviceId;
};

class InstallIdentity final {
  public:
    InstallIdentity(std::shared_ptr<QSettings> settings, std::shared_ptr<SecretStorePort> secrets,
                    std::shared_ptr<IMachineAnchorPort> machineAnchor);

    // Evaluates and settles the install identity. Safe to call once at startup;
    // subsequent calls return the already-settled result.
    InstallSettleResult settle();

    [[nodiscard]] const QString& deviceId() const noexcept { return result_.deviceId; }
    [[nodiscard]] reducer::InstallIdentityVerdict verdict() const noexcept {
        return result_.verdict;
    }
    [[nodiscard]] InstallStanding standing() const noexcept { return result_.standing; }
    [[nodiscard]] bool settled() const noexcept { return settled_; }

    // Returns `backing` when standing is Own, or a MixedStandingSecretStore
    // wrapper that blocks reading pre-existing copied keyring keys when Mixed.
    static std::shared_ptr<SecretStorePort>
    effectiveSecretStore(InstallStanding standing, std::shared_ptr<SecretStorePort> backing);

  private:
    static QString generateDeviceId(const QString& avoidExisting = {});

    std::shared_ptr<QSettings> settings_;
    std::shared_ptr<SecretStorePort> secrets_;
    std::shared_ptr<IMachineAnchorPort> machineAnchor_;
    bool settled_ = false;
    InstallSettleResult result_{};
};

} // namespace dish::repository
