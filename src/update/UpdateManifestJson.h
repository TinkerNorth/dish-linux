// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Qt JSON/URL parser for latest.json (schema 1), delegating semantic validation
// to pure core/update/UpdateManifest.h.

#pragma once

#include "core/update/UpdateManifest.h"

#include <QByteArray>

#include <variant>

namespace dish::update {

// Unknown extra fields are ignored (additive-only policy for schema 1).
std::variant<UpdateManifest, ManifestError> parseUpdateManifestJson(const QByteArray& body);

} // namespace dish::update
