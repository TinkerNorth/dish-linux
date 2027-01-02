// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"

#include "Models/CatalogAdapters.h"
#include "core/moonlight/MoonlightPadSlots.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightTelemetry.h"
#include "core/moonlight/MoonlightTouchDiffer.h"
#include "core/reducer/CatalogFeatureGate.h"
#include "core/reducer/CatalogPrewarm.h"
#include "core/reducer/DirectPadKey.h"
#include "core/reducer/PickerVisibility.h"
#include "source/moonlight/MoonlightBindingReattach.h"

#include <QLocale>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dish {

namespace {

moonlight::SourceCapabilities sourceCapabilitiesOf(const AppModel::SlotHardware& hardware,
                                                   bool reportsBattery) {
    moonlight::SourceCapabilities source;
    source.rumble = hardware.hasRumble;
    source.motion = hardware.hasMotion;
    source.touchpad = hardware.hasTouchpad;
    source.lightbar = hardware.hasLightbar;
    source.battery = reportsBattery;
    return source;
}

void sendMoonlightMotion(source::moon::MoonlightSession& session, std::uint8_t pad, std::int16_t gx,
                         std::int16_t gy, std::int16_t gz, std::int16_t ax, std::int16_t ay,
                         std::int16_t az) {
    session.sendMotion(pad, moonproto::kMotionGyroscope, moonlight::gyroDegS(gx),
                       moonlight::gyroDegS(gy), moonlight::gyroDegS(gz));
    session.sendMotion(pad, moonproto::kMotionAcceleration, moonlight::accelMs2(ax),
                       moonlight::accelMs2(ay), moonlight::accelMs2(az));
}

moonlight::TouchFinger touchFinger(bool active, std::uint8_t id, std::int16_t x, std::int16_t y) {
    moonlight::TouchFinger f;
    f.active = active;
    f.id = id;
    f.x = moonlight::touchNorm(x);
    f.y = moonlight::touchNorm(y);
    return f;
}

} // namespace

// (stopped in ~AppModel before these tables clear). The controller number is resolved once here so
// the hot path carries it.
AppModel::MoonlightRoutes AppModel::moonlightRoutesFor(source::moon::MoonlightSession* session,
                                                       const QString& hostUuid, std::uint8_t pad) {
    MoonlightRoutes routes;
    // No session to send through is no routes, never a sender holding a null pointer.
    if (session == nullptr) { return routes; }
    routes.hostUuid = hostUuid.toStdString();
    routes.controllerNumber = pad;
    routes.isLive = [session]() {
        return session->machineState().phase == moonlight::SessionPhase::Streaming;
    };
    routes.report = [session, pad](const input::GamepadInputProcessor::DeviceState& s) {
        session->sendControllerState(pad, s.wButtons, s.lt, s.rt, s.lx, s.ly, s.rx, s.ry);
    };
    routes.motion = [session, pad](const input::GamepadInputProcessor::MotionSample& m) {
        sendMoonlightMotion(*session, pad, m.gyroX, m.gyroY, m.gyroZ, m.accelX, m.accelY, m.accelZ);
    };
    routes.battery = [session, pad](const input::GamepadInputProcessor::BatterySample& b) {
        session->sendBattery(pad, moonlight::batteryStateFromSatelliteStatus(b.status),
                             moonlight::batteryPercentage(b.level));
    };
    // The pad click has no packet of its own here: it rides the pad frame as BTN_TOUCHPAD, so the
    // session replays the frame on a click edge and keeps the bit on while the click is held. The
    // session diffs the fingers, because the host wants transitions and the pad reports full state.
    routes.touch = [session, pad](const input::GamepadInputProcessor::TouchpadSample& s) {
        session->sendTouchFrame(
            pad, touchFinger(s.finger0Active, s.finger0Id, s.finger0X, s.finger0Y),
            touchFinger(s.finger1Active, s.finger1Id, s.finger1X, s.finger1Y), s.buttonPressed);
    };
    return routes;
}

// A slot routes to exactly one transport: the router sends a slot with a session route there and
// reaches these only for a slot without one. Empty routes take the slot's away.
void AppModel::installMoonlightRoutes(const QString& slotId, MoonlightRoutes routes) {
    router_->setMoonlightRoutes(slotId, std::move(routes));
}

