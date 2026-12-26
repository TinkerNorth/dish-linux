// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Protocol 6 media lane key derivation (HKDF-SHA256), viewer tag (SHA-256), and
// per-direction AEAD seal/open (AES-256-GCM hardware-accelerated or
// ChaCha20-Poly1305-IETF).

#pragma once

#include "core/screen/ScreenWire.h"
#include "core/screen/Secret.h"

#include <sodium.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

inline constexpr std::size_t kPairingKeyBytes = 32;
inline constexpr std::size_t kMediaKeyBytes = 32;
inline constexpr std::size_t kStreamSaltBytes = 16;
inline constexpr std::size_t kViewerSaltBytes = 16;
inline constexpr std::size_t kViewerTagBytes = 8;

using PairingKey = std::array<std::uint8_t, kPairingKeyBytes>;
using StreamSalt = std::array<std::uint8_t, kStreamSaltBytes>;
using ViewerSalt = Secret<kViewerSaltBytes>;
using ViewerTag = std::array<std::uint8_t, kViewerTagBytes>;
using MediaKey = Secret<kMediaKeyBytes>;

enum class Direction : std::uint8_t {
    ClientToHost = 0x00,
    HostToClient = 0x01,
};

struct StreamKeys {
    MediaKey up;   // ClientToHost
    MediaKey down; // HostToClient
};

bool hasHardwareAes() noexcept;

MediaKey deriveMediaKey(const PairingKey& pairingKey, const StreamSalt& streamSalt,
                        const ViewerSalt& viewerSalt, Direction direction,
                        std::uint32_t streamId) noexcept;

ViewerTag viewerTagOf(const ViewerSalt& salt) noexcept;

class MediaSeal {
  public:
    MediaSeal() noexcept = default;
    ~MediaSeal();

    MediaSeal(const MediaSeal&) = delete;
    MediaSeal& operator=(const MediaSeal&) = delete;

    bool arm(MediaCipher cipher, const MediaKey& key, std::uint32_t streamId) noexcept;

    // Seals `inner[0..innerLen)` into `out` (needs kMediaOverheadBytes + innerLen).
    // Returns total datagram bytes written.
    std::size_t seal(std::uint64_t packetNumber, const std::uint8_t* inner, std::size_t innerLen,
                     std::uint8_t* out) const noexcept;

    // Checks datagram bounds and matching streamId; extracts packetNumber.
    bool readHeader(const std::uint8_t* datagram, std::size_t len,
                    std::uint64_t& packetNumber) const noexcept;

    // Verifies and decrypts in place. On success, `inner` points inside `datagram`.
    bool open(std::uint8_t* datagram, std::size_t len, const std::uint8_t*& inner,
              std::size_t& innerLen) const noexcept;

  private:
    MediaCipher cipher_ = MediaCipher::ChaCha20Poly1305;
    MediaKey key_;
    alignas(16) crypto_aead_aes256gcm_state aes_{};
    std::uint32_t streamId_ = 0U;
};

} // namespace dish::screen
