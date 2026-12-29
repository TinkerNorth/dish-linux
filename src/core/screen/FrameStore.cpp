// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/screen/FrameStore.h"

#include "core/screen/ShardRebuild.h"

#include <cstring>

namespace dish::screen {

namespace {

constexpr std::uint32_t kLastRow = 255U;
constexpr std::size_t kPaddingBytes = kMaxDataShards;

bool makesSense(const VideoHeader& header, std::uint32_t maxFrameBytes) noexcept {
    if (header.frameBytes > maxFrameBytes || header.frame == 0U) { return false; }
    return header.keyframe() || (header.refFrame != 0U && isNewer32(header.frame, header.refFrame));
}

bool fits(const ShardPlan& plan, std::uint32_t shard, std::size_t len) noexcept {
    if (shard < plan.dataShards) { return len == plan.bytesOf(shard); }
    const std::uint32_t parity = shard - plan.dataShards;
    const std::uint32_t row = parity / plan.blocks;
    return len == plan.shardBytes && row <= (kLastRow - plan.blockDataShards(parity % plan.blocks));
}

} // namespace

FrameStore::FrameStore(std::uint32_t maxFrameBytes)
    : maxFrameBytes_(std::min(maxFrameBytes, kMaxFrameBytesCap)),
      slots_(std::make_unique<std::array<Slot, kSlots>>()) {
    if (maxFrameBytes_ == 0U) { return; }
    const std::size_t fullCap = static_cast<std::size_t>(maxFrameBytes_) + kPaddingBytes;
    const bool allFullFits = (fullCap * (kSlots + kParitySlots)) <= kMaxAllocatedBytesBudget;
    const std::size_t stdPayload =
        std::min<std::size_t>(static_cast<std::size_t>(maxFrameBytes_), kStandardDataBytes);
    const std::size_t stdCap = stdPayload + kPaddingBytes;

    for (std::size_t i = 0U; i < kSlots; ++i) {
        Slot& slot = (*slots_)[i];
        const bool isLarge = allFullFits || i < kLargeDataSlots;
        const std::size_t cap = isLarge ? fullCap : stdCap;
        slot.dataCapacity = isLarge ? static_cast<std::size_t>(maxFrameBytes_) : stdPayload;
        slot.data = std::make_unique<std::uint8_t[]>(cap);
        allocatedBytes_ += cap;
    }
    for (ParityBuffer& p : parityPool_) {
        p.inUse = false;
        p.bytes = std::make_unique<std::uint8_t[]>(fullCap);
        allocatedBytes_ += fullCap;
    }
}

std::uint8_t* FrameStore::acquireParity(Slot& slot) noexcept {
    if (slot.parityIdx >= 0 && static_cast<std::size_t>(slot.parityIdx) < kParitySlots) {
        return parityPool_[static_cast<std::size_t>(slot.parityIdx)].bytes.get();
    }
    for (std::size_t i = 0U; i < kParitySlots; ++i) {
        if (!parityPool_[i].inUse && parityPool_[i].bytes != nullptr) {
            parityPool_[i].inUse = true;
            slot.parityIdx = static_cast<std::int8_t>(i);
            return parityPool_[i].bytes.get();
        }
    }
    return nullptr;
}

void FrameStore::releaseParity(Slot& slot) noexcept {
    if (slot.parityIdx >= 0 && static_cast<std::size_t>(slot.parityIdx) < kParitySlots) {
        parityPool_[static_cast<std::size_t>(slot.parityIdx)].inUse = false;
    }
    slot.parityIdx = -1;
}

FrameStore::Slot* FrameStore::slotOf(std::uint32_t frame) noexcept {
    for (Slot& slot : *slots_) {
        if (slot.isPending() && slot.frame == frame) { return &slot; }
    }
    return nullptr;
}

const FrameStore::Slot* FrameStore::slotOf(std::uint32_t frame) const noexcept {
    for (const Slot& slot : *slots_) {
        if (slot.isPending() && slot.frame == frame) { return &slot; }
    }
    return nullptr;
}

FrameStore::Slot* FrameStore::oldestPending(std::size_t minCapacity) noexcept {
    Slot* oldest = nullptr;
    for (Slot& slot : *slots_) {
        if (!slot.isPending() || slot.dataCapacity < minCapacity) { continue; }
        if (oldest == nullptr || isNewer32(oldest->frame, slot.frame)) { oldest = &slot; }
    }
    return oldest;
}

FrameStore::Slot* FrameStore::takeSlot(std::uint32_t frame, std::size_t frameBytes) noexcept {
    Slot* bestFree = nullptr;
    for (Slot& slot : *slots_) {
        if (slot.state != State::Free || slot.dataCapacity < frameBytes) { continue; }
        if (bestFree == nullptr || slot.dataCapacity < bestFree->dataCapacity) { bestFree = &slot; }
    }
    if (bestFree != nullptr) {
        releaseParity(*bestFree);
        return bestFree;
    }
    Slot* oldest = oldestPending(frameBytes);
    if (oldest == nullptr || !isNewer32(frame, oldest->frame)) { return nullptr; }
    std::uint32_t gap = 0U;
    if (holdsReference_ && givenUp_ == 0U && firstGapIn(settled_ + 1U, oldest->frame, gap)) {
        givenUp_ = gap;
    }
    if (oldest->state == State::Complete) { ++wholeGivenUp_; }
    releaseParity(*oldest);
    settled_ = oldest->frame;
    if (isNewer32(settled_, lateThrough_)) { lateThrough_ = settled_; }
    return oldest;
}

FrameStore::Slot* FrameStore::slotFor(const VideoHeader& header, const ShardPlan& plan,
                                      std::uint64_t nowUs) noexcept {
    Slot* known = slotOf(header.frame);
    if (known != nullptr) {
        const bool agrees = known->plan.frameBytes == plan.frameBytes &&
                            known->plan.dataShards == plan.dataShards &&
                            known->keyframe == header.keyframe() &&
                            known->hdr10 == header.hdr10() && known->refFrame == header.refFrame;
        if (agrees) {
            if (known->capture10us == 0U && header.capture10us != 0U) {
                known->capture10us = header.capture10us;
            }
            if (known->encode10us == 0U && header.encode10us != 0U) {
                known->encode10us = header.encode10us;
            }
        }
        return agrees ? known : nullptr;
    }
    Slot* slot = takeSlot(header.frame, header.frameBytes);
    if (slot == nullptr) { return nullptr; }
    slot->state = State::Filling;
    slot->keyframe = header.keyframe();
    slot->hdr10 = header.hdr10();
    slot->rebuilt = false;
    slot->frame = header.frame;
    slot->refFrame = header.refFrame;
    slot->packets = 0U;
    slot->captureUs = header.sendTimeUs - header.captureAgeUs;
    slot->capture10us = header.capture10us;
    slot->encode10us = header.encode10us;
    slot->captureAgeUs = header.captureAgeUs;
    slot->blocksDone = 0U;
    slot->firstArrivalUs = nowUs;
    slot->plan = plan;
    slot->dataHeld.fill(0U);
    slot->parityHeld.fill(0U);
    slot->seen.fill(0U);
    return slot;
}

Placed FrameStore::place(const VideoHeader& header, const std::uint8_t* shard, std::size_t len,
                         std::uint64_t nowUs) noexcept {
    if (!makesSense(header, maxFrameBytes_)) { return Placed::Ignored; }
    const ShardPlan plan = planFromHeader(header.frameBytes, header.dataShards);
    if (!plan.valid() || !fits(plan, header.shard, len)) { return Placed::Ignored; }
    if (isNewer32(header.frame, highest_)) {
        highest_ = header.frame;
        raise(header.frame - 1U, nowUs);
    }
    if (!isNewer32(header.frame, settled_)) {
        FrameRecord& record = records_[header.frame % kRecords];
        if (record.frame == header.frame) { ++record.packets; }
        return Placed::Ignored;
    }
    Slot* slot = slotFor(header, plan, nowUs);
    if (slot == nullptr) { return Placed::Ignored; }
    if (slot->state == State::Complete) {
        FrameRecord& record = records_[header.frame % kRecords];
        if (record.frame == header.frame) { ++record.packets; }
        return Placed::Ignored;
    }
    ++slot->packets;
    if (!placeShard(*slot, header.shard, shard, len)) { return Placed::Ignored; }
    if (slot->blocksDone < slot->plan.blocks) { return Placed::Kept; }
    complete(*slot, nowUs);
    return Placed::Completed;
}

bool FrameStore::placeShard(Slot& slot, std::uint32_t shard, const std::uint8_t* bytes,
                            std::size_t len) noexcept {
    const ShardPlan& plan = slot.plan;
    if (shard >= plan.dataShards) { return placeParity(slot, shard - plan.dataShards, bytes); }
    const std::uint32_t block = shard % plan.blocks;
    if (slot.hasSeen(shard) || slot.stillNeeded(block) == 0U) { return false; }
    const std::size_t dstOffset =
        static_cast<std::size_t>(shard) * static_cast<std::size_t>(plan.shardBytes);
    std::uint8_t* to = slot.data.get() + dstOffset;
    std::memcpy(to, bytes, len);
    if (plan.shardBytes > len) { std::memset(to + len, 0, plan.shardBytes - len); }
    slot.seen[shard / kSeenWordBits] |= std::uint64_t{1} << (shard % kSeenWordBits);
    ++slot.dataHeld[block];
    if (slot.stillNeeded(block) == 0U) { finishBlock(slot, block); }
    return true;
}

bool FrameStore::placeParity(Slot& slot, std::uint32_t index, const std::uint8_t* bytes) noexcept {
    const ShardPlan& plan = slot.plan;
    const std::uint32_t block = index % plan.blocks;
    const auto row = static_cast<std::uint8_t>(index / plan.blocks);
    if (slot.stillNeeded(block) == 0U) { return false; }
    const std::uint32_t held = slot.parityHeld[block];
    auto& rows = slot.rows[block];
    for (std::uint32_t i = 0; i < held; ++i) {
        if (rows[i] == row) { return false; }
    }
    std::uint8_t* parityBytes = acquireParity(slot);
    if (parityBytes == nullptr) { return false; }
    const std::size_t paritySlot =
        static_cast<std::size_t>(block) +
        (static_cast<std::size_t>(held) * static_cast<std::size_t>(plan.blocks));
    const std::size_t dstOffset = paritySlot * static_cast<std::size_t>(plan.shardBytes);
    std::memcpy(parityBytes + dstOffset, bytes, plan.shardBytes);
    rows[held] = row;
    ++slot.parityHeld[block];
    if (slot.stillNeeded(block) == 0U) { finishBlock(slot, block); }
    return true;
}

void FrameStore::finishBlock(Slot& slot, std::uint32_t block) noexcept {
    ++slot.blocksDone;
    if (slot.parityHeld[block] == 0U) { return; }
    std::uint8_t* parityBytes =
        (slot.parityIdx >= 0 && static_cast<std::size_t>(slot.parityIdx) < kParitySlots)
            ? parityPool_[static_cast<std::size_t>(slot.parityIdx)].bytes.get()
            : nullptr;
    if (parityBytes == nullptr) { return; }
    const ShardPlan& plan = slot.plan;
    MissingShards missing;
    const std::uint32_t count = plan.blockDataShards(block);
    for (std::uint32_t position = 0; position < count; ++position) {
        if (slot.hasSeen(block + (position * plan.blocks))) { continue; }
        missing.positions[missing.count++] = static_cast<std::uint8_t>(position);
    }
    const std::size_t offset =
        static_cast<std::size_t>(block) * static_cast<std::size_t>(plan.shardBytes);
    const std::size_t stride =
        static_cast<std::size_t>(plan.blocks) * static_cast<std::size_t>(plan.shardBytes);
    rebuildBlock(BlockShards{slot.data.get() + offset, stride, count, parityBytes + offset, stride,
                             slot.rows[block].data(), plan.shardBytes},
                 missing);
    slot.rebuilt = true;
}

void FrameStore::complete(Slot& slot, std::uint64_t nowUs) noexcept {
    releaseParity(slot);
    slot.state = State::Complete;
    records_[slot.frame % kRecords] = FrameRecord{
        slot.frame,       slot.packets,    slot.firstArrivalUs, nowUs,     slot.captureUs,
        slot.capture10us, slot.encode10us, slot.captureAgeUs,   slot.hdr10};
    ++completed_;
    if (slot.rebuilt) { ++repaired_; }
    newestCompleted_[completed_ % kReportMaxTimings] = slot.frame;
}

void FrameStore::raise(std::uint32_t through, std::uint64_t nowUs) noexcept {
    if (!isNewer32(through, raisedThrough_)) { return; }
    raisedThrough_ = through;
    if (raiseCount_ == kRaises) {
        raises_[kRaises - 1U] = Raise{through, nowUs};
        return;
    }
    raises_[raiseCount_++] = Raise{through, nowUs};
}

void FrameStore::sawIdle(std::uint32_t newestFrame, std::uint64_t nowUs) noexcept {
    if (isNewer32(newestFrame, highest_)) { highest_ = newestFrame; }
    raise(newestFrame, nowUs);
}

bool FrameStore::isDecoded(std::uint32_t frame) const noexcept {
    if (!holdsReference_ || isNewer32(frame, newestDecoded_)) { return false; }
    const std::uint32_t back = newestDecoded_ - frame;
    if (back == 0U) { return true; }
    return back <= kDecodedSpan && ((decodedBefore_ >> (back - 1U)) & 1U) != 0U;
}

bool FrameStore::isDecodable(const Slot& slot) const noexcept {
    return slot.state == State::Complete && (slot.keyframe || isDecoded(slot.refFrame));
}

bool FrameStore::canNeverDecode(const Slot& slot) const noexcept {
    const Slot* at = &slot;
    for (std::size_t step = 0; step < kSlots; ++step) {
        if (at->keyframe) { return false; }
        if (!isNewer32(at->refFrame, settled_)) { return !isDecoded(at->refFrame); }
        at = slotOf(at->refFrame);
        if (at == nullptr) { return false; }
    }
    return false;
}

std::uint32_t FrameStore::dropOlderThan(std::uint32_t frame) noexcept {
    std::uint32_t dropped = 0U;
    for (Slot& slot : *slots_) {
        if (!slot.isPending() || !isNewer32(frame, slot.frame)) { continue; }
        if (slot.state == State::Complete) { ++dropped; }
        releaseParity(slot);
        slot.state = State::Free;
    }
    return dropped;
}

void FrameStore::handOver(Slot& slot) noexcept {
    const std::uint32_t skipped = slot.frame - newestDecoded_ - 1U;
    const std::uint32_t droppedWhole = dropOlderThan(slot.frame) + wholeGivenUp_;
    wholeGivenUp_ = 0U;
    lost_ += holdsReference_ ? skipped : (skipped - droppedWhole);
    if (slot.keyframe) {
        decodedBefore_ = 0U;
    } else {
        const std::uint32_t step = slot.frame - newestDecoded_;
        decodedBefore_ = step < kDecodedSpan ? (decodedBefore_ << step) : 0U;
        if (step <= kDecodedSpan) { decodedBefore_ |= std::uint64_t{1} << (step - 1U); }
    }
    newestDecoded_ = slot.frame;
    holdsReference_ = true;
    settled_ = slot.frame;
    if (isNewer32(settled_, lateThrough_)) { lateThrough_ = settled_; }
    givenUp_ = 0U;
    releaseParity(slot);
    slot.state = State::WithDecoder;
}

bool FrameStore::nextReady(ReadyFrame& out) noexcept {
    Slot* next = nullptr;
    for (Slot& slot : *slots_) {
        if (!isDecodable(slot)) { continue; }
        if (next == nullptr || isNewer32(next->frame, slot.frame)) { next = &slot; }
    }
    if (next == nullptr) { return false; }
    handOver(*next);
    out = ReadyFrame{next->data.get(),
                     next->plan.frameBytes,
                     next->frame,
                     life_,
                     static_cast<std::uint8_t>(next - slots_->data()),
                     next->keyframe,
                     next->hdr10};
    return true;
}

void FrameStore::giveBack(std::uint8_t slot) noexcept {
    if (slot < kSlots && (*slots_)[slot].state == State::WithDecoder) {
        (*slots_)[slot].state = State::Free;
    }
}

void FrameStore::startOver(std::uint32_t life) noexcept {
    life_ = life;
    holdsReference_ = false;
    decodedBefore_ = 0U;
    givenUp_ = 0U;
}

bool FrameStore::advanceLate(std::uint64_t nowUs) noexcept {
    std::size_t due = 0;
    while (due < raiseCount_ && raises_[due].atUs + kLateAfterUs <= nowUs) { ++due; }
    if (due == 0U) { return false; }
    const std::uint32_t from = isNewer32(lateThrough_, settled_) ? lateThrough_ : settled_;
    const std::uint32_t candidate = raises_[due - 1U].through;
    if (isNewer32(candidate, lateThrough_)) { lateThrough_ = candidate; }
    for (std::size_t i = due; i < raiseCount_; ++i) { raises_[i - due] = raises_[i]; }
    raiseCount_ -= due;
    if (!isNewer32(lateThrough_, from)) { return false; }
    std::uint32_t frame = 0U;
    return firstGapIn(from + 1U, lateThrough_, frame);
}

std::uint64_t FrameStore::nextLateUs() const noexcept {
    for (std::size_t i = 0; i < raiseCount_; ++i) {
        if (isNewer32(raises_[i].through, settled_)) { return raises_[i].atUs + kLateAfterUs; }
    }
    return UINT64_MAX;
}

bool FrameStore::firstGapIn(std::uint32_t from, std::uint32_t through,
                            std::uint32_t& frame) const noexcept {
    if (isNewer32(from, through)) { return false; }
    if (!holdsReference_) { return firstUnfinishedKeyframeIn(from, through, frame); }
    for (std::uint32_t f = from; !isNewer32(f, through); ++f) {
        const Slot* slot = slotOf(f);
        if (slot != nullptr && (slot->state == State::Complete || canNeverDecode(*slot))) {
            continue;
        }
        frame = f;
        return true;
    }
    return false;
}

bool FrameStore::firstUnfinishedKeyframeIn(std::uint32_t from, std::uint32_t through,
                                           std::uint32_t& frame) const noexcept {
    bool isFound = false;
    for (const Slot& slot : *slots_) {
        if (slot.state != State::Filling || !slot.keyframe) { continue; }
        if (isNewer32(from, slot.frame) || isNewer32(slot.frame, through)) { continue; }
        if (isFound && isNewer32(slot.frame, frame)) { continue; }
        frame = slot.frame;
        isFound = true;
    }
    return isFound;
}

bool FrameStore::oldestGap(Gap& out) const noexcept {
    out = Gap{};
    if (givenUp_ != 0U) {
        out.frame = givenUp_;
        return true;
    }
    if (!isNewer32(lateThrough_, settled_)) { return false; }
    if (!firstGapIn(settled_ + 1U, lateThrough_, out.frame)) { return false; }
    const Slot* slot = slotOf(out.frame);
    if (slot == nullptr) { return true; }
    out.neededCount = static_cast<std::uint8_t>(slot->plan.blocks);
    for (std::uint32_t b = 0; b < slot->plan.blocks; ++b) {
        out.needed[b] = static_cast<std::uint8_t>(slot->stillNeeded(b));
    }
    return true;
}

const FrameRecord* FrameStore::recordOf(std::uint32_t frame) const noexcept {
    const FrameRecord& record = records_[frame % kRecords];
    return frame != 0U && record.frame == frame ? &record : nullptr;
}

const FrameRecord* FrameStore::recent(std::size_t back) const noexcept {
    if (back >= kReportMaxTimings || back >= completed_) { return nullptr; }
    return recordOf(newestCompleted_[(completed_ - back) % kReportMaxTimings]);
}

} // namespace dish::screen
