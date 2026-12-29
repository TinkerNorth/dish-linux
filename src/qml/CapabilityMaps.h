// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QVariant projections for the capability matrix, canonical 12-row
// Dish 1.0 capability table, and pickable emulated controller types.

#pragma once

#include "Models/Models.h"
#include "composer/CatalogComposer.h"
#include "core/reducer/CapabilitySolver.h"
#include "core/reducer/HostAudioVerdict.h"
#include "qml/ControllerCardMaps.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QVariantList>

#include <optional>

namespace dish::qml {

struct CapabilitySolveContext {
    const models::ControllerSlot* slot = nullptr;
    SlotHardwareRoutes hwRoutes;
    bool globalMotionOn = true;
    bool globalRumbleOn = true;
    bool globalTouchpadOn = true;
    bool globalLightbarOn = true;
    bool userLightbarOn = true;
    QString hostKind;
    QString hostId;
    QString desiredPath;
    int type = 0;
    bool motionOn = true;
    bool rumbleOn = true;
    int touchpadMode = 0;
    bool micOn = true;
    bool speakerOn = true;
    bool hostCatalogResolved = false;
    QHash<QString, models::CatalogHostFeatureDto> hostFeatures;
    reducer::HostAudioVerdict hostAudio;
    std::optional<models::CatalogTypeDto> catalogType;
};

QVariantList projectCapabilityRows(const CapabilitySolveContext& ctx, bool canonical);

QVariantList projectPickableTypeRows(const QList<composer::PickableType>& types);

QVariantList projectTypeFeatureSummary(const std::optional<models::CatalogTypeDto>& typeDto);

} // namespace dish::qml
