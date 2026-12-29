// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/CapabilityMaps.h"

#include "Models/CatalogAdapters.h"
#include "core/catalog/BundledCatalog.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/reducer/CatalogFeatureGate.h"

#include <QVariantMap>

#include <cstdint>
#include <utility>

namespace dish::qml {

namespace {

QString capFeatureToken(reducer::CapFeature f) {
    switch (f) {
    case reducer::CapFeature::Gamepad:
        return QStringLiteral("gamepad");
    case reducer::CapFeature::Triggers:
        return QStringLiteral("triggers");
    case reducer::CapFeature::Motion:
        return QStringLiteral("motion");
    case reducer::CapFeature::Touchpad:
        return QStringLiteral("touchpad");
    case reducer::CapFeature::Mouse:
        return QStringLiteral("mouse");
    case reducer::CapFeature::Rumble:
        return QStringLiteral("rumble");
    case reducer::CapFeature::Lightbar:
        return QStringLiteral("lightbar");
    case reducer::CapFeature::TriggerEffects:
        return QStringLiteral("triggerEffects");
    case reducer::CapFeature::PlayerLeds:
        return QStringLiteral("playerLeds");
    case reducer::CapFeature::Mic:
        return QStringLiteral("mic");
    case reducer::CapFeature::Speaker:
        return QStringLiteral("speaker");
    case reducer::CapFeature::TriggerRumble:
        return QStringLiteral("triggerRumble");
    case reducer::CapFeature::ExtendedButtons:
        return QStringLiteral("extendedButtons");
    case reducer::CapFeature::MicLed:
        return QStringLiteral("micLed");
    case reducer::CapFeature::HapticAudio:
        return QStringLiteral("hapticAudio");
    }
    return {};
}

QString capVerdictToken(reducer::CapVerdict v) {
    switch (v) {
    case reducer::CapVerdict::Available:
        return QStringLiteral("available");
    case reducer::CapVerdict::Unavailable:
        return QStringLiteral("unavailable");
    case reducer::CapVerdict::Pending:
        return QStringLiteral("pending");
    case reducer::CapVerdict::Off:
        return QStringLiteral("off");
    }
    return {};
}

QString capLayerToken(reducer::CapLayer l) {
    switch (l) {
    case reducer::CapLayer::Input:
        return QStringLiteral("input");
    case reducer::CapLayer::Link:
        return QStringLiteral("link");
    case reducer::CapLayer::Type:
        return QStringLiteral("type");
    case reducer::CapLayer::Host:
        return QStringLiteral("host");
    }
    return {};
}

void populateSlotCapabilityInputs(reducer::CapabilityInputs& in,
                                  const CapabilitySolveContext& ctx) {
    in.linkRoutesMouse = reducer::kClientRoutesTouchpadAsMouse;
    if (ctx.slot != nullptr) {
        in.padMotion = ctx.slot->capabilities.hasMotion;
        in.padTouchpad = ctx.slot->capabilities.hasTouchpad;
        in.padLightbar = ctx.slot->capabilities.hasLightbar;
        in.padRumble = ctx.slot->capabilities.hasRumble;
        in.padTriggerRumble = ctx.hwRoutes.hw.hasTriggerRumble;
        in.padTriggerEffects = ctx.hwRoutes.hw.hasTriggerEffects;
        in.padPlayerLeds = ctx.hwRoutes.hw.hasPlayerLeds;
        in.padExtendedButtons = ctx.hwRoutes.hw.hasExtendedButtons;
        in.padMicLed = ctx.hwRoutes.hw.hasMicLed;
        in.linkStandardEffects = ctx.hwRoutes.hw.sdlEffects;
        in.padMic = ctx.hwRoutes.hasMicRoute;
        in.padSpeaker = ctx.hwRoutes.hasSpeakerRoute;
        in.padHapticAudio = ctx.hwRoutes.hasHapticRoute;
        in.linkUsb = !ctx.slot->bluetooth;
        in.padClaimable = ctx.slot->pathSupported;
        in.linkDirect =
            in.linkUsb && ctx.slot->pathSupported && ctx.desiredPath == QLatin1String("direct");
    }
    in.globalMotionOn = ctx.globalMotionOn;
    in.globalRumbleOn = ctx.globalRumbleOn;
    in.globalTouchpadOn = ctx.globalTouchpadOn;
    in.globalLightbarOn = ctx.globalLightbarOn;
    in.userLightbarOn = ctx.userLightbarOn;
}

void populateSatelliteHostAndTypeInputs(reducer::CapabilityInputs& in,
                                        const CapabilitySolveContext& ctx) {
    in.hostResolved = ctx.hostKind == QLatin1String("bluetooth") ? !ctx.hostId.isEmpty()
                                                                 : ctx.hostCatalogResolved;
    if (!in.hostIsBluetooth && in.hostResolved) {
        in.hostMouseControl = reducer::hostAdvertisesMouseControl(ctx.hostFeatures);
        const auto rumble = ctx.hostFeatures.constFind(catalog::toQString(catalog::kFeatureRumble));
        in.hostRumble = rumble == ctx.hostFeatures.constEnd() ? true : rumble->supported;
    }
    if (!in.hostIsBluetooth) {
        in.hostMic = ctx.hostAudio.mic;
        in.hostSpeaker = ctx.hostAudio.speaker;
        in.hostHapticAudio = ctx.hostAudio.hapticAudio;
    }
    if (ctx.catalogType.has_value()) {
        const auto known = catalog::knownFeatureSlugs();
        in.typeResolved = true;
        in.typeMotion = reducer::isFeatureOffered(*ctx.catalogType, catalog::kFeatureMotion, known);
        in.typeTouchpad = reducer::typeOffersTouchpadDs4(*ctx.catalogType);
        in.typeRumble = reducer::isFeatureOffered(*ctx.catalogType, catalog::kFeatureRumble, known);
        in.typeTriggerRumble = ctx.type == proto::kControllerTypeXbox;
        in.typeLightbar =
            reducer::isFeatureOffered(*ctx.catalogType, catalog::kFeatureLightbar, known);
        const auto audioSlugs = catalog::audioFeatureSlugs();
        in.typeMic = reducer::isFeatureOffered(*ctx.catalogType, catalog::kFeatureMic, audioSlugs);
        in.typeSpeaker =
            reducer::isFeatureOffered(*ctx.catalogType, catalog::kFeatureSpeaker, audioSlugs);
        in.typeMicLed = ctx.type == proto::kControllerTypeDualSense ||
                        ctx.type == proto::kControllerTypeDualSenseEdge;
        in.typeHapticAudio = ctx.type == proto::kControllerTypeDualSense ||
                             ctx.type == proto::kControllerTypeDualSenseEdge;
        in.typeExtendedButtons = ctx.type == proto::kControllerTypeDualSenseEdge;
        const auto feedbackSlugs = catalog::feedbackFeatureSlugs();
        in.typeTriggerEffects = reducer::isFeatureOffered(
            *ctx.catalogType, catalog::kFeatureTriggerEffects, feedbackSlugs);
        in.typePlayerLeds =
            reducer::isFeatureOffered(*ctx.catalogType, catalog::kFeaturePlayerLeds, feedbackSlugs);
    }
}

QVariantList rowsToVariantList(const std::vector<reducer::CapabilityRow>& rows) {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(rows.size()));
    for (const auto& row : rows) {
        QVariantMap m;
        m[QStringLiteral("feature")] = capFeatureToken(row.feature);
        m[QStringLiteral("inOk")] = row.inOk;
        m[QStringLiteral("linkOk")] = row.linkOk;
        m[QStringLiteral("typeOk")] = row.typeOk;
        m[QStringLiteral("hostOk")] = row.hostOk;
        m[QStringLiteral("verdict")] = capVerdictToken(row.verdict);
        m[QStringLiteral("failingLayer")] = capLayerToken(row.failingLayer);
        m[QStringLiteral("hasFailingLayer")] = row.hasFailingLayer;
        out.append(m);
    }
    return out;
}

} // namespace

