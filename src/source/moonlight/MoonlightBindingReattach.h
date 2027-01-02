// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which standing Moonlight bindings to put back when the slot list moves, and under which slot.
// Pure, so the rule is tested without a bridge or a manager. A record that carries the pad's
// identity follows the pad to whatever slot it holds now; a record written before identities
// existed follows its slot id, as it always did. The tried set exists because a bind the manager
// refuses rebuilds the list, which would ask again on every turn.

#pragma once

#include "repository/MoonlightHostRepository.h"

#include <QSet>
#include <QString>

#include <cstddef>
#include <vector>

namespace dish::source::moon {

struct PresentPad {
    QString slotId;
    QString identity;
    // A slot that carries no binding (a receiver's card) is never a destination.
    bool bindable = true;
};

struct Reattach {
    repository::MoonlightBinding binding;
    // Where the pad is now, and what it is: the record is rewritten with both when they differ.
    QString slotId;
    QString identity;
};

inline std::vector<Reattach>
bindingsToReattach(const std::vector<repository::MoonlightBinding>& standing,
                   const std::vector<PresentPad>& present,
                   const QSet<QString>& moonlightBoundSlotIds,
                   const QSet<QString>& satelliteBoundSlotIds, const QSet<QString>& triedSlotIds) {
    std::vector<Reattach> out;
    std::vector<bool> matched(standing.size(), false);
    QSet<QString> claimed;

    const auto claim = [&](std::size_t index, const PresentPad& pad) {
        matched[index] = true;
        claimed.insert(pad.slotId);
        const bool drivesNothing = !moonlightBoundSlotIds.contains(pad.slotId);
        const bool slotIsFree = !satelliteBoundSlotIds.contains(pad.slotId);
        const bool notTriedYet = !triedSlotIds.contains(pad.slotId);
        if (drivesNothing && slotIsFree && notTriedYet) {
            out.push_back({standing[index], pad.slotId, pad.identity});
        }
    };

    // Pass 1: pads already met and bound in this run keep the record under their current slot id
    // first, so an unmatched record of the same identity cannot claim an already-bound pad.
    for (std::size_t i = 0; i < standing.size(); ++i) {
        const auto& binding = standing[i];
        for (const auto& candidate : present) {
            if (!candidate.bindable || claimed.contains(candidate.slotId) ||
                !moonlightBoundSlotIds.contains(candidate.slotId)) {
                continue;
            }
            if (candidate.slotId != binding.slotId) { continue; }
            if (!binding.padIdentity.isEmpty() && candidate.identity != binding.padIdentity) {
                continue;
            }
            claim(i, candidate);
            break;
        }
    }

    // Pass 2: records that name a pad take their pad before legacy slot-only records can.
    for (std::size_t i = 0; i < standing.size(); ++i) {
        if (matched[i] || standing[i].padIdentity.isEmpty()) { continue; }
        const auto& binding = standing[i];
        for (const auto& candidate : present) {
            if (!candidate.bindable || claimed.contains(candidate.slotId)) { continue; }
            if (candidate.identity == binding.padIdentity) {
                claim(i, candidate);
                break;
            }
        }
    }

    // Pass 3: legacy slot-only records take an unclaimed pad on their old slot id.
    for (std::size_t i = 0; i < standing.size(); ++i) {
        if (matched[i] || !standing[i].padIdentity.isEmpty()) { continue; }
        const auto& binding = standing[i];
        for (const auto& candidate : present) {
            if (!candidate.bindable || claimed.contains(candidate.slotId)) { continue; }
            if (candidate.slotId == binding.slotId) {
                claim(i, candidate);
                break;
            }
        }
    }

    return out;
}

} // namespace dish::source::moon
