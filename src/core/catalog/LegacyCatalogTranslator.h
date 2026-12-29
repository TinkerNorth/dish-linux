// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Every catalog-version to canonical mapping, so the rest of the app stays
// version-agnostic. Pure Qt-free C++20 over CatalogFact; Models/CatalogAdapters.h
// bridges models::CatalogDto at the repository boundary.

#pragma once

#include "core/catalog/BundledCatalog.h"
#include "core/catalog/CatalogTypes.h"
#include "core/model/Protocol.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dish::catalog {

// The schema version this client is written against.
inline constexpr int kCatalogVersionCurrent = 2;

// v1 is the sole legacy schema: xbox360 + ds4 only, no emulates.
inline constexpr int kCatalogVersionLegacyV1 = 1;

namespace detail {

inline std::unordered_map<std::string, CatalogFeatureFact> legacyFeatures(std::string_view slug) {
    std::unordered_map<std::string, CatalogFeatureFact> out;
    const auto slugs = typeFeatureSlugs(slug);
    if (!slugs) { return out; }
    for (const std::string_view featureSlug : *slugs) {
        CatalogFeatureFact feature;
        feature.supported = true;
        if (featureSlug == kFeatureTouchpad) {
            // The resolver gates the touchpad on the "ds4" mode slug.
            feature.modes.emplace_back(proto::touchpadModeName(proto::kTouchpadModeDs4));
        }
        out.emplace(std::string(featureSlug), std::move(feature));
    }
    return out;
}

inline CatalogTypeFact legacyType(int id, std::string_view slug, std::string_view name,
                                  std::string_view shortName) {
    CatalogTypeFact type;
    type.id = id;
    type.slug = std::string(slug);
    type.name = std::string(name);
    type.shortName = std::string(shortName);
    type.features = legacyFeatures(slug);
    return type;
}

inline std::vector<CatalogTypeFact> legacyV1Types() {
    return {
        legacyType(proto::kControllerTypeXbox, kSlugXbox360, "Xbox 360 Controller", "Xbox"),
        legacyType(proto::kControllerTypePlayStation, kSlugDs4, "DualShock 4", "PlayStation"),
    };
}

} // namespace detail

// Deliberately >= rather than per-version cases: a newer-than-current catalog is
// additive within protocolVersion 1 and must pass through for forward-compat.
inline CatalogFact normalizeCatalogFact(const CatalogFact& fetched) {
    if (fetched.catalogVersion >= kCatalogVersionCurrent) { return fetched; }
    CatalogFact out = fetched;
    out.catalogVersion = kCatalogVersionLegacyV1;
    out.controllerTypes = detail::legacyV1Types();
    return out;
}

} // namespace dish::catalog
