// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pre-allocated 16-slot frame reassembly, RS repair, late-gap detection, and
// frame-timing history (satellite/docs/contract.md, "What a viewer does with
// frames"). Zero heap allocations after construction.

#pragma once

#include "core/screen/ScreenWire.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace dish::screen {

struct ReadyFrame {
    const std::uint8_t* bytes = nullptr;
    std::uint32_t len = 0U;
    std::uint32_t frame = 0U;
    std::uint32_t life = 0U;
    std::uint8_t slot = 0U;
    bool keyframe = false;
    bool hdr10 = false;
};

struct Gap {
    std::uint32_t frame = 0U;
    std::uint8_t neededCount = 0U;
    std::array<std::uint8_t, kMaxBlocks> needed{};
};

struct FrameRecord {
    std::uint32_t frame = 0U;
    std::uint32_t packets = 0U;
    std::uint64_t firstArrivalUs = 0U;
    std::uint64_t completeUs = 0U;
    std::uint32_t captureUs = 0U;
    std::uint16_t capture10us = 0U;
    std::uint16_t encode10us = 0U;
    std::uint32_t captureAgeUs = 0U;
    bool hdr10 = false;
};

enum class Placed : std::uint8_t { Ignored, Kept, Completed };

class FrameStore {
  public:
    static constexpr std::size_t kSlots = 16;
    static constexpr std::size_t kParitySlots = 4;
    static constexpr std::size_t kLargeDataSlots = 4;
    static constexpr std::size_t kStandardDataBytes = std::size_t{1024U} * 1024U;
    static constexpr std::size_t kMaxAllocatedBytesBudget = std::size_t{48U} * 1024U * 1024U;
    static constexpr std::uint32_t kMaxFrameBytesCap = std::uint32_t{4U} * 1024U * 1024U;
    static constexpr std::uint64_t kLateAfterUs = 1000U;

    explicit FrameStore(std::uint32_t maxFrameBytes);
    FrameStore(const FrameStore&) = delete;
    FrameStore& operator=(const FrameStore&) = delete;

    std::size_t allocatedBytes() const noexcept { return allocatedBytes_; }
    std::uint32_t lateThrough() const noexcept { return lateThrough_; }

    Placed place(const VideoHeader& header, const std::uint8_t* shard, std::size_t len,
                 std::uint64_t nowUs) noexcept;

    void sawIdle(std::uint32_t newestFrame, std::uint64_t nowUs) noexcept;

    bool nextReady(ReadyFrame& out) noexcept;
    void giveBack(std::uint8_t slot) noexcept;
    void startOver(std::uint32_t life) noexcept;

    bool advanceLate(std::uint64_t nowUs) noexcept;
    std::uint64_t nextLateUs() const noexcept;
    bool oldestGap(Gap& out) const noexcept;

    bool needsKeyframe() const noexcept { return !holdsReference_; }
    std::uint32_t highestFrame() const noexcept { return highest_; }
    std::uint32_t life() const noexcept { return life_; }
    std::uint64_t completed() const noexcept { return completed_; }
    std::uint64_t repaired() const noexcept { return repaired_; }
    std::uint64_t lost() const noexcept { return lost_; }

    const FrameRecord* recent(std::size_t back) const noexcept;
    const FrameRecord* recordOf(std::uint32_t frame) const noexcept;

  private:
    static constexpr std::size_t kSeenWordBits = 64;
    static constexpr std::size_t kSeenWords = kMaxDataShards / kSeenWordBits;
    static constexpr std::size_t kRecords = 64;
    static constexpr std::size_t kRaises = 16;
    static constexpr std::uint32_t kDecodedSpan = 64U;

    static constexpr std::uint8_t kNoParityPool = 0xFFU;
    static_assert(kMaxBlocks <= 32U);

    enum class State : std::uint8_t { Free, Filling, Complete, WithDecoder };