void AppModel::bindMoonlightSlot(const QString& slotId, const QString& hostUuid) {
    if (hostUuid.isEmpty()) {
        unbindMoonlightSlot(slotId);
        return;
    }
    const auto source = moonlightSourceOf(slotId);
    // The type is a property of the BINDING, so it comes from the per-slot override the binding
    // flow writes; Auto resolves against the pad above.
    const int storedType = moonlightBindingType(hostUuid, slotId);

    const auto number = moonlight_->bindController(slotId, hostUuid, storedType, source);
    installMoonlightRoutes(
        slotId, number ? moonlightRoutesFor(moonlight_->session(hostUuid), hostUuid, *number)
                       : MoonlightRoutes{});
    // rebuild() re-derives the slot list against the new binding and emits.
    rebuild();
}

int AppModel::moonlightBindingType(const QString& hostUuid, const QString& slotId) const {
    return source::moonlightBindingTypeOf(typeStore_, hostUuid.toStdString(), slotId.toStdString());
}

void AppModel::unbindMoonlightSlot(const QString& slotId) {
    installMoonlightRoutes(slotId, MoonlightRoutes{});
    // Drops this pad from the host's shared session, and tears the session down
    // behind the last one so the app is not stranded.
    moonlight_->unbindController(slotId);
    rebuild();
}

QString AppModel::moonlightBoundHostFor(const QString& slotId) const {
    return moonlight_->boundHostFor(slotId);
}

moonlight::SourceCapabilities AppModel::moonlightSourceOf(const QString& slotId) const {
    const bool reportsBattery =
        slotBatteryLevel(slotId) != net::SatelliteClient::kBatteryLevelUnknown;
    return sourceCapabilitiesOf(slotHardware(slotId), reportsBattery);
}

std::optional<bool> AppModel::moonlightTouchReachesHost(const QString& slotId) const {
    const bool boundToSatellite = hub_->bindings().contains(slotId);
    const QString hostUuid = boundToSatellite ? QString() : moonlight_->boundHostFor(slotId);
    if (hostUuid.isEmpty()) { return std::nullopt; }
    const auto source = moonlightSourceOf(slotId);
    const auto arrival =
        moonlight::arrivalForBinding(moonlightBindingType(hostUuid, slotId), source);
    return moonlight::touchReachesHost(touchpadModeStore_.modeFor(hostUuid.toStdString()),
                                       source.touchpad, arrival.type);
}

void AppModel::purgePerPcState(const QString& pcId) {
    if (pcId.isEmpty()) { return; }
    // One owner of every persisted and cached artifact keyed by PC id so
    // forgetting either a Satellite or a Moonlight host never leaves state behind.
    forgetRememberedTypesForConnection(pcId);
    touchpadModeStore_.clearMode(pcId.toStdString());
    appFavoritesRepo_.removeForPc(pcId);
    if (offlineAppLibraryRepo_ != nullptr) { offlineAppLibraryRepo_->purge(pcId); }
    if (appLibrary_ != nullptr) { appLibrary_->purgeConnection(pcId); }
    if (audioVideoSettings_ != nullptr) { audioVideoSettings_->removePc(pcId); }
    if (powerBridge_ != nullptr) { powerBridge_->removePc(pcId); }
}

void AppModel::forgetSatellite(const QString& connectionId) {
    if (connectionId.isEmpty()) { return; }
    if (connections_ != nullptr) { connections_->forgetConnection(connectionId); }
    purgePerPcState(connectionId);
    rebuild();
}

void AppModel::forgetMoonlightHost(const QString& hostUuid) {
    if (hostUuid.isEmpty()) { return; }
    // UNBIND BEFORE FORGETTING, the order ConnectionCoordinator uses for a
    // satellite. The router's Moonlight routes hold lambdas that captured the
    // session by raw pointer and are read on the SDL gamepad thread, so a route
    // still there when forget() deletes that session is a use after free.
    // unbindMoonlightSlot also sends each pad its farewell CONTROLLER_MULTI and
    // hands the app back behind the last one, instead of dropping the session.
    for (const auto& slotId : moonlight_->boundSlots(hostUuid)) { unbindMoonlightSlot(slotId); }
    purgePerPcState(hostUuid);
    moonlight_->forget(hostUuid);
    rebuild();
}

