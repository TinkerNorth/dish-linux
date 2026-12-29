// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The once-per-Live-stretch edge detector behind catalog prewarming (the
// android CatalogPrewarmer rule): fetch a satellite's catalog when its link
// enters Live, and again only after the link has dropped and come back.
// Pure Qt-free C++20.

#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace dish::reducer {

// One row per known satellite link: (satellite id, link is Live right now).
using CatalogLink = std::pair<std::string, bool>;

// Returns the ids to warm NOW, updating `warmed` in place.
inline std::vector<std::string> catalogPrewarmTargets(const std::vector<CatalogLink>& links,
                                                      std::set<std::string>& warmed) {
    std::set<std::string> liveNow;
    for (const auto& [id, live] : links) {
        if (live) { liveNow.insert(id); }
    }
    for (auto it = warmed.begin(); it != warmed.end();) {
        if (liveNow.count(*it) == 0) {
            it = warmed.erase(it);
        } else {
            ++it;
        }
    }
    std::vector<std::string> out;
    for (const auto& id : liveNow) {
        if (warmed.insert(id).second) { out.push_back(id); }
    }
    return out;
}

} // namespace dish::reducer
