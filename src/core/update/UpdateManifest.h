// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// latest.json (schema 1) pure C++20 model and semantic validation. Qt JSON /
// URL parsing lives in src/update/UpdateManifestJson.{h,cpp} (dish_io).

#pragma once

#include "core/update/UpdateVersion.h"

#include <cstdint>
#include <string>
#include <variant>

namespace dish::update {

// GitHub's Latest pointer; no api.github.com.
inline constexpr const char* kLatestManifestUrl =
    "https://github.com/TinkerNorth/dish-linux/releases/latest/download/latest.json";

// The body is size-checked BEFORE the JSON parse, because a captive portal's
// HTML splash can be arbitrarily large.
inline constexpr std::int64_t kManifestMaxBytes = std::int64_t{64} * 1024;

enum class ManifestError : std::uint8_t {
    Oversize,          // body > 64 KiB before parsing
    BadJson,           // unparseable, or the root is not an object (portal HTML)
    UnsupportedSchema, // schema != 1 (greater = newer client required)
    WrongProduct,      // product != "dish-linux"
    WrongChannel,      // channel != "stable"
    BadVersion,        // version not strict M.m.p
    BadMinimum,        // minimumSupportedVersion malformed or > version
};

struct UpdateManifest {
    int schema = 1;
    std::string product;
    std::string version;
    std::string channel;
    std::string publishedAt; // display only, NEVER ordering
    std::string minimumSupportedVersion;
    std::string releaseNotesUrl; // "" when absent or dropped (non-https / non-github.com)

    bool operator==(const UpdateManifest& o) const {
        return schema == o.schema && product == o.product && version == o.version &&
               channel == o.channel && publishedAt == o.publishedAt &&
               minimumSupportedVersion == o.minimumSupportedVersion &&
               releaseNotesUrl == o.releaseNotesUrl;
    }
    bool operator!=(const UpdateManifest& o) const { return !(*this == o); }
};

// Validates semantic invariants on a parsed manifest candidate (schema, product,
// channel, version grammar, minimumSupportedVersion <= version).
std::variant<UpdateManifest, ManifestError> validateManifest(UpdateManifest candidate);

} // namespace dish::update