QString AppModel::updateMoonlightHostAddress(const QString& hostUuid, const QString& address,
                                             int httpPort, const QString& name) {
    if (hostUuid.isEmpty()) { return util::localizedCopy(util::CopyKey::ConnectionNoLongerSaved); }
    if (const QString err = moonlight_->validateHostAddressUpdate(hostUuid, address, httpPort);
        !err.isEmpty()) {
        return err;
    }
    // UNBIND BEFORE UPDATING, for the same reason forgetMoonlightHost does:
    // SlotRouter::moonlightRoutes_ holds lambdas that captured the live session
    // by raw pointer and are read on the input threads. Clearing routes before
    // updateHostAddress stops/deletes the session prevents a use-after-free,
    // and re-binding afterward preserves every active controller binding.
    const QStringList activeSlots = moonlight_->boundSlots(hostUuid);
    for (const auto& slotId : activeSlots) { unbindMoonlightSlot(slotId); }

    const QString err = moonlight_->updateHostAddress(hostUuid, address, httpPort, name);
    for (const auto& slotId : activeSlots) { bindMoonlightSlot(slotId, hostUuid); }
    rebuild();
    return err;
}

std::optional<models::ConnectionSummary> AppModel::moonlightSummary(const QString& uuid) const {
    const auto row = moonlight_->row(uuid);
    if (!row) { return std::nullopt; }
    models::ConnectionSummary summary;
    summary.id = row->uuid;
    summary.label = row->name;
    summary.detail = row->address;
    // Saved, not Disconnected, for a host that is merely not streaming: there
    // is no link to have lost. Only a live control stream reads Connected.
    switch (row->link) {
    case source::moon::MoonlightLinkState::Live:
        summary.live = models::LinkState::Connected;
        break;
    case source::moon::MoonlightLinkState::Linking:
        summary.live = models::LinkState::Connecting;
        break;
    case source::moon::MoonlightLinkState::Failed:
    case source::moon::MoonlightLinkState::Idle:
    default:
        summary.live = models::LinkState::Saved;
        break;
    }
    return summary;
}

// Queued rather than run inside rebuild: the bind rebuilds the list, and a rebuild inside a
// rebuild would publish a half-made state. Dropped with the model if it goes first.
void AppModel::scheduleMoonlightReattach() {
    QMetaObject::invokeMethod(this, [this] { reattachMoonlightBindings(); }, Qt::QueuedConnection);
}

// setTypeIfAbsent: a pick made in this run outranks the one the last run saved.
void AppModel::reattachMoonlightBindings() {
    std::vector<source::moon::PresentPad> present;
    QSet<QString> presentIds;
    QSet<QString> driving;
    for (const auto& slot : state_.slotList) {
        present.push_back({slot.id, slot.padIdentity, slot.bindable});
        presentIds.insert(slot.id);
        if (!moonlight_->boundHostFor(slot.id).isEmpty()) { driving.insert(slot.id); }
    }
    for (auto it = moonlightReattachTried_.begin(); it != moonlightReattachTried_.end();) {
        it = presentIds.contains(*it) ? std::next(it) : moonlightReattachTried_.erase(it);
    }
    const auto satellite = hub_->bindings();
    const QSet<QString> onSatellites(satellite.keyBegin(), satellite.keyEnd());
    const auto plan = source::moon::bindingsToReattach(
        moonlight_->standingBindings(), present, driving, onSatellites, moonlightReattachTried_);
    for (const auto& item : plan) {
        moonlightReattachTried_.insert(item.slotId);
        repository::MoonlightBinding binding = item.binding;
        if (binding.slotId != item.slotId || binding.padIdentity != item.identity) {
            moonlight_->forgetBinding(binding.slotId);
            binding.slotId = item.slotId;
            binding.padIdentity = item.identity;
            moonlight_->rememberBinding(binding);
        }
        typeStore_.setTypeIfAbsent(binding.hostUuid.toStdString(), binding.slotId.toStdString(),
                                   binding.controllerType);
        bindMoonlightSlot(binding.slotId, binding.hostUuid);
    }
}

int AppModel::resolveControllerType(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return proto::kControllerTypeXbox; }
    return currentTypeForConnection(connId, slotId);
}

