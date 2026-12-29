// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which discovered satellites the Connections page's FOUND card offers.
// Pure Qt-free C++20.

#pragma once

#include <string>
#include <unordered_set>
#include <vector>

namespace dish::reducer {

// Returns indices of discovered server ids that do not appear in connectionRowIds,
// preserving scan order.
inline std::vector<std::size_t>
indicesVisibleInFound(const std::vector<std::string>& discoveredIds,
                      const std::unordered_set<std::string>& connectionRowIds) {
    std::vector<std::size_t> visible;
    visible.reserve(discoveredIds.size());
    for (std::size_t i = 0; i < discoveredIds.size(); ++i) {
        if (connectionRowIds.find(discoveredIds[i]) == connectionRowIds.end()) {
            visible.push_back(i);
        }
    }
    return visible;
}

} // namespace dish::reducer
