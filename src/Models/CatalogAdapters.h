// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Thin Qt-DTO <-> pure core/catalog & core/reducer bridges living in Layer 2
// (dish_io) so src/core/ remains 100% Qt-free while upper layers and tests can
// pass Qt Models DTOs directly.

#pragma once

#include "Models/Models.h"
#include "core/catalog/BundledCatalog.h"
#include "core/catalog/CatalogTypes.h"
#include "core/catalog/LegacyCatalogTranslator.h"
#include "core/reducer/CarriedPads.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/EmulateSeed.h"
#include "core/reducer/FoundVisibility.h"
#include "core/reducer/HostAudioVerdict.h"
#include "core/reducer/PickerVisibility.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dish::catalog {

inline QString toQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

inline QStringList toQStringList(const std::vector<std::string_view>& list) {
    QStringList out;
    out.reserve(static_cast<qsizetype>(list.size()));
    for (const std::string_view sv : list) { out.append(toQString(sv)); }
    return out;
}

inline CatalogFeatureFact toFeatureFact(const models::CatalogFeatureDto& dto) {
    CatalogFeatureFact f;
    f.supported = dto.supported;
    f.modes.reserve(static_cast<std::size_t>(dto.modes.size()));
    for (const auto& m : dto.modes) { f.modes.push_back(m.toStdString()); }
    return f;
}

inline CatalogTypeFact toTypeFact(const models::CatalogTypeDto& dto) {
    CatalogTypeFact f;
    f.id = dto.id;
    f.slug = dto.slug.toStdString();
    f.name = dto.name.toStdString();
    f.shortName = dto.shortName.toStdString();
    for (auto it = dto.features.cbegin(); it != dto.features.cend(); ++it) {
        f.features.emplace(it.key().toStdString(), toFeatureFact(it.value()));
    }
    if (dto.emulates.has_value()) {
        CatalogEmulatesFact em;
        em.sdlType = dto.emulates->sdlType.toStdString();
        em.usb.reserve(static_cast<std::size_t>(dto.emulates->usb.size()));
        for (const auto& u : dto.emulates->usb) { em.usb.push_back(u.toStdString()); }
        f.emulates = std::move(em);
    }
    return f;
}

inline CatalogFact toCatalogFact(const models::CatalogDto& dto) {
    CatalogFact f;
    f.catalogVersion = dto.catalogVersion;
    f.controllerTypes.reserve(static_cast<std::size_t>(dto.controllerTypes.size()));
    for (const auto& t : dto.controllerTypes) { f.controllerTypes.push_back(toTypeFact(t)); }
    for (auto it = dto.hostFeatures.cbegin(); it != dto.hostFeatures.cend(); ++it) {
        f.hostFeatures.emplace(it.key().toStdString(),
                               CatalogHostFeatureFact{it.value().supported});
    }
    return f;
}

inline std::optional<CatalogFact> toCatalogFactOpt(const std::optional<models::CatalogDto>& dto) {
    if (!dto.has_value()) { return std::nullopt; }
    return toCatalogFact(*dto);
}

inline models::CatalogTypeDto fromTypeFact(const CatalogTypeFact& fact) {
    models::CatalogTypeDto dto;
    dto.id = fact.id;
    dto.slug = QString::fromStdString(fact.slug);
    dto.name = QString::fromStdString(fact.name);
    dto.shortName = QString::fromStdString(fact.shortName);
    for (const auto& [k, v] : fact.features) {
        models::CatalogFeatureDto fd;
        fd.supported = v.supported;
        for (const auto& m : v.modes) { fd.modes.append(QString::fromStdString(m)); }
        dto.features.insert(QString::fromStdString(k), std::move(fd));
    }
    return dto;
}

inline models::CatalogDto normalizeCatalog(const models::CatalogDto& fetched) {
    if (fetched.catalogVersion >= kCatalogVersionCurrent) { return fetched; }
    models::CatalogDto out = fetched;
    out.catalogVersion = kCatalogVersionLegacyV1;
    out.controllerTypes.clear();
    const auto legacyTypes = detail::legacyV1Types();
    out.controllerTypes.reserve(static_cast<qsizetype>(legacyTypes.size()));
    for (const auto& t : legacyTypes) { out.controllerTypes.append(fromTypeFact(t)); }
    return out;
}

} // namespace dish::catalog

