// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// InstallIdentity — the single owner of this Linux installation's device-bound
// identity (`deviceId` and `install_machine_anchor`, enforced by ARCH-12).
//
// Settles once at startup before WifiConnectionManager or MoonlightManager read
// any identifier or pairing secret:
//   1. FirstRun            — mints fresh deviceId + stores machine-bound anchor.
//   2. Keep                — anchor matches; preserves deviceId + all secrets.
//   3. Adopt               — pre-anchor Linux install upgrading in place (or
//                            pairings created during an unavailable-anchor boot);
//                            preserves deviceId + all secrets and writes the
//                            machine-bound anchor once.
//   4. Renew               — valid 64-hex anchor mismatches this machine (or
//                            anchor present without deviceId); mints fresh
//                            deviceId, clears device-bound Satellite & Moonlight
//                            secrets, keeps remembered host metadata (so
//                            Satellites reconcile into Found, never auto-dialing),
//                            and updates anchor once all clears + sync succeed.
//                            On any clear/sync failure enters Standing::Mixed
//                            (blocking copied secrets and new pairings until the
//                            next start completes cleanly).
//   5. PreserveUnavailable — transient unreadable machine-id, QSettings error,
//                            SecretService error, or corrupt non-64-hex anchor;
//                            never wipes pairings or mutates QSettings (X-15).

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
    // A cloned install could not finish clearing prior secrets or persisting
    // the renewed anchor; copied secrets and new pairings are blocked for this
    // run and retried on the next launch.
    Mixed = 1,
};

struct InstallSettleResult {
    reducer::InstallIdentityVerdict verdict = reducer::InstallIdentityVerdict::PreserveUnavailable;
    InstallStanding standing = InstallStanding::Own;
    bool renewed = false;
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
    [[nodiscard]] bool isMixedStanding() const noexcept {
        return result_.standing == InstallStanding::Mixed;
    }
    [[nodiscard]] bool renewed() const noexcept { return result_.renewed; }
    [[nodiscard]] bool isDeferringPersistence() const noexcept { return deferPersistence_; }
    [[nodiscard]] bool settled() const noexcept { return settled_; }

    // Returns `backing` when standing is Own, or a MixedStandingSecretStore
    // wrapper that blocks reading copied keyring keys and refuses new writes
    // when Mixed.
    static std::shared_ptr<SecretStorePort>
    effectiveSecretStore(InstallStanding standing, std::shared_ptr<SecretStorePort> backing);

  private:
    static QString generateDeviceId(const QString& avoidExisting = {});

    std::shared_ptr<QSettings> settings_;
    std::shared_ptr<SecretStorePort> secrets_;
    std::shared_ptr<IMachineAnchorPort> machineAnchor_;
    bool settled_ = false;
    bool deferPersistence_ = false;
    InstallSettleResult result_{};
};

} // namespace dish::repository
