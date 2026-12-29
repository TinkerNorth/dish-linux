// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The updater's ONE version grammar and ordering: strict MAJOR.MINOR.PATCH
// parsed to an int triple, compared as a tuple. Pure Qt-free C++20.

#pragma once

#include <optional>
#include <string_view>
#include <tuple>

namespace dish::update {

struct UpdateVersion {
    int major = 0;
    int minor = 0;
    int patch = 0;

    // Strict `^\d+\.\d+\.\d+$`. Rejects anything else: empty parts, signs,
    // spaces, prefixes, suffixes, or a component that overflows int.
    static std::optional<UpdateVersion> parse(std::string_view text);

    bool operator==(const UpdateVersion& o) const {
        return std::tie(major, minor, patch) == std::tie(o.major, o.minor, o.patch);
    }
    bool operator!=(const UpdateVersion& o) const { return !(*this == o); }
    bool operator<(const UpdateVersion& o) const {
        return std::tie(major, minor, patch) < std::tie(o.major, o.minor, o.patch);
    }
    bool operator<=(const UpdateVersion& o) const { return !(o < *this); }
    bool operator>(const UpdateVersion& o) const { return o < *this; }
    bool operator>=(const UpdateVersion& o) const { return !(*this < o); }
};

bool isValidVersion(std::string_view text);

// -1 / 0 / +1 when both sides parse; nullopt when either is malformed.
std::optional<int> compareVersions(std::string_view a, std::string_view b);

// True iff BOTH parse and candidate > baseline.
bool isStrictlyNewer(std::string_view candidate, std::string_view baseline);

} // namespace dish::update
