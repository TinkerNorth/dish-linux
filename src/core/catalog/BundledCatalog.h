// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Offline per-slug capability sets for the controller types this client ships
// art and translations for: the fallback before any server catalog is fetched,
// and the feature source LegacyCatalogTranslator rebuilds legacy catalogs from.
// Unknown slugs return nullopt so a richer remote type is never masked by a stale
// bundled guess. Pure Qt-free C++20.

#pragma once

#include "core/model/Protocol.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

namespace dish::catalog {

// The bundled type slugs, in wire-id order (proto::kControllerType*).
inline constexpr std::string_view kSlugXbox360 = "xbox360";
inline constexpr std::string_view kSlugDs4 = "ds4";
inline constexpr std::string_view kSlugDualSense = "dualsense";
inline constexpr std::string_view kSlugSwitchPro = "switchpro";
inline constexpr std::string_view kSlugDualSenseEdge = "dualsenseedge";

// Catalog feature-slug vocabulary (protocol constants, never localized).
inline constexpr std::string_view kFeatureAnalogTriggers = "analogTriggers";
inline constexpr std::string_view kFeatureRumble = "rumble";
inline constexpr std::string_view kFeatureMotion = "motion";
inline constexpr std::string_view kFeatureLightbar = "lightbar";
inline constexpr std::string_view kFeatureTouchpad = "touchpad";
// Controller audio (protocol 2). Deliberately NOT in knownFeatureSlugs():
// that list is the protocol-1 vocabulary, and the audio slugs follow the
// trigger-effects precedent of a whitelist of their own. The capability
// solver's type layer reads these two directly.
inline constexpr std::string_view kFeatureMic = "mic";
inline constexpr std::string_view kFeatureSpeaker = "speaker";
// Protocol 3: the DualSense's HD-haptics lanes.
inline constexpr std::string_view kFeatureHapticAudio = "hapticAudio";
// Protocol 4: the INPUT extended buttons the type renders (the Edge's four paddles).
inline constexpr std::string_view kFeatureExtendedButtons = "extendedButtons";
// The protocol-2 feedback surfaces a live catalog reports per type.
inline constexpr std::string_view kFeatureTriggerEffects = "triggerEffects";
inline constexpr std::string_view kFeaturePlayerLeds = "playerLeds";

// The catalog's hostFeatures slug for touchpad-driven host mouse control.
inline constexpr std::string_view kHostFeatureMouseControl = "mouseControl";

inline bool containsFeatureSlug(const std::vector<std::string_view>& slugs, std::string_view slug) {
    return std::find(slugs.cbegin(), slugs.cend(), slug) != slugs.cend();
}

// The `known` whitelist reducer::isFeatureOffered gates on.
inline std::vector<std::string_view> knownFeatureSlugs() {
    return {kFeatureRumble, kFeatureAnalogTriggers, kFeatureMotion, kFeatureLightbar,
            kFeatureTouchpad};
}

// The whitelist for the solver's audio type-layer reads.
inline std::vector<std::string_view> audioFeatureSlugs() {
    return {kFeatureMic, kFeatureSpeaker, kFeatureHapticAudio};
}

// The same for the solver's feedback type-layer reads.
inline std::vector<std::string_view> feedbackFeatureSlugs() {
    return {kFeatureTriggerEffects, kFeaturePlayerLeds};
}

// The DualSense's features over the floor every type shares.
inline std::vector<std::string_view> dualSenseFeatureSlugs(std::vector<std::string_view> base) {
    base.insert(base.end(), {kFeatureMotion, kFeatureTouchpad, kFeatureLightbar, kFeatureMic,
                             kFeatureSpeaker, kFeatureHapticAudio});
    return base;
}

inline std::optional<std::vector<std::string_view>> typeFeatureSlugs(std::string_view slug) {
    std::vector<std::string_view> base{kFeatureAnalogTriggers, kFeatureRumble};
    if (slug == kSlugXbox360) { return base; }
    if (slug == kSlugDs4) {
        base.insert(base.end(), {kFeatureMotion, kFeatureTouchpad, kFeatureLightbar, kFeatureMic,
                                 kFeatureSpeaker});
        return base;
    }
    if (slug == kSlugDualSense) { return dualSenseFeatureSlugs(std::move(base)); }
    // The Edge is the DualSense with the four paddles.
    if (slug == kSlugDualSenseEdge) {
        auto out = dualSenseFeatureSlugs(std::move(base));
        out.push_back(kFeatureExtendedButtons);
        return out;
    }
    if (slug == kSlugSwitchPro) {
        base.push_back(kFeatureMotion);
        return base;
    }
    return std::nullopt;
}

// An id outside the bundled range degrades to the xbox360 set, the least-capable baseline.
inline std::vector<std::string_view> typeFeatureSlugsById(int typeId) {
    const std::vector<std::string_view> floor =
        typeFeatureSlugs(kSlugXbox360).value_or(std::vector<std::string_view>{});
    switch (typeId) {
    case proto::kControllerTypePlayStation:
        return typeFeatureSlugs(kSlugDs4).value_or(floor);
    case proto::kControllerTypeDualSense:
        return typeFeatureSlugs(kSlugDualSense).value_or(floor);
    case proto::kControllerTypeSwitchPro:
        return typeFeatureSlugs(kSlugSwitchPro).value_or(floor);
    case proto::kControllerTypeDualSenseEdge:
        return typeFeatureSlugs(kSlugDualSenseEdge).value_or(floor);
    default:
        return floor;
    }
}

} // namespace dish::catalog
