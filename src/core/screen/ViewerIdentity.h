// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Per-viewer in-memory random 16-byte salt and one-time stream key derivation
// guard (prevents accidental stream-id reuse across a viewer's lifetime).

#pragma once

#include "core/screen/MediaCrypto.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace dish::screen {

class ViewerIdentity {
  public:
    static constexpr std::size_t kMaxStreams = 256;

    // Generates a fresh 16-byte random viewer salt via libsodium.
    ViewerIdentity() noexcept;

    // Deterministic salt constructor for tests.
    explicit ViewerIdentity(const ViewerSalt& salt) noexcept;

    const ViewerSalt& salt() const noexcept { return salt_; }
    const ViewerTag& tag() const noexcept { return tag_; }

    std::string saltHex() const;
    std::string tagHex() const;

    // Derives both direction keys for `streamId` at most once per identity.
    // Returns false if `streamId` was already derived or the table is full.
    bool deriveOnce(const PairingKey& pairingKey, const StreamSalt& streamSalt,
                    std::uint32_t streamId, StreamKeys& out) noexcept;

  private:
    ViewerSalt salt_;
    ViewerTag tag_{};
    std::array<std::uint32_t, kMaxStreams> used_{};
    std::size_t usedCount_ = 0;
};

} // namespace dish::screen
