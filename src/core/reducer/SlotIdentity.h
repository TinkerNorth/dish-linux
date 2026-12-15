// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure twin-identity resolution across Standard (SDL) <-> Direct (raw-HID)
// transitions and USB replugs, plus single-ready-PC smart pre-selection for
// unbound controllers (D-82).

#pragma once

#include "core/reducer/DirectPadKey.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dish::reducer {

struct SlotIdentityInput {
    std::string id;
    int vendorId = 0;
    int productId = 0;
    bool usbDirect = false;
    bool bluetooth = false;
    bool bindable = true;
    std::string padIdentity;
};

struct SlotIdentityInfo {
    std::string id;
    int vendorId = 0;
    int productId = 0;
    int unit = 0;
    int receiverSlot = kNoReceiverSlot;
    bool usbDirect = false;
    bool bluetooth = false;
    bool bindable = true;
    std::string padIdentity;

    bool hasUsbIdentity() const { return vendorId > 0 && productId > 0; }
};

// Computes deterministic per-slot identities (extracting receiver slot and
// device unit from Direct slot ids, preserving existing units across sibling
// unplugs via `previousKnown`, and assigning non-overlapping 0-based unit
// indices to newly attached wired SDL framework twins).
inline std::vector<SlotIdentityInfo>
buildSlotIdentities(const std::vector<SlotIdentityInput>& inputs,
                    const std::unordered_map<std::string, SlotIdentityInfo>& previousKnown) {
    std::map<std::pair<int, int>, std::unordered_set<int>> reservedUnits;
    for (const auto& in : inputs) {
        if (const auto direct = parseDirectSlotId(in.id)) {
            if (!isReceiverSlot(*direct)) {
                reservedUnits[{direct->vendorId, direct->productId}].insert(direct->unit);
            }
            continue;
        }
        if (in.vendorId <= 0 || in.productId <= 0 || in.bluetooth) { continue; }
        const auto prevIt = previousKnown.find(in.id);
        if (prevIt == previousKnown.end()) { continue; }
        const SlotIdentityInfo& prev = prevIt->second;
        if (!prev.usbDirect && prev.bluetooth == in.bluetooth && prev.vendorId == in.vendorId &&
            prev.productId == in.productId && prev.receiverSlot == kNoReceiverSlot) {
            reservedUnits[{in.vendorId, in.productId}].insert(prev.unit);
        }
    }

    std::map<std::pair<int, int>, int> nextUnit;
    std::vector<SlotIdentityInfo> out;
    out.reserve(inputs.size());
    for (const auto& in : inputs) {
        SlotIdentityInfo info;
        info.id = in.id;
        info.usbDirect = in.usbDirect;
        info.bluetooth = in.bluetooth;
        info.bindable = in.bindable;
        info.padIdentity = in.padIdentity;

        if (const auto direct = parseDirectSlotId(in.id)) {
            info.vendorId = direct->vendorId;
            info.productId = direct->productId;
            info.unit = direct->unit;
            info.receiverSlot = direct->slot;
        } else {
            info.vendorId = in.vendorId;
            info.productId = in.productId;
            if (info.hasUsbIdentity() && !info.bluetooth) {
                const auto key = std::make_pair(info.vendorId, info.productId);
                const auto prevIt = previousKnown.find(in.id);
                if (prevIt != previousKnown.end() && !prevIt->second.usbDirect &&
                    !prevIt->second.bluetooth && prevIt->second.vendorId == info.vendorId &&
                    prevIt->second.productId == info.productId &&
                    prevIt->second.receiverSlot == kNoReceiverSlot) {
                    info.unit = prevIt->second.unit;
                } else {
                    int candidate = nextUnit[key];
                    const auto& used = reservedUnits[key];
                    while (used.count(candidate) != 0) { ++candidate; }
                    info.unit = candidate;
                    nextUnit[key] = candidate + 1;
                }
            }
        }
        out.push_back(std::move(info));
    }
    return out;
}

inline std::vector<SlotIdentityInfo>
buildSlotIdentities(const std::vector<SlotIdentityInput>& inputs) {
    return buildSlotIdentities(inputs, {});
}

