// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the satellite's catalog decides about a bound slot's touchpad: whether
// the type renders the DS4 pad, whether the host advertises mouse control, and
// so the touchpadMode the descriptor declares. Pure Qt-free C++20.

#pragma once

#include "core/catalog/BundledCatalog.h"
#include "core/catalog/CatalogTypes.h"
#include "core/reducer/TouchpadModeResolve.h"
#include "core/reducer/TrackpadPickResolve.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace dish::reducer {

inline bool typeOffersTouchpadDs4(const catalog::CatalogTypeFact& type) {
    const auto it = type.features.find(std::string(catalog::kFeatureTouchpad));
    if (it == type.features.end()) { return false; }
    return typeOffersDs4Touchpad(it->second.supported, it->second.modes);
}

inline bool catalogTypeOffersTouchpadDs4(const catalog::CatalogFact& catalog, int typeId) {
    const auto& types = catalog.controllerTypes;
    const auto it = std::find_if(types.cbegin(), types.cend(),
                                 [typeId](const auto& type) { return type.id == typeId; });
    return it != types.cend() && typeOffersTouchpadDs4(*it);
}

inline bool bundledTypeOffersTouchpadDs4(int typeId) {
    return catalog::containsFeatureSlug(catalog::typeFeatureSlugsById(typeId),
                                        catalog::kFeatureTouchpad);
}

inline bool hostAdvertisesMouseControl(
    const std::unordered_map<std::string, catalog::CatalogHostFeatureFact>& hostFeatures) {
    const auto it = hostFeatures.find(std::string(catalog::kHostFeatureMouseControl));
    return it != hostFeatures.end() && it->second.supported;
}

inline bool boundTypeOffersTouchpadDs4Fact(int typeId,
                                           const std::optional<catalog::CatalogFact>& catalog) {
    return catalog.has_value() ? catalogTypeOffersTouchpadDs4(*catalog, typeId)
                               : bundledTypeOffersTouchpadDs4(typeId);
}

inline std::uint8_t declaredTouchpadModeFact(const std::optional<std::string>& storedPick,
                                             bool padHasTouchpad, int typeId,
                                             const std::optional<catalog::CatalogFact>& catalog) {
    const std::string pick = touchpadPickOrDefault(storedPick);
    const bool typeOffersDs4 = boundTypeOffersTouchpadDs4Fact(typeId, catalog);
    const bool hostAdvertisesMouse =
        catalog.has_value() && hostAdvertisesMouseControl(catalog->hostFeatures);
    return resolveTouchpadMode(pick, padHasTouchpad, typeOffersDs4,
                               mouseModeAvailable(hostAdvertisesMouse));
}

inline bool
boundHostAdvertisesMouseControlFact(const std::optional<catalog::CatalogFact>& catalog) {
    return catalog.has_value() && hostAdvertisesMouseControl(catalog->hostFeatures);
}

inline TrackpadPick boundTrackpadPickFact(const std::optional<std::string>& storedPick,
                                          SteamTrackpads model, int typeId,
                                          const std::optional<catalog::CatalogFact>& catalog) {
    const bool typeOffersDs4 = boundTypeOffersTouchpadDs4Fact(typeId, catalog);
    return effectiveTrackpadPick(storedPick, model, typeOffersDs4,
                                 mouseModeAvailable(boundHostAdvertisesMouseControlFact(catalog)));
}

inline std::uint8_t
declaredSteamTouchpadModeFact(const std::optional<std::string>& storedPick, SteamTrackpads model,
                              int typeId, const std::optional<catalog::CatalogFact>& catalog) {
    return wireModeForTrackpadPick(boundTrackpadPickFact(storedPick, model, typeId, catalog));
}

} // namespace dish::reducer
