// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which connections a slot's bind picker offers, and which catalog controller
// types are pickable for it. Pure Qt-free C++20.

#pragma once

#include "core/catalog/CatalogTypes.h"
#include "core/model/Protocol.h"
#include "core/reducer/EmulateSeed.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

enum class PickerLinkState : std::uint8_t {
    Found,
    Stale,
    Saved,
    Ready,
    Connecting,
    Connected,
    Unstable,
};

struct PickerConnectionFact {
    std::string id;
    PickerLinkState live = PickerLinkState::Saved;
};

// Only a link that is usable right now: everything else would be a dead pick.
inline bool isAvailableForPicker(PickerLinkState live) {
    switch (live) {
    case PickerLinkState::Connected:
    case PickerLinkState::Unstable:
        return true;
    case PickerLinkState::Connecting:
    case PickerLinkState::Ready:
    case PickerLinkState::Found:
    case PickerLinkState::Saved:
    case PickerLinkState::Stale:
        return false;
    }
    return false;
}

// Returns indices of connections visible in the bind picker, preserving order.
inline std::vector<std::size_t>
indicesVisibleInPicker(const std::vector<PickerConnectionFact>& all,
                       const std::optional<std::string>& boundConnectionId) {
    std::vector<std::size_t> visible;
    visible.reserve(all.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        const bool bound = boundConnectionId.has_value() && all[i].id == *boundConnectionId;
        if (isAvailableForPicker(all[i].live) || bound) { visible.push_back(i); }
    }
    return visible;
}

inline bool isTypeOfferable(const catalog::CatalogTypeFact& type) {
    return !type.name.empty() || !type.shortName.empty();
}

inline int seedControllerTypeFact(std::optional<int> userOverride,
                                  const std::optional<catalog::CatalogFact>& catalog,
                                  std::string_view sdlTypeSlug, std::string_view vidPid) {
    if (userOverride) { return *userOverride; }
    if (catalog) {
        std::vector<catalog::CatalogTypeFact> offered;
        offered.reserve(catalog->controllerTypes.size());
        for (const auto& t : catalog->controllerTypes) {
            if (isTypeOfferable(t)) { offered.push_back(t); }
        }
        if (const auto match = seedFromEmulates(offered, sdlTypeSlug, vidPid)) { return *match; }
        if (!offered.empty()) { return offered.front().id; }
    }
    return proto::kControllerTypeXbox;
}

inline int seedControllerTypeFact(std::optional<int> userOverride,
                                  const std::optional<catalog::CatalogFact>& catalog) {
    return seedControllerTypeFact(userOverride, catalog, std::string_view{}, std::string_view{});
}

inline bool isFeatureOffered(const catalog::CatalogTypeFact& type, std::string_view featureSlug,
                             const std::vector<std::string_view>& known) {
    if (std::find(known.cbegin(), known.cend(), featureSlug) == known.cend()) { return false; }
    const auto it = type.features.find(std::string(featureSlug));
    return it != type.features.end() && it->second.supported;
}

} // namespace dish::reducer