namespace dish::reducer {

struct CarriedPad {
    QString slotId;
    QString name;
    QString emulateName;
};

inline std::vector<CarriedPadSlotFact>
toCarriedSlotFacts(const QList<models::ControllerSlot>& slotList) {
    std::vector<CarriedPadSlotFact> facts;
    facts.reserve(static_cast<std::size_t>(slotList.size()));
    for (const auto& slot : slotList) {
        CarriedPadSlotFact f;
        f.id = slot.id.toStdString();
        f.name = slot.name.toStdString();
        if (slot.boundConnectionId.has_value()) {
            f.boundConnectionId = slot.boundConnectionId->toStdString();
        }
        f.emulateName = slot.emulateName.toStdString();
        facts.push_back(std::move(f));
    }
    return facts;
}

inline QList<CarriedPad> carriedPads(const QList<models::ControllerSlot>& slotList,
                                     const QString& connectionId) {
    const auto facts = carriedPadFacts(toCarriedSlotFacts(slotList), connectionId.toStdString());
    QList<CarriedPad> out;
    out.reserve(static_cast<qsizetype>(facts.size()));
    for (const auto& f : facts) {
        out.append(CarriedPad{QString::fromStdString(f.slotId), QString::fromStdString(f.name),
                              QString::fromStdString(f.emulateName)});
    }
    return out;
}

inline int slotOrdinalOnConnection(const QList<models::ControllerSlot>& slotList,
                                   const QString& slotId, const QString& connectionId) {
    return slotOrdinalOnConnectionFact(toCarriedSlotFacts(slotList), slotId.toStdString(),
                                       connectionId.toStdString());
}

inline bool typeOffersTouchpadDs4(const models::CatalogTypeDto& type) {
    return typeOffersTouchpadDs4(catalog::toTypeFact(type));
}

inline bool catalogTypeOffersTouchpadDs4(const models::CatalogDto& catalog, int typeId) {
    return catalogTypeOffersTouchpadDs4(catalog::toCatalogFact(catalog), typeId);
}

inline bool
hostAdvertisesMouseControl(const QHash<QString, models::CatalogHostFeatureDto>& hostFeatures) {
    const auto it = hostFeatures.constFind(catalog::toQString(catalog::kHostFeatureMouseControl));
    return it != hostFeatures.constEnd() && it->supported;
}

inline bool boundTypeOffersTouchpadDs4(int typeId,
                                       const std::optional<models::CatalogDto>& catalog) {
    return boundTypeOffersTouchpadDs4Fact(typeId, catalog::toCatalogFactOpt(catalog));
}

inline std::uint8_t declaredTouchpadMode(const std::optional<std::string>& storedPick,
                                         bool padHasTouchpad, int typeId,
                                         const std::optional<models::CatalogDto>& catalog) {
    return declaredTouchpadModeFact(storedPick, padHasTouchpad, typeId,
                                    catalog::toCatalogFactOpt(catalog));
}

inline bool boundHostAdvertisesMouseControl(const std::optional<models::CatalogDto>& catalog) {
    return boundHostAdvertisesMouseControlFact(catalog::toCatalogFactOpt(catalog));
}

inline TrackpadPick boundTrackpadPick(const std::optional<std::string>& storedPick,
                                      SteamTrackpads model, int typeId,
                                      const std::optional<models::CatalogDto>& catalog) {
    return boundTrackpadPickFact(storedPick, model, typeId, catalog::toCatalogFactOpt(catalog));
}

inline std::uint8_t declaredSteamTouchpadMode(const std::optional<std::string>& storedPick,
                                              SteamTrackpads model, int typeId,
                                              const std::optional<models::CatalogDto>& catalog) {
    return declaredSteamTouchpadModeFact(storedPick, model, typeId,
                                         catalog::toCatalogFactOpt(catalog));
}

inline PickerLinkState toPickerLinkState(models::LinkState live) {
    switch (live) {
    case models::LinkState::Found:
        return PickerLinkState::Found;
    case models::LinkState::Stale:
        return PickerLinkState::Stale;
    case models::LinkState::Saved:
        return PickerLinkState::Saved;
    case models::LinkState::Ready:
        return PickerLinkState::Ready;
    case models::LinkState::Connecting:
        return PickerLinkState::Connecting;
    case models::LinkState::Connected:
        return PickerLinkState::Connected;
    case models::LinkState::Unstable:
        return PickerLinkState::Unstable;
    }
    return PickerLinkState::Saved;
}

inline bool isAvailableForPicker(models::LinkState live) {
    return isAvailableForPicker(toPickerLinkState(live));
}

inline QList<models::ConnectionSummary>
connectionsVisibleInPicker(const QList<models::ConnectionSummary>& all,
                           const std::optional<QString>& boundConnectionId) {
    std::vector<PickerConnectionFact> facts;
    facts.reserve(static_cast<std::size_t>(all.size()));
    for (const auto& c : all) {
        facts.push_back(PickerConnectionFact{c.id.toStdString(), toPickerLinkState(c.live)});
    }
    std::optional<std::string> bound;
    if (boundConnectionId.has_value()) { bound = boundConnectionId->toStdString(); }
    const auto indices = indicesVisibleInPicker(facts, bound);
    QList<models::ConnectionSummary> visible;
    visible.reserve(static_cast<qsizetype>(indices.size()));
    for (const std::size_t idx : indices) {
        visible.push_back(all.at(static_cast<qsizetype>(idx)));
    }
    return visible;
}

inline bool isTypeOfferable(const models::CatalogTypeDto& type) {
    return !type.name.isEmpty() || !type.shortName.isEmpty();
}

inline int seedControllerType(std::optional<int> userOverride,
                              const std::optional<models::CatalogDto>& catalog,
                              const QString& sdlTypeSlug, const QString& vidPid) {
    return seedControllerTypeFact(userOverride, catalog::toCatalogFactOpt(catalog),
                                  sdlTypeSlug.toStdString(), vidPid.toStdString());
}

inline int seedControllerType(std::optional<int> userOverride,
                              const std::optional<models::CatalogDto>& catalog) {
    return seedControllerTypeFact(userOverride, catalog::toCatalogFactOpt(catalog));
}

inline bool isFeatureOffered(const models::CatalogTypeDto& type, std::string_view featureSlug,
                             const std::vector<std::string_view>& known) {
    if (!catalog::containsFeatureSlug(known, featureSlug)) { return false; }
    const auto it = type.features.constFind(catalog::toQString(featureSlug));
    return it != type.features.constEnd() && it->supported;
}

inline bool isFeatureOffered(const models::CatalogTypeDto& type, const QString& featureSlug,
                             const QList<QString>& known) {
    if (!known.contains(featureSlug)) { return false; }
    const auto it = type.features.constFind(featureSlug);
    return it != type.features.constEnd() && it->supported;
}

inline QList<models::DiscoveredServer>
serversVisibleInFound(const QList<models::DiscoveredServer>& discovered,
                      const QSet<QString>& connectionRowIds) {
    std::vector<std::string> ids;
    ids.reserve(static_cast<std::size_t>(discovered.size()));
    for (const auto& s : discovered) { ids.push_back(s.id().toStdString()); }
    std::unordered_set<std::string> rows;
    rows.reserve(static_cast<std::size_t>(connectionRowIds.size()));
    for (const auto& r : connectionRowIds) { rows.insert(r.toStdString()); }
    const auto indices = indicesVisibleInFound(ids, rows);
    QList<models::DiscoveredServer> visible;
    visible.reserve(static_cast<qsizetype>(indices.size()));
    for (const std::size_t idx : indices) {
        visible.push_back(discovered.at(static_cast<qsizetype>(idx)));
    }
    return visible;
}

inline HostAudioFacts hostAudioFactsFrom(const models::CapabilitiesDto& caps) {
    HostAudioFacts f;
    f.blockPresent = caps.hasControllerAudioBlock;
    f.enabled = caps.controllerAudioEnabled;
    f.mic = caps.controllerAudioMic;
    f.speaker = caps.controllerAudioSpeaker;
    f.hapticAudio = caps.controllerAudioHapticAudio;
    for (const auto& b : caps.backends) {
        if (b.available && b.audio) {
            f.anyBackendAudio = true;
            break;
        }
    }
    return f;
}

inline HostAudioVerdict resolveHostControllerAudio(const models::CapabilitiesDto& caps) {
    return resolveHostControllerAudio(hostAudioFactsFrom(caps));
}

} // namespace dish::reducer