QVariantList projectCapabilityRows(const CapabilitySolveContext& ctx, bool canonical) {
    reducer::CapabilityInputs in;
    populateSlotCapabilityInputs(in, ctx);

    const bool hostIsBluetooth = ctx.hostKind == QLatin1String("bluetooth");
    const bool hostIsMoonlight = ctx.hostKind == QLatin1String("moonlight");
    in.hostIsBluetooth = hostIsBluetooth;

    if (hostIsMoonlight) {
        in.hostResolved = !ctx.hostId.isEmpty();
        in.hostMouseControl = true;
        in.hostRumble = true;
        if (canonical) { in.hostExtendedButtons = false; }
        const std::uint8_t resolved = moonlight::resolveControllerType(ctx.type, in.padMotion);
        const std::uint8_t ceiling = moonlight::typeCapabilityCeiling(resolved);
        in.typeResolved = true;
        in.typeMotion = (ceiling & moonproto::kCapGyro) != 0;
        in.typeTouchpad = (ceiling & moonproto::kCapTouchpad) != 0;
        in.typeRumble = (ceiling & moonproto::kCapRumble) != 0;
        if (canonical) { in.typeTriggerRumble = (ceiling & moonproto::kCapTriggerRumble) != 0; }
        in.typeLightbar = (ceiling & moonproto::kCapRgbLed) != 0;
    } else {
        populateSatelliteHostAndTypeInputs(in, ctx);
    }

    in.userMotionOn = ctx.motionOn;
    in.userRumbleOn = ctx.rumbleOn;
    in.userMicOn = ctx.micOn;
    in.userSpeakerOn = ctx.speakerOn;
    in.userTouchpadMode = ctx.touchpadMode;

    return rowsToVariantList(canonical ? reducer::solveCanonicalCapabilities(in)
                                       : reducer::solveCapabilities(in));
}

QVariantList projectPickableTypeRows(const QList<composer::PickableType>& types) {
    QVariantList out;
    out.reserve(types.size());
    for (const auto& t : types) {
        QVariantMap m;
        m[QStringLiteral("type")] = t.type;
        m[QStringLiteral("slug")] = t.slug;
        m[QStringLiteral("name")] = t.name;
        m[QStringLiteral("shortName")] = t.shortName;
        m[QStringLiteral("description")] = t.description;
        m[QStringLiteral("known")] = t.known;
        out.append(m);
    }
    return out;
}

QVariantList projectTypeFeatureSummary(const std::optional<models::CatalogTypeDto>& typeDto) {
    if (!typeDto.has_value()) { return {}; }
    const auto known = catalog::knownFeatureSlugs();
    const std::pair<const char*, bool> rows[] = {
        {"gamepad", true},
        {"triggers", true},
        {"motion", reducer::isFeatureOffered(*typeDto, catalog::kFeatureMotion, known)},
        {"touchpad", reducer::typeOffersTouchpadDs4(*typeDto)},
        {"mouse", true},
        {"rumble", reducer::isFeatureOffered(*typeDto, catalog::kFeatureRumble, known)},
        {"lightbar", reducer::isFeatureOffered(*typeDto, catalog::kFeatureLightbar, known)},
    };
    QVariantList out;
    for (const auto& [feature, supported] : rows) {
        QVariantMap m;
        m[QStringLiteral("feature")] = QString::fromLatin1(feature);
        m[QStringLiteral("supported")] = supported;
        out.append(m);
    }
    return out;
}

} // namespace dish::qml
