// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Fixed-size key/salt buffer whose bytes are wiped via sodium_memzero on
// destruction, move-out, or overwrite.

#pragma once

#include <sodium.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

template <std::size_t N> class Secret {
  public:
    static constexpr std::size_t kBytes = N;

    Secret() noexcept = default;
    ~Secret() { wipe(); }

    Secret(const Secret&) noexcept = default;
    Secret& operator=(const Secret& other) noexcept {
        if (this != &other) {
            wipe();
            bytes_ = other.bytes_;
        }
        return *this;
    }

    Secret(Secret&& other) noexcept : bytes_(other.bytes_) { other.wipe(); }
    Secret& operator=(Secret&& other) noexcept {
        if (this != &other) {
            wipe();
            bytes_ = other.bytes_;
            other.wipe();
        }
        return *this;
    }

    std::uint8_t* data() noexcept { return bytes_.data(); }
    const std::uint8_t* data() const noexcept { return bytes_.data(); }
    constexpr std::size_t size() const noexcept { return N; }
    std::uint8_t* begin() noexcept { return bytes_.data(); }
    std::uint8_t* end() noexcept { return bytes_.data() + N; }
    const std::uint8_t* begin() const noexcept { return bytes_.data(); }
    const std::uint8_t* end() const noexcept { return bytes_.data() + N; }

    void wipe() noexcept { sodium_memzero(bytes_.data(), N); }

  private:
    std::array<std::uint8_t, N> bytes_{};
};

} // namespace dish::screen
