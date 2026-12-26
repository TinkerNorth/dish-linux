// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/ViewerIdentity.h"

#include "core/Bits.h"

#include <sodium.h>

#include <algorithm>

namespace dish::screen {

namespace {

std::string toLowerHex(const std::uint8_t* data, std::size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2U);
    for (std::size_t i = 0; i < len; ++i) {
        out[i * 2U] = kHex[bits::highNibble(data[i])];
        out[(i * 2U) + 1U] = kHex[bits::lowNibble(data[i])];
    }
    return out;
}

} // namespace

ViewerIdentity::ViewerIdentity() noexcept {
    randombytes_buf(salt_.data(), salt_.size());
    tag_ = viewerTagOf(salt_);
}

ViewerIdentity::ViewerIdentity(const ViewerSalt& salt) noexcept
    : salt_(salt), tag_(viewerTagOf(salt_)) {}

std::string ViewerIdentity::saltHex() const { return toLowerHex(salt_.data(), salt_.size()); }

std::string ViewerIdentity::tagHex() const { return toLowerHex(tag_.data(), tag_.size()); }

bool ViewerIdentity::deriveOnce(const PairingKey& pairingKey, const StreamSalt& streamSalt,
                                const ViewerTag& expectedTag, std::uint32_t streamId,
                                StreamKeys& out) {
    if (sodium_memcmp(expectedTag.data(), tag_.data(), tag_.size()) != 0) { return false; }
    if (!used_.insert(streamId).second) { return false; }
    out.up = deriveMediaKey(pairingKey, streamSalt, salt_, Direction::ClientToHost, streamId);
    out.down = deriveMediaKey(pairingKey, streamSalt, salt_, Direction::HostToClient, streamId);
    return true;
}

} // namespace dish::screen
