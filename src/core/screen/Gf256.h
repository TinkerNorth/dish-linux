// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// GF(2^8) arithmetic modulo x^8 + x^4 + x^3 + x^2 + 1 (0x11D), matching
// satellite's Reed-Solomon parity over video shards.

#pragma once

#include "core/Bits.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen::gf256 {

inline constexpr std::size_t kFieldSize = 256;
inline constexpr std::uint32_t kPrimitivePoly = 0x11DU;

constexpr std::uint8_t mul(std::uint8_t a, std::uint8_t b) noexcept {
    std::uint32_t lhs = bits::u32(a);
    std::uint32_t rhs = bits::u32(b);
    std::uint32_t acc = 0U;
    for (unsigned bit = 0U; bit < 8U; ++bit) {
        if ((rhs & 1U) != 0U) { acc ^= lhs; }
        const bool carry = (lhs & 0x80U) != 0U;
        lhs <<= 1U;
        if (carry) { lhs ^= kPrimitivePoly; }
        rhs >>= 1U;
    }
    return bits::lowByte(acc);
}

constexpr std::array<std::uint8_t, kFieldSize> makeInverseTable() noexcept {
    std::array<std::uint8_t, kFieldSize> inv{};
    for (std::size_t x = 1; x < kFieldSize; ++x) {
        std::uint8_t power = static_cast<std::uint8_t>(x);
        std::uint8_t out = 1U;
        // x^254 = x^-1 in GF(2^8)*; 254 = 0b11111110.
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            if (((254U >> bit) & 1U) != 0U) { out = mul(out, power); }
            power = mul(power, power);
        }
        inv[x] = out;
    }
    return inv;
}

inline constexpr std::array<std::uint8_t, kFieldSize> kInverseTable = makeInverseTable();

constexpr std::uint8_t inverse(std::uint8_t a) noexcept { return kInverseTable[a]; }

// target[i] ^= factor * source[i] for i in [0, len).
void addScaled(std::uint8_t* target, const std::uint8_t* source, std::uint8_t factor,
               std::size_t len) noexcept;

// Reference portable implementation, exposed for testing against SIMD kernels.
void addScaledPortable(std::uint8_t* target, const std::uint8_t* source, std::uint8_t factor,
                       std::size_t len) noexcept;

const char* kernelName() noexcept;

} // namespace dish::screen::gf256
