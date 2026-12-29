// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free C++20 catalog fact types consumed by core/catalog and
// core/reducer. Models/CatalogAdapters.h converts Qt DTOs at the boundary.

#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace dish::catalog {

struct CatalogFeatureFact {
    bool supported = false;
    std::vector<std::string> modes;
};

struct CatalogEmulatesFact {
    std::string sdlType;
    std::vector<std::string> usb;
};

struct CatalogTypeFact {
    int id = 0;
    std::string slug;
    std::string name;
    std::string shortName;
    std::unordered_map<std::string, CatalogFeatureFact> features;
    std::optional<CatalogEmulatesFact> emulates;
};

struct CatalogHostFeatureFact {
    bool supported = false;
};

struct CatalogFact {
    int catalogVersion = 0;
    std::vector<CatalogTypeFact> controllerTypes;
    std::unordered_map<std::string, CatalogHostFeatureFact> hostFeatures;
};

} // namespace dish::catalog
