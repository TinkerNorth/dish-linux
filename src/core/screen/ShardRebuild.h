// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-allocation Cauchy Reed-Solomon block reconstruction over GF(2^8).

#pragma once

#include "core/screen/ShardPlan.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::screen {

struct BlockShards {
    std::uint8_t* data = nullptr;
    std::size_t dataStride = 0;
    std::uint32_t dataShards = 0;
    // Parity buffer is modified in place while subtracting known data shards.
    std::uint8_t* parity = nullptr;
    std::size_t parityStride = 0;
    const std::uint8_t* rows = nullptr;
    std::size_t shardBytes = 0;
};

struct MissingShards {
    std::array<std::uint8_t, kBlockMaxDataShards> positions{};
    std::uint32_t count = 0;
};

// Reconstructs every missing data shard in `block` from the remaining data
// shards and `missing.count` parity shards.
void rebuildBlock(const BlockShards& block, const MissingShards& missing) noexcept;

// Computes one Cauchy parity row `row` over `dataShards` data shards of length
// `shardBytes` (strided by `dataStride`), writing into `out` (zeroed first).
void computeParityRow(const std::uint8_t* data, std::size_t dataStride, std::uint32_t dataShards,
                      std::uint8_t row, std::uint8_t* out, std::size_t shardBytes) noexcept;

} // namespace dish::screen