int AppModel::currentTypeFor(const QString& slotId) const { return resolveControllerType(slotId); }

int AppModel::currentTypeForConnection(const QString& connId, const QString& slotId) const {
    if (connId.isEmpty()) { return proto::kControllerTypeXbox; }
    const auto userOverride = typeStore_.typeFor(connId.toStdString(), slotId.toStdString());
    std::optional<models::CatalogDto> cached;
    if (auto* conn = wifi_->get(connId)) { cached = catalogRepo_.cached(conn->server().id()); }
    // The PAD'S OWN USB identity has to reach the seed, or the ladder skips the
    // catalog's `emulates` hints and every pad falls through to the first
    // offered type — which is how a Switch Pro ends up declared as a virtual
    // DualShock 4. SDL exposes no type slug through the bridge, so only the usb
    // half of the hint is matched; an unresolvable pad passes an empty key.
    const auto identity = boundPadIdentity(slotId);
    const QString vidPid =
        identity ? QString::fromStdString(reducer::vidPidKey(identity->first, identity->second))
                 : QString();
    return reducer::seedControllerType(userOverride, cached, /*sdlTypeSlug=*/QString(), vidPid);
}

QList<composer::PickableType> AppModel::pickableTypesFor(const QString& slotId) const {
    return pickableTypesForConnection(hub_->bindings().value(slotId));
}

QList<composer::PickableType> AppModel::pickableTypesForConnection(const QString& connId) const {
    if (connId.isEmpty()) { return {}; }
    if (auto* conn = wifi_->get(connId)) {
        if (auto cached = catalogRepo_.cached(conn->server().id())) {
            return composer::offerableTypes(*cached);
        }
    }
    // Fall back to the last fetched catalog, so a freshly-bound slot still
    // offers the known types.
    return catalogComposer_.state().value();
}

bool AppModel::hasRememberedTypeForConnection(const QString& connId, const QString& slotId) const {
    if (connId.isEmpty() || slotId.isEmpty()) { return false; }
    return typeStore_.typeFor(connId.toStdString(), slotId.toStdString()).has_value();
}

std::optional<int> AppModel::rememberedTypeForConnection(const QString& connId,
                                                         const QString& slotId) const {
    if (connId.isEmpty() || slotId.isEmpty()) { return std::nullopt; }
    return typeStore_.typeFor(connId.toStdString(), slotId.toStdString());
}

void AppModel::rememberControllerType(const QString& connId, const QString& slotId, int type) {
    if (connId.isEmpty() || slotId.isEmpty()) { return; }
    typeStore_.setType(connId.toStdString(), slotId.toStdString(), type);
    auto s = repository::makeSettings();
    s->beginGroup(QStringLiteral("controller_type_memory"));
    s->beginGroup(connId);
    s->setValue(slotId, type);
    s->endGroup();
    s->endGroup();
}

void AppModel::forgetRememberedTypeForConnection(const QString& connId, const QString& slotId) {
    if (connId.isEmpty() || slotId.isEmpty()) { return; }
    typeStore_.clear(connId.toStdString(), slotId.toStdString());
    auto s = repository::makeSettings();
    s->beginGroup(QStringLiteral("controller_type_memory"));
    s->beginGroup(connId);
    s->remove(slotId);
    s->endGroup();
    s->endGroup();
}

void AppModel::forgetRememberedTypesForConnection(const QString& connId) {
    if (connId.isEmpty()) { return; }
    typeStore_.clearConnection(connId.toStdString());
    auto s = repository::makeSettings();
    s->beginGroup(QStringLiteral("controller_type_memory"));
    s->remove(connId);
    s->endGroup();
}

void AppModel::setSlotControllerType(const QString& slotId, int type) {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return; } // unbound: nothing to emulate
    rememberControllerType(connId, slotId, type);
    // The pick travels into the standing binding, so a restart sends the type last chosen.
    if (auto standing = moonlight_->standingBinding(slotId);
        standing && standing->hostUuid == connId) {
        standing->controllerType = type;
        moonlight_->rememberBinding(*standing);
    }
    // Re-attach so the new descriptor is PUT: bind() re-reads
    // resolveControllerType, which now returns the override.
    hub_->bind(slotId, connId);
    // A Steam slot's pad pick needs the type's surface, so the pick in force can move.
    syncTrackpadPicks();
}