// Resolves `requestedId` to its currently live slot id in `currentSlots`. When
// Standard <-> Direct swaps hide one form behind a twin id, `knownById` preserves
// the original (vid, pid, unit, transport, bindable) tuple so active detail and
// bind flows follow the physical pad instead of blanking out.
inline std::string
resolveSlotIdentity(const std::string& requestedId,
                    const std::unordered_map<std::string, SlotIdentityInfo>& knownById,
                    const std::vector<SlotIdentityInfo>& currentSlots,
                    bool preferDirectTwin = false, bool requireBindable = false) {
    if (requestedId.empty()) { return {}; }

    const SlotIdentityInfo* exact = nullptr;
    for (const auto& s : currentSlots) {
        if (s.id == requestedId) {
            exact = &s;
            break;
        }
    }

    if (exact != nullptr) {
        if (requireBindable && !exact->bindable) { return {}; }
        if (!preferDirectTwin || exact->usbDirect || exact->bluetooth || !exact->hasUsbIdentity() ||
            exact->receiverSlot != kNoReceiverSlot) {
            return exact->id;
        }
        std::vector<const SlotIdentityInfo*> directTwins;
        for (const auto& c : currentSlots) {
            if (c.usbDirect && !c.bluetooth && c.vendorId == exact->vendorId &&
                c.productId == exact->productId && c.receiverSlot == kNoReceiverSlot &&
                (!requireBindable || c.bindable)) {
                directTwins.push_back(&c);
            }
        }
        for (const auto* c : directTwins) {
            if (c->unit == exact->unit) { return c->id; }
        }
        return exact->id;
    }

    std::optional<SlotIdentityInfo> target;
    if (const auto it = knownById.find(requestedId); it != knownById.end()) {
        target = it->second;
    } else if (const auto direct = parseDirectSlotId(requestedId)) {
        SlotIdentityInfo info;
        info.id = requestedId;
        info.vendorId = direct->vendorId;
        info.productId = direct->productId;
        info.unit = direct->unit;
        info.receiverSlot = direct->slot;
        info.usbDirect = true;
        info.bluetooth = false;
        info.bindable = true;
        target = std::move(info);
    }

    if (!target.has_value() || !target->hasUsbIdentity()) { return {}; }
    if (requireBindable && !target->bindable) { return {}; }

    std::vector<const SlotIdentityInfo*> candidates;
    for (const auto& c : currentSlots) {
        if (c.vendorId != target->vendorId || c.productId != target->productId) { continue; }
        if (c.bluetooth != target->bluetooth) { continue; }
        if (c.receiverSlot != target->receiverSlot) { continue; }
        if (requireBindable && !c.bindable) { continue; }
        if (!requireBindable && c.bindable != target->bindable) { continue; }
        // Only follow genuine Standard <-> Direct twin swaps or an exact
        // physical padIdentity replug — never hijack an unrelated surviving sibling.
        const bool isTwinSwap = c.usbDirect != target->usbDirect;
        const bool samePhysical =
            !target->padIdentity.empty() && c.padIdentity == target->padIdentity;
        if (!isTwinSwap && !samePhysical) { continue; }
        candidates.push_back(&c);
    }
    if (candidates.empty()) { return {}; }

    auto pickPreferred = [&](const std::vector<const SlotIdentityInfo*>& pool) -> std::string {
        const bool wantDirect = preferDirectTwin || !target->usbDirect;
        for (const auto* c : pool) {
            if (c->usbDirect == wantDirect) { return c->id; }
        }
        return pool.front()->id;
    };

    if (!target->padIdentity.empty()) {
        std::vector<const SlotIdentityInfo*> padMatches;
        for (const auto* c : candidates) {
            if (c->padIdentity == target->padIdentity) { padMatches.push_back(c); }
        }
        if (!padMatches.empty()) { return pickPreferred(padMatches); }
    }

    std::vector<const SlotIdentityInfo*> unitMatches;
    for (const auto* c : candidates) {
        if (c->unit == target->unit) { unitMatches.push_back(c); }
    }
    if (!unitMatches.empty()) { return pickPreferred(unitMatches); }

    return {};
}

// Destination candidate for smart single-PC pre-selection (D-82 §1.4).
struct DestinationCandidate {
    std::string id;
    bool isMoonlight = false;
    bool paired = true;
    bool online = false;
    int openSlots = 0;
};

// Pre-selects a destination for an unbound controller only when it is
// unambiguous: either exactly one ready (paired + online + free slot) PC exists,
// or no ready PC exists and exactly one paired PC with a free slot exists.
inline std::optional<DestinationCandidate>
pickSmartPreselectedDestination(const std::vector<DestinationCandidate>& candidates) {
    const DestinationCandidate* readyMatch = nullptr;
    int readyCount = 0;
    const DestinationCandidate* pairedMatch = nullptr;
    int pairedCount = 0;
    for (const auto& c : candidates) {
        if (!c.paired || c.openSlots <= 0) { continue; }
        ++pairedCount;
        pairedMatch = &c;
        if (c.online) {
            ++readyCount;
            readyMatch = &c;
        }
    }
    if (readyCount == 1 && readyMatch != nullptr) { return *readyMatch; }
    if (readyCount > 1) { return std::nullopt; }
    if (pairedCount == 1 && pairedMatch != nullptr) { return *pairedMatch; }
    return std::nullopt;
}

} // namespace dish::reducer
