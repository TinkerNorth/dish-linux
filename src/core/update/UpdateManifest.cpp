// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/update/UpdateManifest.h"

namespace dish::update {

std::variant<UpdateManifest, ManifestError> validateManifest(UpdateManifest candidate) {
    if (candidate.schema != 1) { return ManifestError::UnsupportedSchema; }
    if (candidate.product != "dish-linux") { return ManifestError::WrongProduct; }
    if (candidate.channel != "stable") { return ManifestError::WrongChannel; }
    if (!isValidVersion(candidate.version)) { return ManifestError::BadVersion; }
    if (!isValidVersion(candidate.minimumSupportedVersion) ||
        isStrictlyNewer(candidate.minimumSupportedVersion, candidate.version)) {
        return ManifestError::BadMinimum;
    }
    return candidate;
}

} // namespace dish::update
