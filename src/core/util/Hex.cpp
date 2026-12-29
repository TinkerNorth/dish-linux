// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Hex.h"

#include <sodium.h>

namespace dish::util {

std::string toHex(const std::uint8_t* data, std::size_t size) {
    if (size == 0U || data == nullptr) { return {}; }
    std::string out((size * 2U) + 1U, '\0');
    sodium_bin2hex(out.data(), out.size(), data, size);
    out.pop_back();
    return out;
}

std::string toHex(const std::vector<std::uint8_t>& bytes) {
    return toHex(bytes.data(), bytes.size());
}

std::optional<std::vector<std::uint8_t>> fromHex(std::string_view hex) {
    if ((hex.size() % 2U) != 0U) { return std::nullopt; }
    if (hex.empty()) { return std::vector<std::uint8_t>{}; }
    std::vector<std::uint8_t> out(hex.size() / 2U);
    std::size_t binLen = 0U;
    const char* hexEnd = nullptr;
    if (sodium_hex2bin(out.data(), out.size(), hex.data(), hex.size(), nullptr, &binLen, &hexEnd) !=
            0 ||
        hexEnd != hex.data() + hex.size() || binLen != out.size()) {
        return std::nullopt;
    }
    return out;
}

} // namespace dish::util
