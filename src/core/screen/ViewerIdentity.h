// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Per-viewer in-memory random 16-byte salt and one-time stream key derivation
// guard (prevents accidental stream-id reuse across a viewer's lifetime).

#pragma once

#include "core/screen/MediaCrypto.h"

#include <cstdint>
#include <string>
#include <unordered_set>

namespace dish::screen {

class ViewerIdentity {
  public:
    // Generates a fresh 16-byte random viewer salt via libsodium.
    ViewerIdentity() noexcept;

    // Deterministic salt constructor for tests.
    explicit ViewerIdentity(const ViewerSalt& salt) noexcept;

    const ViewerSalt& salt() const noexcept { return salt_; }
    const ViewerTag& tag() const noexcept { return tag_; }

    std::string saltHex() const;
    std::string tagHex() const;

    // Verifies `expectedTag` matches this viewer's tag and derives both
    // direction keys for `streamId` at most once per identity. Returns false
    // if `expectedTag` does not match or `streamId` was already derived.
    bool deriveOnce(const PairingKey& pairingKey, const StreamSalt& streamSalt,
                    const ViewerTag& expectedTag, std::uint32_t streamId, StreamKeys& out);

  private:
    ViewerSalt salt_;
    ViewerTag tag_{};
    std::unordered_set<std::uint32_t> used_;
};

} // namespace dish::screen
