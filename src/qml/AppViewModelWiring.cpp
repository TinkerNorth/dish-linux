// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppViewModelWiring.h"

#include "Network/WifiConnection.h"
#include "Util/Sandbox.h"
#include "app/AppModel.h"
#include "core/reducer/PathChoice.h"
#include "qml/AppSettingsMaps.h"
#include "qml/ConnectionMaps.h"
#include "qml/ControllersViewModel.h"
#include "source/store/TouchpadModeStore.h"

#include <QGuiApplication>
#include <QScreen>

#include <utility>

namespace dish::qml {

namespace {

QString deepLinkTargetToken(reducer::DeepLinkTarget target) {
    switch (target) {
    case reducer::DeepLinkTarget::Home:
        return QStringLiteral("home");
    case reducer::DeepLinkTarget::BindingDetail:
        return QStringLiteral("binding");
    case reducer::DeepLinkTarget::Controllers:
        return QStringLiteral("controllers");
    case reducer::DeepLinkTarget::ControllerDetail:
        return QStringLiteral("controller");
    case reducer::DeepLinkTarget::Connections:
        return QStringLiteral("connections");
    case reducer::DeepLinkTarget::PcDetail:
        return QStringLiteral("pc");
    case reducer::DeepLinkTarget::Settings:
        return QStringLiteral("settings");
    case reducer::DeepLinkTarget::Diagnostics:
        return QStringLiteral("diagnostics");
    case reducer::DeepLinkTarget::Setup:
        return QStringLiteral("setup");
    case reducer::DeepLinkTarget::Scan:
        return QStringLiteral("scan");
    case reducer::DeepLinkTarget::CustomConnection:
        return QStringLiteral("customConnection");
    case reducer::DeepLinkTarget::PairRelay:
        return QStringLiteral("pairRelay");
    }
    return QStringLiteral("home");
}

composer::ApplyBindSnapshot captureApplyRollbackSnapshot(const dish::AppModel* model,
                                                         const ControllersViewModel* controllers,
                                                         const QString& slotId,
                                                         const QString& connectionId) {
    composer::ApplyBindSnapshot snap;
    if (model == nullptr || controllers == nullptr) { return snap; }
    const QString eff = controllers->effectiveSlotId(slotId);
    snap.active = true;
    snap.slotId = slotId;
    snap.effSlotId = eff;
    snap.targetConnectionId = connectionId;
    if (const auto priorType = model->rememberedTypeForConnection(connectionId, slotId)) {
        snap.hadPriorRememberedType = true;
        snap.priorRememberedType = *priorType;
    }
    snap.priorTouchpadMode = const_cast<dish::AppModel*>(model)->touchpadModeStore()->modeFor(
        connectionId.toStdString());
    snap.priorMotionOn = controllers->motionEnabledFor(slotId);
    snap.priorRumbleOn = controllers->rumbleEnabledFor(slotId);
    snap.priorMicOn = controllers->micEnabledFor(slotId);
    snap.priorSpeakerOn = controllers->speakerEnabledFor(slotId);
    const auto currentBindings = const_cast<dish::AppModel*>(model)->hub()->bindings();
    snap.priorHubHostId = currentBindings.value(eff);
    for (auto it = currentBindings.begin(); it != currentBindings.end(); ++it) {
        if (it.value() == connectionId && it.key() != eff) {
            snap.priorDisplacedSlotId = it.key();
            break;
        }
    }
    snap.priorMoonlightBinding =
        const_cast<dish::AppModel*>(model)->moonlight()->standingBinding(eff);
    return snap;
}

void writeApplyDraftSettings(dish::AppModel* model, ControllersViewModel* controllers,
                             const composer::ApplyBindingDraft& draft) {
    if (model == nullptr || controllers == nullptr) { return; }
    if (const auto selected = reducer::selectedBindingType(draft.type)) {
        model->rememberControllerType(draft.connectionId, draft.slotId, *selected);
    }
    controllers->setMotionEnabled(draft.slotId, draft.motionOn);
    if (const auto choice = touchpadChoiceForDraftMode(draft.touchpadMode)) {
        controllers->setTouchpadMode(draft.connectionId, *choice);
    }
    controllers->setRumbleEnabled(draft.slotId, draft.rumbleOn);
    controllers->setMicEnabled(draft.slotId, draft.micOn);
    controllers->setSpeakerEnabled(draft.slotId, draft.speakerOn);
}

void restoreApplyRollbackSnapshot(dish::AppModel* model, ControllersViewModel* controllers,
                                  const composer::ApplyBindSnapshot& snap) {
    if (!snap.active || model == nullptr || controllers == nullptr) { return; }
    const QString resolvedEff = controllers->effectiveSlotId(snap.slotId);
    const auto bindings = model->hub()->bindings();
    if (bindings.value(resolvedEff) == snap.targetConnectionId) {
        model->hub()->unbind(resolvedEff);
    } else if (!snap.effSlotId.isEmpty() &&
               bindings.value(snap.effSlotId) == snap.targetConnectionId) {
        model->hub()->unbind(snap.effSlotId);
    }

    if (snap.hadPriorRememberedType) {
        model->rememberControllerType(snap.targetConnectionId, snap.slotId,
                                      snap.priorRememberedType);
    } else {
        model->forgetRememberedTypeForConnection(snap.targetConnectionId, snap.slotId);
    }
    controllers->setMotionEnabled(snap.slotId, snap.priorMotionOn);
    if (snap.priorTouchpadMode.has_value()) {
        model->touchpadModeStore()->setMode(snap.targetConnectionId.toStdString(),
                                            *snap.priorTouchpadMode);
    } else {
        model->touchpadModeStore()->clearMode(snap.targetConnectionId.toStdString());
    }
    controllers->setRumbleEnabled(snap.slotId, snap.priorRumbleOn);
    controllers->setMicEnabled(snap.slotId, snap.priorMicOn);
    controllers->setSpeakerEnabled(snap.slotId, snap.priorSpeakerOn);

    if (snap.priorMoonlightBinding.has_value()) {
        repository::MoonlightBinding restored = *snap.priorMoonlightBinding;
        restored.slotId = resolvedEff;
        model->moonlight()->rememberBinding(restored);
        model->bindMoonlightSlot(resolvedEff, restored.hostUuid);
    } else if (!snap.priorHubHostId.isEmpty()) {
        model->hub()->bind(resolvedEff, snap.priorHubHostId);
    }

    if (!snap.priorDisplacedSlotId.isEmpty()) {
        const QString displacedEff = controllers->effectiveSlotId(snap.priorDisplacedSlotId);
        if (!displacedEff.isEmpty() && controllers->slotById(displacedEff) != nullptr &&
            model->hub()->bindings().value(displacedEff).isEmpty()) {
            model->hub()->bind(displacedEff, snap.targetConnectionId);
        }
    }
}

} // namespace

QVariantMap deepLinkToVariantMap(const reducer::DeepLink& link) {
    QVariantMap m;
    m[QStringLiteral("target")] = deepLinkTargetToken(link.target);
    m[QStringLiteral("id")] = QString::fromStdString(link.id);
    m[QStringLiteral("address")] = QString::fromStdString(link.address);
    m[QStringLiteral("transport")] = QString::fromStdString(link.transport);
    m[QStringLiteral("name")] = QString::fromStdString(link.name);
    m[QStringLiteral("pin")] = QString::fromStdString(link.pin);
    m[QStringLiteral("udpPort")] = link.udpPort;
    return m;
}

reducer::HandheldVerdict evaluateHandheldForModel(const dish::AppModel* model, bool cliHandheld,
                                                  const QString& layoutPrefToken) {
    bool hasBuiltIn = false;
    if (model != nullptr) {
        for (const auto& s : model->state().slotList) {
            if (s.hostBuiltIn) {
                hasBuiltIn = true;
                break;
            }
        }
    }
    int primaryHeight = 0;
    if (const QScreen* scr = QGuiApplication::primaryScreen(); scr != nullptr) {
        primaryHeight = scr->size().height();
    }
    const auto envSignals =
        reducer::probeProcessHandheldSignals(cliHandheld, hasBuiltIn, primaryHeight);
    return reducer::evaluateHandheldMode(
        reducer::parseUiLayoutPreference(layoutPrefToken.toStdString()), envSignals);
}

SlotHardwareRoutes slotHardwareRoutesFor(const dish::AppModel* model, const QString& slotId) {
    SlotHardwareRoutes out;
    if (model == nullptr) { return out; }
    out.hw = model->slotHardware(slotId);
    out.hasMicRoute = model->slotCarriesMicSource(slotId);
    out.hasSpeakerRoute = model->slotCarriesSpeakerSink(slotId);
    out.hasHapticRoute = model->slotCarriesHapticSink(slotId);
    return out;
}

void fetchConnectionSnapshot(dish::AppModel* model, const QString& key, int timeoutMs,
                             const source::ConnectionSnapshotGateway::RawReply& reply) {
    const bool asked =
        model != nullptr && model->wifi()->fetchConnectionDiagnostics(key, timeoutMs, reply);
    if (!asked) { reply(0, false, QByteArray()); }
}

DiagnosticsBundleInputs gatherDiagnosticsBundleInputs(
    const dish::AppModel* model, const composer::DiagnosticsSessionCoordinator* session,
    const QString& appVersion,
    std::function<std::optional<std::string>(const QString&, const QString&)> captureFor) {
    DiagnosticsBundleInputs in;
    in.appVersion = appVersion;
    if (model == nullptr) { return in; }
    auto* const m = const_cast<dish::AppModel*>(model);
    in.machine = m->machine();
    if (session != nullptr) {
        in.power = session->powerFacts();
        in.thermal = session->thermalState();
        in.hostSnapshots = session->hostSnapshots();
    }
    in.controllerDb = m->controllerDbStatus().value();
    in.slotList = m->state().slotList;
    in.connectionRows = m->connections()->connections().value();
    in.moonlightRows = m->moonlight()->rows();
    in.diagnosticsLog = m->diagnosticsLog().value();
    in.wifi = m->wifi();
    in.moonlight = m->moonlight();
    in.processor = m->processor();
    in.bridge = m->bridge();
    in.router = m->router();
    in.speakerEngine = &m->speakerEngine();
    in.padOutcomes = m->padOutcomes();
    in.attachedIdentity = [m](const QString& slotId) { return m->attachedIdentity(slotId); };
    in.directDeviceFor = [m](const QString& slotId) { return m->directDeviceFor(slotId); };
    in.lastDirectWrite = [m](const QString& slotId) { return m->lastDirectWrite(slotId); };
    in.cachedCatalog = [m](const QString& connId) { return m->cachedCatalog(connId); };
    in.captureFor = std::move(captureFor);
    return in;
}

composer::ApplyBindingCoordinator::Callbacks
buildApplyBindingCallbacks(dish::AppModel* model, ControllersViewModel* controllers,
                           std::function<QString(const QString&)> resolveSlotIdForBind) {
    return composer::ApplyBindingCoordinator::Callbacks{
        std::move(resolveSlotIdForBind),
        [controllers](const QString& slotId) { return controllers->effectiveSlotId(slotId); },
        [controllers](const QString& slotId) { return controllers->slotById(slotId); },
        [model](const QString& connId) { return model->moonlight()->knows(connId); },
        [controllers](const QString& slotId, const QString& path) {
            controllers->setSlotPath(slotId, path);
        },
        [model, controllers](const QString& slotId, const QString& connId) {
            return captureApplyRollbackSnapshot(model, controllers, slotId, connId);
        },
        [model, controllers](const composer::ApplyBindSnapshot& snap) {
            restoreApplyRollbackSnapshot(model, controllers, snap);
        },
        [model, controllers](const composer::ApplyBindingDraft& draft, bool) {
            writeApplyDraftSettings(model, controllers, draft);
        },
        [controllers](const QString& slotId, const QString& connId) {
            controllers->bindSlot(slotId, connId);
        },
        [model, controllers](const QString& slotId, const QString& connId, int type) {
            model->moonlight()->setControllerType(connId, type);
            controllers->bindMoonlight(slotId, connId);
        },
        [model](const QString& connId, int type) {
            model->moonlight()->setControllerType(connId, type);
        },
    };
}

ControllersViewModel::Deps buildControllersDeps(dish::AppModel* model,
                                                composer::SlotIdentityTracker* slotTracker,
                                                composer::CaptureModeCoordinator* capture,
                                                std::function<bool()> isHandheldMode,
                                                std::function<BindingSetupViewModel*()> getSetup,
                                                std::function<void()> onCountsUpdated) {
    return ControllersViewModel::Deps{
        slotTracker,
        capture,
        model->featureSettings(),
        model->bridge(),
        model->deadzoneRepository(),
        model->motionEnabledStore(),
        model->rumbleEnabledStore(),
        model->micEnabledStore(),
        model->speakerEnabledStore(),
        model->touchpadModeStore(),
        model->trackpadPickStore(),
        [model]() { return model->state().slotList; },
        std::move(isHandheldMode),
        [model]() {
            const auto* nav = model->gamepadNav();
            return nav != nullptr ? nav->activeFamilyToken() : QStringLiteral("xbox");
        },
        [model]() { return model->micIndicator(); },
        [model](const QString& slotId) { return slotHardwareRoutesFor(model, slotId); },
        [model](const QString& slotId, const QString& connId) {
            // A slot drives one destination: a satellite bind retires any standing Moonlight
            // binding on this slot.
            model->moonlight()->forgetBinding(slotId);
            model->hub()->bind(slotId, connId);
        },
        [model](const QString& slotId) {
            // One verb for both destination kinds: unbinding retires any standing Moonlight
            // binding as well as the active route.
            model->moonlight()->forgetBinding(slotId);
            model->hub()->unbind(slotId);
            model->unbindMoonlightSlot(slotId);
        },
        [model](const QString& slotId, const QString& uuid) {
            repository::MoonlightBinding standing;
            standing.slotId = slotId;
            standing.hostUuid = uuid;
            standing.controllerType = model->moonlightBindingType(uuid, slotId);
            for (const auto& slot : model->state().slotList) {
                if (slot.id == slotId) {
                    standing.padIdentity = slot.padIdentity;
                    break;
                }
            }
            model->moonlight()->rememberBinding(standing);
            model->bindMoonlightSlot(slotId, uuid);
        },
        [model](int vid, int pid, const QString& choice) {
            auto* usb = model->usbManager();
            if (usb == nullptr) { return; }
            if (choice == QLatin1String("auto")) {
                usb->clearChoice(vid, pid);
            } else if (choice == QLatin1String("direct")) {
                usb->setPathChoice(vid, pid, reducer::PathChoice::Direct);
            } else if (choice == QLatin1String("standard")) {
                usb->setPathChoice(vid, pid, reducer::PathChoice::Standard);
            }
        },
        [model](const QString& devId, const input::deadzone::Deadzones& dz) {
            model->applyDeadzones(devId, dz);
        },
        [model](int vid, int pid) { return model->remapFor(vid, pid); },
        [model](int vid, int pid, const input::JoystickRemap& r) {
            model->setJoystickRemap(vid, pid, r);
        },
        [model](int vid, int pid) { model->clearJoystickRemap(vid, pid); },
        [model](const QString& slotId) { return model->moonlightBoundHostFor(slotId); },
        [model](const QString& hostId, const QString& slotId) {
            return model->moonlightBindingType(hostId, slotId);
        },
        [model](const QString& connId, const QString& slotId) {
            return model->currentTypeForConnection(connId, slotId);
        },
        [model](const QString& slotId) { return model->moonlightTouchReachesHost(slotId); },
        [model](const QString& slotId) { return model->declaredTouchpadMode(slotId); },
        [model](const QString& hostId) { return model->catalogHostFeatures(hostId); },
        [model](const QString& slotId) { return model->hub()->bindings().value(slotId); },
        [model](const QString& slotId) { return model->steamTrackpadsFor(slotId); },
        [model](const QString& slotId) { return model->trackpadPickFor(slotId); },
        [model](const QString& slotId, const std::string& pick) {
            model->setSlotTrackpadPick(slotId, pick);
        },
        [model](const QString& slotId) { model->toggleSlotMicMute(slotId); },
        [model]() { model->toggleAllMics(); },
        [getSetup = std::move(getSetup)](const QString& slotId, int type, const QString& hostKind,
                                         const QString& hostId, const QString& desiredPath,
                                         bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
                                         bool speakerOn) {
            auto* s = getSetup ? getSetup() : nullptr;
            return s != nullptr
                       ? s->canonicalCapabilitiesForCandidate(slotId, type, hostKind, hostId,
                                                              desiredPath, motionOn, rumbleOn,
                                                              touchpadMode, micOn, speakerOn)
                       : QVariantList{};
        },
        std::move(onCountsUpdated),
    };
}

BindingSetupViewModel::Deps buildSetupDeps(dish::AppModel* model,
                                           composer::SlotIdentityTracker* slotTracker,
                                           ControllersViewModel* controllers) {
    return BindingSetupViewModel::Deps{
        model->bluetoothRadio(),
        []() { return util::runningInFlatpak(); },
        [model]() { return model->catalogState(); },
        [model](const QString& connId, bool force) {
            model->refreshCatalogForConnection(connId, force);
        },
        [model](const QString& connId) { return model->pickableTypesForConnection(connId); },
        [model](const QString& connId, const QString& slotId) {
            return model->currentTypeForConnection(connId, slotId);
        },
        [model](const QString& connId, const QString& slotId) {
            return model->hasRememberedTypeForConnection(connId, slotId);
        },
        [model](const QString& hostId) { return model->hasCatalogFor(hostId); },
        [model](const QString& hostId) { return model->catalogHostFeatures(hostId); },
        [model](const QString& hostId) { return model->hostControllerAudioFor(hostId); },
        [model](const QString& hostId, int type) { return model->catalogTypeFor(hostId, type); },
        [controllers](const QString& slotId) { return controllers->effectiveSlotId(slotId); },
        [controllers](const QString& slotId) { return controllers->resolveCurrentSlotId(slotId); },
        [model, slotTracker](const QString& slotId) {
            return slotTracker->resolveSlotIdForBind(slotId, model->state().slotList);
        },
        [controllers](const QString& slotId) { return controllers->slotById(slotId); },
        [model]() { return model->state().slotList; },
        [model](const QString& slotId) { return slotHardwareRoutesFor(model, slotId); },
        [controllers]() { return controllers->globalMotionEnabled(); },
        [controllers]() { return controllers->globalRumbleEnabled(); },
        [controllers]() { return controllers->globalTouchpadEnabled(); },
        [controllers]() { return controllers->lightbarFollowGame(); },
        [controllers](const QString& slotId) { return controllers->lightbarEnabledFor(slotId); },
        [model](const QString& hostId) { return model->moonlight()->knows(hostId); },
        [model](const QString& connId) {
            if (model->moonlight()->knows(connId)) { return kMoonlightSlotCapacity; }
            const auto row = model->connections()->summary(connId.toStdString());
            return (row.has_value() && row->maxControllers > 0) ? row->maxControllers
                                                                : kDefaultSatelliteSlotCapacity;
        },
        [model](const QString& slotId) { return model->moonlightBoundHostFor(slotId); },
        [model](const QString& hostId, const QString& slotId) {
            return model->moonlightBindingType(hostId, slotId);
        },
        [model]() { return model->connections()->connections().value(); },
        [model]() { return model->moonlight()->rows(); },
    };
}

DiagnosticsViewModel::Deps buildDiagnosticsDeps(dish::AppModel* model, const QString& appVersion,
                                                composer::CaptureModeCoordinator* capture,
                                                composer::DiagnosticsSessionCoordinator* session,
                                                ControllersViewModel* controllers,
                                                BindingSetupViewModel* setup,
                                                std::function<void()> onOwnershipChanged,
                                                std::function<bool()> shouldRunTelemetryTimer) {
    return DiagnosticsViewModel::Deps{
        appVersion,
        model->machine(),
        model->processor(),
        model->router(),
        model->wifi(),
        model->moonlight(),
        model->bench(),
        capture,
        session,
        model->diagnosticsHandoff(),
        model->controllerDbPrefs(),
        model->padOutcomes(),
        &model->diagnosticsLog(),
        &model->controllerDbStatus(),
        [model]() { return model->connections()->connections().value(); },
        [model]() { return model->state().slotList; },
        [controllers](const QString& id) { return controllers->effectiveSlotId(id); },
        [controllers](const QString& id) { return controllers->resolveCurrentSlotId(id); },
        [controllers](const QString& id) { return controllers->slotById(id); },
        [model](const QString& id) { return model->moonlightBoundHostFor(id); },
        [model](const QString& h, const QString& s) { return model->moonlightBindingType(h, s); },
        [model](const QString& h, const QString& s) {
            return model->currentTypeForConnection(h, s);
        },
        [model](const QString& h) { return model->pickableTypesForConnection(h); },
        [controllers](const QString& h) { return controllers->touchpadModeFor(h); },
        [controllers](const QString& s) { return controllers->motionEnabledFor(s); },
        [controllers](const QString& s) { return controllers->rumbleEnabledFor(s); },
        [controllers](const QString& s) { return controllers->micEnabledFor(s); },
        [controllers](const QString& s) { return controllers->speakerEnabledFor(s); },
        [setup](const QString& slotId, int type, const QString& hostKind, const QString& hostId,
                const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode,
                bool micOn, bool speakerOn) {
            return setup->capabilityForCandidate(slotId, type, hostKind, hostId, desiredPath,
                                                 motionOn, rumbleOn, touchpadMode, micOn,
                                                 speakerOn);
        },
        [model](const QString& s) { return model->attachedIdentity(s); },
        [model]() { return model->controllerCatalog(); },
        [model](const QString& s) { return model->lastDirectWrite(s); },
        [model]() { model->checkControllerDbNow(); },
        [model](bool active) { model->setInspectionActive(active); },
        [model](const QString& s, reducer::BenchItem item) { return model->benchOffers(s, item); },
        std::move(onOwnershipChanged),
        std::move(shouldRunTelemetryTimer),
        [model, session, appVersion, capture]() {
            return gatherDiagnosticsBundleInputs(model, session, appVersion,
                                                 [capture](const QString& s, const QString& r) {
                                                     return capture->captureJsonFor(s, r);
                                                 });
        },
    };
}

} // namespace dish::qml
