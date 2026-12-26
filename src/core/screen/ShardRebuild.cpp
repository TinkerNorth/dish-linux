// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/ShardRebuild.h"

#include "core/Bits.h"
#include "core/screen/Gf256.h"

#include <cstring>

namespace dish::screen {

namespace {

constexpr std::uint32_t kLastPoint = 255U;

constexpr std::uint8_t pointOf(std::uint8_t row) noexcept {
    return bits::lowByte(kLastPoint - bits::u32(row));
}

constexpr std::uint8_t weightOf(std::uint8_t point, std::uint32_t position) noexcept {
    return gf256::inverse(bits::lowByte(bits::u32(point) ^ position));
}

using Weights = std::array<std::uint8_t, kBlockMaxDataShards>;

struct InverseTerms {
    Weights row{};
    Weights column{};
};

std::uint8_t termOf(std::uint8_t own, std::uint32_t self, const std::uint8_t* same,
                    const std::uint8_t* other, std::uint32_t count) noexcept {
    std::uint8_t above = 1U;
    std::uint8_t below = 1U;
    for (std::uint32_t k = 0; k < count; ++k) {
        above = gf256::mul(above, bits::lowByte(bits::u32(own) ^ bits::u32(other[k])));
        if (k != self) {
            below = gf256::mul(below, bits::lowByte(bits::u32(own) ^ bits::u32(same[k])));
        }
    }
    return gf256::mul(above, gf256::inverse(below));
}

InverseTerms inverseTerms(const Weights& points, const MissingShards& missing) noexcept {
    InverseTerms terms;
    const std::uint8_t* positions = missing.positions.data();
    for (std::uint32_t i = 0; i < missing.count; ++i) {
        terms.row[i] = termOf(points[i], i, points.data(), positions, missing.count);
        terms.column[i] = termOf(positions[i], i, positions, points.data(), missing.count);
    }
    return terms;
}

void removeKnownShards(const BlockShards& block, const Weights& points,
                       const MissingShards& missing) noexcept {
    std::uint32_t nextMissing = 0;
    for (std::uint32_t position = 0; position < block.dataShards; ++position) {
        if (nextMissing < missing.count && missing.positions[nextMissing] == position) {
            ++nextMissing;
            continue;
        }
        const std::uint8_t* shard =
            block.data + (static_cast<std::size_t>(position) * block.dataStride);
        for (std::uint32_t j = 0; j < missing.count; ++j) {
            gf256::addScaled(block.parity + (static_cast<std::size_t>(j) * block.parityStride),
                             shard, weightOf(points[j], position), block.shardBytes);
        }
    }
}

} // namespace

void rebuildBlock(const BlockShards& block, const MissingShards& missing) noexcept {
    Weights points{};
    for (std::uint32_t j = 0; j < missing.count; ++j) { points[j] = pointOf(block.rows[j]); }
    removeKnownShards(block, points, missing);
    const InverseTerms terms = inverseTerms(points, missing);
    for (std::uint32_t i = 0; i < missing.count; ++i) {
        const std::uint8_t position = missing.positions[i];
        std::uint8_t* shard = block.data + (static_cast<std::size_t>(position) * block.dataStride);
        std::memset(shard, 0, block.shardBytes);
        for (std::uint32_t j = 0; j < missing.count; ++j) {
            const std::uint8_t scale = gf256::mul(terms.row[j], terms.column[i]);
            gf256::addScaled(shard,
                             block.parity + (static_cast<std::size_t>(j) * block.parityStride),
                             gf256::mul(scale, weightOf(points[j], position)), block.shardBytes);
        }
    }
}

void computeParityRow(const std::uint8_t* data, std::size_t dataStride, std::uint32_t dataShards,
                      std::uint8_t row, std::uint8_t* out, std::size_t shardBytes) noexcept {
    std::memset(out, 0, shardBytes);
    const std::uint8_t point = pointOf(row);
    for (std::uint32_t position = 0; position < dataShards; ++position) {
        gf256::addScaled(out, data + (static_cast<std::size_t>(position) * dataStride),
                         weightOf(point, position), shardBytes);
    }
}

} // namespace dish::screen