// The repository is keyed on the stable satellite id, which IS the connection
// id the binding surfaces carry, so these need no wifi_ lookup.

bool AppModel::hasCatalogFor(const QString& hostId) const {
    return hostId.isEmpty() ? false : catalogRepo_.cached(hostId).has_value();
}

std::optional<models::CatalogTypeDto> AppModel::catalogTypeFor(const QString& hostId,
                                                               int type) const {
    if (hostId.isEmpty()) { return std::nullopt; }
    const auto cached = catalogRepo_.cached(hostId);
    if (!cached.has_value()) { return std::nullopt; }
    for (const auto& t : cached->controllerTypes) {
        if (t.id == type) { return t; }
    }
    return std::nullopt;
}

QHash<QString, models::CatalogHostFeatureDto>
AppModel::catalogHostFeatures(const QString& hostId) const {
    if (hostId.isEmpty()) { return {}; }
    const auto cached = catalogRepo_.cached(hostId);
    if (!cached.has_value()) { return {}; }
    return cached->hostFeatures;
}

void AppModel::refreshCatalogForSlot(const QString& slotId) {
    refreshCatalogForConnection(hub_->bindings().value(slotId));
}

void AppModel::refreshCatalogForConnection(const QString& connId, bool forceRefresh) {
    if (connId.isEmpty()) { return; }
    auto* conn = wifi_->get(connId);
    if (conn == nullptr) { return; }
    const auto server = conn->server();
    const QString satId = server.id();
    if (!forceRefresh) {
        if (const auto fresh = catalogRepo_.tryFresh(satId)) {
            const bool shouldNotify = !catalogState_.isSuccess() || catalogState_.stale ||
                                      !catalogState_.hasData() || lastCatalogSatId_ != satId;
            lastCatalogSatId_ = satId;
            catalogState_ = core::toSuccess(catalogState_, *fresh);
            catalogSnapshot_.set(composer::CatalogSnapshot{*fresh});
            if (shouldNotify) { emit catalogStateChanged(); }
            return;
        }
    }
    lastCatalogSatId_ = satId;
    // The satellite falls back to en if it can't serve this chain.
    const QString acceptLanguage = QLocale().bcp47Name();
    // Loading keeps any prior catalog as stale, so the picker shows a spinner
    // over the last-known types rather than an empty list.
    catalogState_ = core::toLoading(catalogState_);
    emit catalogStateChanged();
    catalogRepo_.catalogFor(
        server, satId, acceptLanguage,
        [this](const source::CatalogState& state) {
            catalogState_ = state;
            // Feed the composer on fresh, 304-revalidated
            // AND stale-served-on-error data; its
            // distinct-until-changed suppresses no-ops.
            if (state.hasData()) { catalogSnapshot_.set(composer::CatalogSnapshot{*state.data}); }
            emit catalogStateChanged();
        },
        forceRefresh);
}

void AppModel::prewarmCatalogs() {
    std::vector<reducer::CatalogLink> links;
    const auto conns = wifi_->connections();
    links.reserve(static_cast<std::size_t>(conns.size()));
    for (auto* conn : conns) {
        links.emplace_back(conn->server().id().toStdString(),
                           conn->state() == net::SessionState::Live);
    }
    const auto targets = reducer::catalogPrewarmTargets(links, prewarmedCatalogs_);
    if (targets.empty()) { return; }
    const QString acceptLanguage = QLocale().bcp47Name();
    for (const auto& satIdStd : targets) {
        const QString satId = QString::fromStdString(satIdStd);
        auto* conn = wifi_->get(satId);
        if (conn == nullptr) { continue; }
        // Unlike refreshCatalogForConnection this never touches catalogState_:
        // a background warm must not flip the picker into Loading. The snapshot
        // still updates so an already-open picker sees fresh types.
        catalogRepo_.catalogFor(
            conn->server(), satId, acceptLanguage,
            [this](const source::CatalogState& state) {
                if (state.hasData()) {
                    catalogSnapshot_.set(composer::CatalogSnapshot{*state.data});
                }
            },
            /*forceRefresh=*/true);
    }
}

} // namespace dish
