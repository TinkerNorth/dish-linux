// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Video frame sharding & interleaving plan (satellite/docs/contract.md,
// "Frames, shards and parity"). Both ends derive the identical plan from
// frameBytes and dataShards.

#pragma once

#include <cstdint>

namespace dish::screen {

inline constexpr std::uint32_t kMaxDataShards = 4096U;
inline constexpr std::uint32_t kBlockMaxDataShards = 128U;
inline constexpr std::uint32_t kMaxBlocks = kMaxDataShards / kBlockMaxDataShards; // 32
inline constexpr std::uint32_t kParityRowSpace = 256U;

inline constexpr std::uint32_t kShardLimitStart = 1140U;
inline constexpr std::uint32_t kShardLimitProbed = 1412U;
inline constexpr std::uint32_t kMaxFrameBytes = kMaxDataShards * kShardLimitStart;

constexpr std::uint32_t ceilDiv(std::uint32_t a, std::uint32_t b) noexcept {
    return (a / b) + ((a % b) != 0U ? 1U : 0U);
}

struct ShardPlan {
    std::uint32_t frameBytes = 0U;
    std::uint32_t dataShards = 0U;
    std::uint32_t shardBytes = 0U;
    std::uint32_t blocks = 0U;

    constexpr bool valid() const noexcept { return blocks != 0U; }

    constexpr std::uint32_t blockDataShards(std::uint32_t block) const noexcept {
        return (dataShards / blocks) + (block < (dataShards % blocks) ? 1U : 0U);
    }

    constexpr std::uint32_t blockParityRows(std::uint32_t block) const noexcept {
        return kParityRowSpace - blockDataShards(block);
    }

    constexpr std::uint32_t offsetOf(std::uint32_t dataShard) const noexcept {
        return dataShard * shardBytes;
    }

    // Only the last data shard may be short; parity shards are always shardBytes.
    constexpr std::uint32_t bytesOf(std::uint32_t shard) const noexcept {
        return (shard + 1U == dataShards) ? (frameBytes - offsetOf(shard)) : shardBytes;
    }

    constexpr std::uint32_t blockOf(std::uint32_t shard) const noexcept {
        return (shard < dataShards ? shard : (shard - dataShards)) % blocks;
    }

    constexpr std::uint32_t positionOf(std::uint32_t dataShard) const noexcept {
        return dataShard / blocks;
    }

    constexpr std::uint32_t rowOf(std::uint32_t parityShard) const noexcept {
        return (parityShard - dataShards) / blocks;
    }

    constexpr std::uint32_t flightRows(std::uint32_t parityShards,
                                       std::uint32_t block) const noexcept {
        return (parityShards / blocks) + (block < (parityShards % blocks) ? 1U : 0U);
    }

    constexpr std::uint32_t dataShardAt(std::uint32_t block,
                                        std::uint32_t position) const noexcept {
        return (position * blocks) + block;
    }

    constexpr std::uint32_t parityShardAt(std::uint32_t block, std::uint32_t row) const noexcept {
        return dataShards + (row * blocks) + block;
    }
};

constexpr ShardPlan planFromHeader(std::uint32_t frameBytes, std::uint32_t dataShards) noexcept {
    if (frameBytes == 0U || frameBytes > kMaxFrameBytes) { return {}; }
    if (dataShards == 0U || dataShards > kMaxDataShards) { return {}; }
    const std::uint32_t shardBytes = ceilDiv(frameBytes, dataShards);
    if (shardBytes > kShardLimitProbed) { return {}; }
    if ((dataShards - 1U) * shardBytes >= frameBytes) { return {}; }
    return ShardPlan{frameBytes, dataShards, shardBytes, ceilDiv(dataShards, kBlockMaxDataShards)};
}

constexpr ShardPlan planFrame(std::uint32_t frameBytes, std::uint32_t shardLimit) noexcept {
    if (shardLimit == 0U || shardLimit > kShardLimitProbed) { return {}; }
    return planFromHeader(frameBytes, ceilDiv(frameBytes, shardLimit));
}

} // namespace dish::screen
