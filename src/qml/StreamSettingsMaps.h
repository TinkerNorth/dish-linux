// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QVariantMap projections and patch parsers for the 4-tier D-103 /
// D-110 stream settings cascade (Global -> Per-PC -> Per-Game -> Live session).

#pragma once

#include "composer/AudioVideoSettingsController.h"
#include "core/screen/StreamQuickSettings.h"

#include <QString>
#include <QVariantMap>

#include <optional>

namespace dish::qml {

QVariantMap streamSettingsToVariantMap(const dish::screen::StreamQuickSettings& s);

QVariantMap provenanceToVariantMap(const dish::screen::StreamFieldProvenance& p);

QVariantMap overrideCustomFieldsMap(const std::optional<dish::screen::StreamSettingsOverride>& ov);

void applyMapToGlobalSettings(dish::screen::StreamQuickSettings& s, const QVariantMap& map);

dish::screen::StreamSettingsOverride applyPatchToOverride(dish::screen::StreamSettingsOverride ov,
                                                          const QVariantMap& map);

QVariantMap hostStreamCapabilitiesToMap(const composer::HostStreamCapabilitiesView& caps);

QVariantMap allowedStreamOptionsMap(const dish::screen::DisplayProbeSnapshot& display,
                                    const QVariantMap& hostCaps,
                                    dish::screen::DisplayStrategyPreference strategy);

void attachResolvedBitrateMeta(QVariantMap& m, const dish::screen::ResolvedStreamSettings& r);

QVariantMap displayCapabilitiesToMap(const dish::screen::DisplayProbeSnapshot& display,
                                     const QString& autoSummary);

} // namespace dish::qml
