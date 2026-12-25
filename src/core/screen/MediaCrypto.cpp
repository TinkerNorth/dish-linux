// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/MediaCrypto.h"

#include "core/Bits.h"

#include <algorithm>
#include <cstring>

namespace dish::screen {

namespace {

constexpr char kMediaInfo[] = "satellite-media-v1";
constexpr std::size_t kMediaInfoBytes = sizeof(kMediaInfo) - 1;
constexpr char kViewerTagInfo[] = "satellite-viewer-tag";
constexpr std::size_t kViewerTagInfoBytes = sizeof(kViewerTagInfo) - 1;
constexpr std::size_t kNonceBytes = 12;
constexpr std::size_t kNonceZeroBytes = 4;
constexpr std::size_t kStreamIdBytes = 4;

static_assert(crypto_aead_chacha20poly1305_ietf_NPUBBYTES == kNonceBytes);
static_assert(crypto_aead_aes256gcm_NPUBBYTES == kNonceBytes);
static_assert(crypto_aead_chacha20poly1305_ietf_ABYTES == kMediaTagBytes);
static_assert(crypto_aead_aes256gcm_ABYTES == kMediaTagBytes);

using Nonce = std::array<std::uint8_t, kNonceBytes>;

Nonce nonceOf(std::uint64_t packetNumber) noexcept {
    Nonce nonce{};
    bits::storeBe64(nonce.data() + kNonceZeroBytes, packetNumber);
    return nonce;
}

void hmacSha256(const std::uint8_t* key, std::size_t keyLen, const std::uint8_t* msg,
                std::size_t msgLen, std::uint8_t out[crypto_auth_hmacsha256_BYTES]) noexcept {
    crypto_auth_hmacsha256_state st;
    crypto_auth_hmacsha256_init(&st, key, keyLen);
    crypto_auth_hmacsha256_update(&st, msg, msgLen);
    crypto_auth_hmacsha256_final(&st, out);
    sodium_memzero(&st, sizeof(st));
}

} // namespace

bool hasHardwareAes() noexcept { return crypto_aead_aes256gcm_is_available() != 0; }

MediaKey deriveMediaKey(const PairingKey& pairingKey, const StreamSalt& streamSalt,
                        const ViewerSalt& viewerSalt, Direction direction,
                        std::uint32_t streamId) noexcept {
    // RFC 5869 HKDF-SHA256 over libsodium's HMAC-SHA256 so builds work on
    // libsodium 1.0.18 (Ubuntu 24.04 / Debian 12) as well as 1.0.19+.
    static_assert(crypto_auth_hmacsha256_BYTES == kMediaKeyBytes);

    Secret<kStreamSaltBytes + kViewerSaltBytes> salt;
    std::copy(streamSalt.begin(), streamSalt.end(), salt.data());
    std::copy_n(viewerSalt.data(), viewerSalt.size(), salt.data() + kStreamSaltBytes);

    Secret<crypto_auth_hmacsha256_BYTES> prk;
    hmacSha256(salt.data(), salt.size(), pairingKey.data(), pairingKey.size(), prk.data());

    std::array<std::uint8_t, kMediaInfoBytes + 1 + kStreamIdBytes + 1> expandInput{};
    std::memcpy(expandInput.data(), kMediaInfo, kMediaInfoBytes);
    expandInput[kMediaInfoBytes] = static_cast<std::uint8_t>(direction);
    bits::storeBe32(expandInput.data() + kMediaInfoBytes + 1, streamId);
    expandInput[kMediaInfoBytes + 1 + kStreamIdBytes] = 0x01U;

    MediaKey key;
    hmacSha256(prk.data(), prk.size(), expandInput.data(), expandInput.size(), key.data());
    return key;
}

ViewerTag viewerTagOf(const ViewerSalt& salt) noexcept {
    Secret<kViewerTagInfoBytes + kViewerSaltBytes> named;
    std::memcpy(named.data(), kViewerTagInfo, kViewerTagInfoBytes);
    std::copy_n(salt.data(), salt.size(), named.data() + kViewerTagInfoBytes);
    std::array<std::uint8_t, crypto_hash_sha256_BYTES> digest{};
    crypto_hash_sha256(digest.data(), named.data(), named.size());
    ViewerTag tag{};
    std::copy_n(digest.begin(), tag.size(), tag.begin());
    return tag;
}

MediaSeal::~MediaSeal() { sodium_memzero(&aes_, sizeof(aes_)); }

bool MediaSeal::arm(MediaCipher cipher, const MediaKey& key, std::uint32_t streamId) noexcept {
    if (cipher == MediaCipher::Aes256Gcm) {
        if (!hasHardwareAes()) { return false; }
        if (crypto_aead_aes256gcm_beforenm(&aes_, key.data()) != 0) { return false; }
    }
    cipher_ = cipher;
    key_ = key;
    streamId_ = streamId;
    return true;
}

std::size_t MediaSeal::seal(std::uint64_t packetNumber, const std::uint8_t* inner,
                            std::size_t innerLen, std::uint8_t* out) const noexcept {
    bits::storeBe32(out, streamId_);
    bits::storeBe64(out + kStreamIdBytes, packetNumber);
    const Nonce nonce = nonceOf(packetNumber);
    std::uint8_t* sealed = out + kMediaClearHeaderBytes;
    if (cipher_ == MediaCipher::Aes256Gcm) {
        crypto_aead_aes256gcm_encrypt_afternm(sealed, nullptr, inner, innerLen, out,
                                              kMediaClearHeaderBytes, nullptr, nonce.data(), &aes_);
    } else {
        crypto_aead_chacha20poly1305_ietf_encrypt(sealed, nullptr, inner, innerLen, out,
                                                  kMediaClearHeaderBytes, nullptr, nonce.data(),
                                                  key_.data());
    }
    return kMediaClearHeaderBytes + innerLen + kMediaTagBytes;
}

bool MediaSeal::readHeader(const std::uint8_t* datagram, std::size_t len,
                           std::uint64_t& packetNumber) const noexcept {
    if (len < kMediaMinDatagramBytes || len > kMediaDatagramMaxBytes) { return false; }
    if (bits::loadBe32(datagram) != streamId_) { return false; }
    packetNumber = bits::loadBe64(datagram + kStreamIdBytes);
    return true;
}

bool MediaSeal::open(std::uint8_t* datagram, std::size_t len, const std::uint8_t*& inner,
                     std::size_t& innerLen) const noexcept {
    std::uint64_t packetNumber = 0;
    if (!readHeader(datagram, len, packetNumber)) { return false; }
    const Nonce nonce = nonceOf(packetNumber);
    std::uint8_t* sealed = datagram + kMediaClearHeaderBytes;
    const std::size_t sealedLen = len - kMediaClearHeaderBytes;
    const int verdict =
        cipher_ == MediaCipher::Aes256Gcm
            ? crypto_aead_aes256gcm_decrypt_afternm(sealed, nullptr, nullptr, sealed, sealedLen,
                                                    datagram, kMediaClearHeaderBytes, nonce.data(),
                                                    &aes_)
            : crypto_aead_chacha20poly1305_ietf_decrypt(sealed, nullptr, nullptr, sealed, sealedLen,
                                                        datagram, kMediaClearHeaderBytes,
                                                        nonce.data(), key_.data());
    if (verdict != 0) { return false; }
    inner = sealed;
    innerLen = sealedLen - kMediaTagBytes;
    return true;
}

} // namespace dish::screen
