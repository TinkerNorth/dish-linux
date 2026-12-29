// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// "Which pads ride this connection, and as what?" — the manifest a Forget
// confirm has to show before it drops them. Pure Qt-free C++20.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

struct CarriedPadSlotFact {
    std::string id;
    std::string name;
    std::optional<std::string> boundConnectionId;
    std::string emulateName;
};

struct CarriedPadFact {
    std::string slotId;
    std::string name;
    std::string emulateName; // "" when the catalog offers no name for the type
};

// Empty for an empty id, so a caller with no selection needs no special case.
inline std::vector<CarriedPadFact> carriedPadFacts(const std::vector<CarriedPadSlotFact>& slotList,
                                                   std::string_view connectionId) {
    std::vector<CarriedPadFact> out;
    if (connectionId.empty()) { return out; }
    for (const auto& slot : slotList) {
        if (slot.boundConnectionId.has_value() && *slot.boundConnectionId == connectionId) {
            out.push_back(CarriedPadFact{slot.id, slot.name, slot.emulateName});
        }
    }
    return out;
}

// The 1-based position of `slotId` among the slots riding `connectionId`, or 0
// when it rides none.
inline int slotOrdinalOnConnectionFact(const std::vector<CarriedPadSlotFact>& slotList,
                                       std::string_view slotId, std::string_view connectionId) {
    if (connectionId.empty()) { return 0; }
    int ordinal = 0;
    for (const auto& slot : slotList) {
        if (!slot.boundConnectionId.has_value() || *slot.boundConnectionId != connectionId) {
            continue;
        }
        ++ordinal;
        if (slot.id == slotId) { return ordinal; }
    }
    return 0;
}

} // namespace dish::reducer