    struct Slot {
        State state = State::Free;
        bool keyframe = false;
        bool hdr10 = false;
        bool rebuilt = false;
        std::uint32_t frame = 0U;
        std::uint32_t refFrame = 0U;
        std::uint32_t packets = 0U;
        std::uint32_t captureUs = 0U;
        std::uint16_t capture10us = 0U;
        std::uint16_t encode10us = 0U;
        std::uint32_t captureAgeUs = 0U;
        std::uint32_t blocksDone = 0U;
        std::uint32_t blockDoneMask = 0U;
        std::uint64_t firstArrivalUs = 0U;
        ShardPlan plan{};
        std::array<std::uint8_t, kMaxBlocks> dataHeld{};
        std::array<std::uint8_t, kMaxBlocks> parityHeld{};
        std::array<std::uint64_t, kSeenWords> seen{};
        std::array<std::array<std::uint8_t, kBlockMaxDataShards>, kMaxBlocks> rows{};
        std::size_t dataCapacity = 0U;
        std::uint8_t parityIdx = kNoParityPool;
        std::unique_ptr<std::uint8_t[]> data;

        bool isPending() const noexcept {
            return state == State::Filling || state == State::Complete;
        }
        bool hasSeen(std::uint32_t shard) const noexcept {
            return ((seen[shard / kSeenWordBits] >> (shard % kSeenWordBits)) & 1U) != 0U;
        }
        bool isBlockDone(std::uint32_t block) const noexcept {
            return (blockDoneMask & (std::uint32_t{1U} << block)) != 0U;
        }
        std::uint32_t stillNeeded(std::uint32_t block) const noexcept {
            if (isBlockDone(block)) { return 0U; }
            return plan.blockDataShards(block) - dataHeld[block] - parityHeld[block];
        }
    };

    struct Raise {
        std::uint32_t through = 0U;
        std::uint64_t atUs = 0U;
    };

    struct ParityBuffer {
        bool inUse = false;
        std::unique_ptr<std::uint8_t[]> bytes;
    };

    Slot* slotOf(std::uint32_t frame) noexcept;
    const Slot* slotOf(std::uint32_t frame) const noexcept;
    Slot* oldestPending(std::size_t minCapacity = 0U) noexcept;
    Slot* slotFor(const VideoHeader& header, const ShardPlan& plan, std::uint64_t nowUs) noexcept;
    Slot* takeSlot(std::uint32_t frame, std::size_t frameBytes) noexcept;
    std::uint8_t* acquireParity(Slot& slot) noexcept;
    void releaseParity(Slot& slot) noexcept;
    bool placeShard(Slot& slot, std::uint32_t shard, const std::uint8_t* bytes,
                    std::size_t len) noexcept;
    bool placeParity(Slot& slot, std::uint32_t index, const std::uint8_t* bytes) noexcept;
    void finishBlock(Slot& slot, std::uint32_t block) noexcept;
    void complete(Slot& slot, std::uint64_t nowUs) noexcept;
    void raise(std::uint32_t through, std::uint64_t nowUs) noexcept;
    bool isDecoded(std::uint32_t frame) const noexcept;
    bool isDecodable(const Slot& slot) const noexcept;
    bool canNeverDecode(const Slot& slot) const noexcept;
    bool firstGapIn(std::uint32_t from, std::uint32_t through, std::uint32_t& frame) const noexcept;
    bool firstUnfinishedKeyframeIn(std::uint32_t from, std::uint32_t through,
                                   std::uint32_t& frame) const noexcept;
    void handOver(Slot& slot) noexcept;
    std::uint32_t dropOlderThan(std::uint32_t frame) noexcept;

    std::uint32_t maxFrameBytes_ = 0U;
    std::size_t allocatedBytes_ = 0U;
    std::unique_ptr<std::array<Slot, kSlots>> slots_;
    std::array<ParityBuffer, kParitySlots> parityPool_{};

    std::uint32_t highest_ = 0U;
    std::uint32_t settled_ = 0U;

    std::uint32_t life_ = 0U;
    bool holdsReference_ = false;
    std::uint32_t newestDecoded_ = 0U;
    std::uint64_t decodedBefore_ = 0U;

    std::array<Raise, kRaises> raises_{};
    std::size_t raiseCount_ = 0;
    std::uint32_t raisedThrough_ = 0U;
    std::uint32_t lateThrough_ = 0U;
    std::uint32_t givenUp_ = 0U;
    std::uint32_t wholeGivenUp_ = 0U;

    std::array<FrameRecord, kRecords> records_{};
    std::array<std::uint32_t, kReportMaxTimings> newestCompleted_{};
    std::uint64_t completed_ = 0U;
    std::uint64_t repaired_ = 0U;
    std::uint64_t lost_ = 0U;
};

} // namespace dish::screen
