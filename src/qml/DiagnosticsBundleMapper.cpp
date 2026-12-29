// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/DiagnosticsBundleMapper.h"

#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "Util/Sandbox.h"
#include "app/SlotRouter.h"
#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/PadLanes.h"
#include "core/diagnostics/ReportForm.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/diagnostics/UsbHost.h"
#include "core/input/BluetoothServices.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "core/moonlight/MoonlightSessionUi.h"
#include "core/reducer/FeedbackRouting.h"
#include "qml/DiagnosticsMaps.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/system/BluetoothLinkReader.h"
#include "source/usb/UsbSysfs.h"

#include <QDateTime>
#include <QtGlobal>

#include <array>
#include <cstdint>
#include <utility>

namespace dish::qml {

namespace {

std::string installFlavor() {
    if (util::runningInFlatpak()) { return "flatpak"; }
    if (qEnvironmentVariableIsSet("APPIMAGE")) { return "appimage"; }
    return "github";
}

std::optional<std::uint8_t> endpointAddressOf(int address) {
    constexpr int kNoEndpoint = -1;
    if (address == kNoEndpoint) { return std::nullopt; }
    return static_cast<std::uint8_t>(address);
}

composer::BundleControllerDb bundleDbOf(const source::controllerdb::ControllerDbStatus& status) {
    composer::BundleControllerDb db;
    db.bundledVersion = status.bundledVersion;
    db.activeVersion = status.activeVersion;
    db.source = status.source == controllerdb::DbSource::Cache ? "cache" : "bundled";
    db.lastCheckAtMs = status.lastCheckAtMs;
    if (status.lastCheckResult.has_value()) {
        db.lastCheckResult = std::string(controllerdb::checkResultToken(*status.lastCheckResult));
    }
    return db;
}

std::string controllerTypeName(const std::optional<models::CatalogDto>& catalog, int type) {
    if (catalog.has_value()) {
        for (const auto& known : catalog->controllerTypes) {
            if (known.id == type && !known.slug.isEmpty()) { return known.slug.toStdString(); }
        }
    }
    return std::to_string(type);
}

std::optional<std::string> nonEmpty(const QString& text) {
    if (text.isEmpty()) { return std::nullopt; }
    return text.toStdString();
}

composer::BundleCapabilities
bundleCapabilitiesOf(const models::CapabilitiesDto& caps,
                     const std::optional<models::CatalogDto>& catalog) {
    composer::BundleCapabilities out;
    out.serverVersion = caps.serverVersion.toStdString();
    out.protocol = caps.protocolVersion;
    for (const auto& backend : caps.backends) {
        out.backends.push_back(composer::BundleCapabilitiesBackend{
            backend.id.toStdString(), backend.supported, backend.available, backend.audio});
    }
    if (caps.hasControllerAudioBlock) {
        out.controllerAudio = composer::BundleControllerAudio{
            caps.controllerAudioEnabled, caps.controllerAudioMic, caps.controllerAudioSpeaker,
            caps.controllerAudioHapticAudio};
    }
    if (catalog.has_value()) { out.catalogVersion = catalog->catalogVersion; }
    return out;
}

std::optional<composer::BundleAck> bundleAckOf(const net::SatelliteClient& client) {
    const auto ack = client.latestHeartbeatAck();
    if (!ack.has_value()) { return std::nullopt; }
    return composer::BundleAck{ack->backendAvailable, static_cast<int>(ack->totalActiveControllers),
                               static_cast<int>(ack->epoch), ack->activeBitmap};
}

std::optional<composer::BundleRtt> bundleRttOf(const net::SatelliteClient& client) {
    const reducer::LatencySummary latency = client.latencySummary();
    if (latency.samples <= 0) { return std::nullopt; }
    return composer::BundleRtt{latency.rttP50Ms, latency.rttP99Ms, latency.samples};
}

composer::BundleInputState
bundleInputStateOf(const input::GamepadInputProcessor::DeviceState& state) {
    return composer::BundleInputState{state.wButtons, state.lx, state.ly, state.rx,
                                      state.ry,       state.lt, state.rt, state.extButtons};
}

composer::BundleBluetooth bundleBluetoothOf(const input::SDLGamepadBridge::Device& pad) {
    const input::TransportLayer layer =
        source::readTransportLayer(pad.bluetoothOrigin, pad.hidNode);
    return composer::BundleBluetooth{"hid", std::string(input::transportLayerToken(layer))};
}

void addDescriptorFacts(composer::BundleHardware& hw, const diagnostics::UsbHardwareFacts& facts) {
    hw.bcdDevice = facts.bcdDevice;
    if (!facts.raw.configuration.empty()) { hw.interfaces = facts.interfaces; }
    hw.descriptorSha256 = diagnostics::rawDescriptorsSha256(facts);
}

std::string moonlightDeviceName(int deviceType) {
    switch (deviceType) {
    case moonproto::kControllerTypeXbox:
        return "xbox";
    case moonproto::kControllerTypePs:
        return "playStation";
    case moonproto::kControllerTypeNintendo:
        return "nintendo";
    default:
        return "auto";
    }
}

struct LaneRow {
    diagnostics::OutputLane lane;
    reducer::FeedbackKind kind;
    composer::BundleLane composer::BundleOutput::* field;
};

constexpr std::array<LaneRow, 5> kLaneRows{{
    {diagnostics::OutputLane::Rumble, reducer::FeedbackKind::Rumble,
     &composer::BundleOutput::rumble},
    {diagnostics::OutputLane::Lightbar, reducer::FeedbackKind::Lightbar,
     &composer::BundleOutput::lightbar},
    {diagnostics::OutputLane::PlayerLeds, reducer::FeedbackKind::PlayerLeds,
     &composer::BundleOutput::playerLeds},
    {diagnostics::OutputLane::TriggerEffects, reducer::FeedbackKind::TriggerEffects,
     &composer::BundleOutput::triggerEffects},
    {diagnostics::OutputLane::MicLed, reducer::FeedbackKind::MicLed,
     &composer::BundleOutput::micLed},
}};

std::optional<composer::BundleOutput> bundleOutputOf(const DiagnosticsBundleInputs& in,
                                                     const models::ControllerSlot& slot) {
    if (in.router == nullptr) { return std::nullopt; }
    const reducer::SlotFeedbackInputs feedback = in.router->feedbackInputs(slot.id);
    composer::BundleOutput output;
    for (const LaneRow& row : kLaneRows) {
        const reducer::FeedbackTarget target = reducer::resolveFeedbackTarget(feedback, row.kind);
        const diagnostics::LaneSample sample = in.router->laneSample(slot.id, row.lane);
        output.*row.field =
            composer::BundleLane{std::string(diagnostics::feedbackTargetToken(target)), sample};
    }
    const audio::PadAudioRoute route = in.router->audioRouteForSlot(slot.id);
    const std::string slotId = slot.id.toStdString();
    if (in.speakerEngine != nullptr) {
        if (route.speaker) {
            const bool playing =
                in.speakerEngine->playingFor(slotId, source::audio::PlayoutLane::Speaker);
            const bool refused =
                in.speakerEngine->playbackRefused(slotId, source::audio::PlayoutLane::Speaker,
                                                  route.playbackDeviceName, route.playbackChannels);
            output.speaker =
                composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
        }
        if (route.haptics) {
            const bool playing =
                in.speakerEngine->playingFor(slotId, source::audio::PlayoutLane::Haptic);
            const bool refused =
                in.speakerEngine->playbackRefused(slotId, source::audio::PlayoutLane::Haptic,
                                                  route.playbackDeviceName, route.playbackChannels);
            output.haptics =
                composer::BundleVoice{diagnostics::voiceStateOf(playing, refused), true};
        }
    }
    return output;
}

composer::BundleController bundleControllerOf(const DiagnosticsBundleInputs& in,
                                              const models::ControllerSlot& slot) {
    composer::BundleController c;
    const auto identity = in.attachedIdentity ? in.attachedIdentity(slot.id) : std::nullopt;
    if (identity.has_value() && identity->record.has_value()) {
        c.record = identity->record->id;
        c.verification =
            std::string(controllerdb::verificationToken(identity->record->verification));
        c.expectMismatch = identity->mismatches;
    }
    c.transport = slot.bluetooth ? "bluetooth" : "usb";
    c.path = slot.usbDirect ? "direct" : "sdl";
    c.hardware.vendorId = static_cast<std::uint16_t>(slot.vendorId);
    c.hardware.productId = static_cast<std::uint16_t>(slot.productId);
    const std::optional<source::usb::UsbDeviceInfo> device =
        (slot.usbDirect && in.directDeviceFor) ? in.directDeviceFor(slot.id) : std::nullopt;
    if (device.has_value()) {
        c.hardware.product = device->product;
        c.hardware.manufacturer = device->manufacturer;
        c.hardware.endpointsRead = device->endpointsRead;
        c.hardware.endpointIn = endpointAddressOf(device->endpointInAddress);
        c.hardware.endpointOut = endpointAddressOf(device->endpointOutAddress);
        addDescriptorFacts(c.hardware, device->hardware);
        if (in.lastDirectWrite) { c.lastWrite = in.lastDirectWrite(slot.id); }
    } else {
        c.hardware.product = slot.name.toStdString();
    }
    if (in.padOutcomes != nullptr) {
        c.outcomes = in.padOutcomes->outcomesFor(slot.id.toStdString());
    }

    const std::string deviceId = slot.id.toStdString();
    composer::BundleInput padInput;
    if (in.processor != nullptr) {
        padInput.frames = in.processor->inputCounters(deviceId).gamepadEvents;
        const auto seen = in.processor->inspect(deviceId);
        if (seen.wire.has_value()) { padInput.last = bundleInputStateOf(*seen.wire); }
    }
    padInput.rateHz = slot.liveRates.gamepadHz;
    c.input = padInput;
    c.output = bundleOutputOf(in, slot);

    if (slot.bluetooth && in.bridge != nullptr) {
        for (const auto& pad : in.bridge->devices()) {
            if (pad.id == slot.id) { c.bluetooth = bundleBluetoothOf(pad); }
        }
    }
    return c;
}

composer::BundleSession bundleSessionOf(const DiagnosticsBundleInputs& in,
                                        const net::WifiConnection& conn) {
    const std::optional<models::CatalogDto> catalog =
        in.cachedCatalog ? in.cachedCatalog(conn.id()) : std::nullopt;
    const auto& caps = conn.lastCapabilities();
    composer::BundleSession session;
    for (const auto& report : conn.slotReports()) {
        composer::BundleSessionSlot slot;
        slot.index = report.controllerIndex;
        const auto identity =
            in.attachedIdentity ? in.attachedIdentity(report.slotId) : std::nullopt;
        if (identity.has_value() && identity->record.has_value()) {
            slot.record = identity->record->id;
        }
        slot.requestedType = controllerTypeName(catalog, report.requestedType);
        if (report.appliedType.has_value()) {
            slot.appliedType = controllerTypeName(catalog, *report.appliedType);
        }
        if (caps.has_value()) { slot.backend = nonEmpty(caps->backendId); }
        slot.result = nonEmpty(report.applyResult);
        slot.touchpadMode = std::string(proto::touchpadModeName(report.touchpadMode));
        session.controllerSlots.push_back(std::move(slot));
    }
    const auto client = conn.client();
    if (client) {
        session.ack = bundleAckOf(*client);
        session.rtt = bundleRttOf(*client);
        session.wire = client->wireCounts();
    }
    return session;
}

composer::BundleHost bundleSatelliteOf(const DiagnosticsBundleInputs& in,
                                       const composer::ConnectionRow& link) {
    const QString id = QString::fromStdString(link.id);
    const auto* conn = in.wifi != nullptr ? in.wifi->get(id) : nullptr;
    const HostSessionFacts session =
        conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
    composer::BundleHost host;
    host.kind = "satellite";
    host.protocol = session.live ? session.settledProtocol : 0;
    host.link = hostCardRow(link, session).value(QStringLiteral("chip")).toString().toStdString();
    host.mic = session.audio.mic;
    host.speaker = session.audio.speaker;
    host.hapticAudio = session.audio.hapticAudio;
    if (conn != nullptr) {
        host.session = bundleSessionOf(in, *conn);
        const auto& caps = conn->lastCapabilities();
        if (caps.has_value()) {
            const auto cat = in.cachedCatalog ? in.cachedCatalog(id) : std::nullopt;
            host.capabilities = bundleCapabilitiesOf(*caps, cat);
        }
    }
    if (conn != nullptr && isOlderDiagnosticsSatellite(*conn)) {
        host.snapshotError = diagnostics::SnapshotError::OlderSatellite;
        return host;
    }
    host.snapshotError = diagnostics::SnapshotError::Offline;
    const auto answered = in.hostSnapshots.find(link.id);
    if (answered != in.hostSnapshots.end()) {
        host.snapshotError = answered->second.error;
        host.hostSnapshot = answered->second.snapshot;
    }
    return host;
}

composer::BundleHost bundleMoonlightOf(const DiagnosticsBundleInputs& in,
                                       const source::moon::MoonlightRow& row) {
    composer::BundleHost host;
    host.kind = "moonlight";
    host.link = std::string(moonlight::hostPhaseToken(row.phase));
    host.grantsKnown = false;
    composer::BundleMoonlightInfo info;
    if (in.moonlight != nullptr) {
        info.appVersion = nonEmpty(in.moonlight->serverAppVersion(row.uuid));
    }
    host.version = info.appVersion;
    host.moonlight = info;
    composer::BundleSession session;
    if (in.moonlight != nullptr) {
        for (const QString& slotId : in.moonlight->boundSlots(row.uuid)) {
            composer::BundleSessionSlot slot;
            const auto identity = in.attachedIdentity ? in.attachedIdentity(slotId) : std::nullopt;
            if (identity.has_value() && identity->record.has_value()) {
                slot.record = identity->record->id;
            }
            const auto standing = in.moonlight->standingBinding(slotId);
            const int deviceType =
                standing.has_value() ? standing->controllerType : row.controllerType;
            slot.requestedType = moonlightDeviceName(deviceType);
            session.controllerSlots.push_back(std::move(slot));
        }
    }
    host.session = std::move(session);
    return host;
}

} // namespace

bool isOlderDiagnosticsSatellite(const net::WifiConnection& conn) {
    const auto& caps = conn.lastCapabilities();
    return caps.has_value() && diagnostics::isOlderSatellite(caps->serverVersion.toStdString());
}

composer::BundleFacts buildBundleFactsFromInputs(const DiagnosticsBundleInputs& in,
                                                 std::optional<composer::BundleReport> report,
                                                 const QString& reportSlotId) {
    composer::BundleFacts facts;
    facts.createdAtMs = QDateTime::currentMSecsSinceEpoch();
    facts.report = std::move(report);
    facts.appVersion = in.appVersion.toStdString();
    facts.flavor = installFlavor();
    facts.model = in.machine.model.toStdString();
    facts.os = in.machine.os.toStdString();
    facts.arch = in.machine.arch.toStdString();
    facts.power = in.power;
    facts.thermal = in.thermal;
    facts.usbHost = diagnostics::usbHostOf(source::usb::countRootHubs());
    facts.controllerDb = bundleDbOf(in.controllerDb);

    for (const models::ControllerSlot& slot : in.slotList) {
        composer::BundleController c = bundleControllerOf(in, slot);
        if (in.captureFor) { c.capture = in.captureFor(slot.id, reportSlotId); }
        facts.controllers.push_back(std::move(c));
    }
    for (const auto& link : in.connectionRows) {
        facts.hosts.push_back(bundleSatelliteOf(in, link));
        facts.hostLabels.push_back(link.label);
        facts.hostAddresses.push_back(link.ip);
    }
    for (const auto& row : in.moonlightRows) {
        if (!row.paired) { continue; }
        facts.hosts.push_back(bundleMoonlightOf(in, row));
        facts.hostLabels.push_back(row.name.toStdString());
        facts.hostAddresses.push_back(row.address.toStdString());
    }
    for (const QVariant& row : diagnosticsLogRows(in.diagnosticsLog)) {
        facts.log.push_back(bundleLogEventOf(row.toMap()));
    }
    return facts;
}

std::optional<composer::BundleReport> buildBundleReport(
    const QString& category, const QString& text, const QString& slotId,
    const std::function<QString(const QString&)>& effectiveSlotId,
    const std::function<const models::ControllerSlot*(const QString&)>& slotById,
    const std::function<std::optional<controllerdb::AttachedIdentity>(const QString&)>&
        attachedIdentity) {
    const auto known = diagnostics::reportCategoryFromToken(category.toStdString());
    const diagnostics::ReportCategory picked = known.value_or(diagnostics::ReportCategory::Other);
    composer::BundleReport report;
    report.category = std::string(diagnostics::reportCategoryToken(picked));
    report.text = text.trimmed().toStdString();
    const QString eff =
        (slotId.isEmpty() || !effectiveSlotId) ? QString() : effectiveSlotId(slotId);
    const models::ControllerSlot* slot = (eff.isEmpty() || !slotById) ? nullptr : slotById(eff);
    if (slot != nullptr) {
        const auto identity = attachedIdentity ? attachedIdentity(slot->id) : std::nullopt;
        const std::optional<std::string> record =
            identity.has_value() && identity->record.has_value()
                ? std::optional<std::string>(identity->record->id)
                : std::nullopt;
        report.controller = diagnostics::reportControllerOf(record, slot->name.toStdString());
    }
    return report;
}

} // namespace dish::qml
