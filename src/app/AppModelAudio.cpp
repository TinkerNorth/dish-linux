// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"

#include "core/input/UsbReportParsers.h"
#include "core/reducer/DirectPadKey.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dish {

namespace {

QString padSlotId(const reducer::DirectPadKey& pad) {
    return QString::fromStdString(reducer::directSlotId(pad));
}

} // namespace

void AppModel::onHostControllerAudioChanged(const QString& connId) {
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        if (it.value() == connId) { republishSlotCaps(it.key()); }
    }
}

reducer::HostAudioVerdict AppModel::hostControllerAudioFor(const QString& hostId) const {
    const auto* conn = wifi_->get(hostId);
    if (conn == nullptr) { return {}; } // conservative: no probe, no audio
    return {conn->hostMicAvailable(), conn->hostSpeakerAvailable(),
            conn->hostHapticAudioAvailable()};
}

audio::PadAudioRoute AppModel::audioRouteForSlot(const QString& slotId) const {
    return router_->audioRouteForSlot(slotId);
}

void AppModel::resolveAudioRoutes() {
    if (usbManager_ == nullptr) { return; }
    std::vector<audio::AudioPadCandidate> pads;
    for (const auto& [key, c] : usbManager_->controllers()) {
        // Every USB pad the raw-HID gateway enumerated, whichever path owns
        // its HID interface: the record carries the pad's own iProduct string
        // read off the device, and the audio function it is matched against
        // belongs to the OS on both paths. Bluetooth pads never get a record
        // (the gateway skips them), so nothing here can name a BT pad.
        if (!c.usbPresent) { continue; }
        const auto parser = pinnedModelOf(c.vendorId, c.productId).parser;
        pads.push_back(audio::AudioPadCandidate{c.vendorId, c.productId, c.name,
                                                input::usbparse::parserHasUsbAudio(parser),
                                                input::usbparse::parserHasHapticLanes(parser)});
    }
    // The channel query is per matched endpoint, not per device: this runs on
    // every USB poll, and asking the audio stack about every sound card each
    // time would be the expensive part of an otherwise cheap compare.
    auto routes = audio::resolvePadAudioRoutes(
        pads, audioGateway_.captureDeviceNames(), audioGateway_.playbackDeviceNames(),
        [this](const std::string& name) { return audioGateway_.playbackDeviceChannels(name); });
    if (!router_->setPadAudioRoutes(std::move(routes))) { return; }
    // The caps fold reads the routes, so every bound slot's descriptor has to
    // re-fold and re-PUT — this is the "an endpoint appeared/vanished
    // re-declares the slot" edge, and re-binding is the machinery that
    // already exists for it (attachSlot detects the change and converges via
    // the per-controller PUT; an unchanged fold is a no-op there).
    const auto bindings = hub_->bindings();
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) { republishSlotCaps(it.key()); }
    rebuild();
}

void AppModel::republishSlotCaps(const QString& slotId) {
    const auto bound = hub_->boundConnection(slotId);
    if (!bound.has_value()) { return; }
    hub_->bind(slotId, bound->id);
}

void AppModel::republishSlotCapsLater(const audio::RefusedSlots& slotIds) {
    for (const auto& slotId : slotIds) {
        const QString id = QString::fromStdString(slotId);
        QMetaObject::invokeMethod(
            this, [this, id] { republishSlotCaps(id); }, Qt::QueuedConnection);
    }
}

net::WifiConnection* AppModel::boundWifiConnection(const QString& slotId) const {
    const QString connId = hub_->bindings().value(slotId);
    if (connId.isEmpty()) { return nullptr; }
    return wifi_->get(connId);
}

void AppModel::setSlotMicMuted(const QString& slotId, bool muted) {
    if (slotId.isEmpty()) { return; }
    micMuteStore_.setMuted(slotId.toStdString(), muted);
    const auto pad = reducer::parseDirectSlotId(slotId.toStdString());
    if (pad.has_value() && usbManager_ != nullptr) {
        // Keep the wire latch in step so kXusbMicMute holds the same state the
        // app shows; a no-op when the pad's own button was the writer.
        usbManager_->setPadMicMuted(*pad, muted);
    }
    // The lamp answers immediately and locally — a mute that waits on a host
    // round-trip feels dead. A host MSG_MIC_LED landing later repaints it
    // (last writer wins on the PAD; the UI keeps showing the local truth).
    actuateMicLed(slotId, muted ? proto::kMicLedStateOn : proto::kMicLedStateOff);
    // Restamps the slot card and re-runs the engine reconcile: muted closes
    // the capture device, unmuted reopens it.
    rebuild();
}

void AppModel::toggleSlotMicMute(const QString& slotId) {
    if (slotId.isEmpty()) { return; }
    setSlotMicMuted(slotId, !micMuteStore_.isMuted(slotId.toStdString()));
}

void AppModel::toggleAllMics() {
    // The order is decided against the fold as it stands before the first
    // write: setSlotMicMuted rebuilds, and the rebuild moves the fold.
    const auto order = reducer::micToggleAllFor(armedMicSlotIds_, capturingMicSlots_);
    if (!order.has_value()) { return; }
    for (const auto& slotId : order->slotIds) {
        setSlotMicMuted(QString::fromStdString(slotId), order->muted);
    }
}

void AppModel::onPadMicMuteChanged(const reducer::DirectPadKey& pad, bool muted) {
    // The latch already moved (the decoder owns it); this mirrors the store,
    // drives the lamp and reconciles the engines through the same single door
    // the UI click uses.
    setSlotMicMuted(padSlotId(pad), muted);
}

// Faltering counts as streaming: it is a session riding out missed acks, and tearing audio down
// two seconds before the input stream would flap on every blip.
static bool audioIsStreaming(const net::SessionState state) {
    return state == net::SessionState::Live || state == net::SessionState::Faltering;
}

// The width a voice opens the route's endpoint at: the endpoint's own when the stack reported
// one, so a 4-channel pad gets its stereo on the speaker pair and not spread across the
// actuators; the wire's stereo otherwise. The refusal ledger is keyed on the same figure.
static int playbackWidthOf(const audio::PadAudioRoute& route) {
    return route.playbackChannels > 0 ? route.playbackChannels : proto::kAudioSpeakerChannels;
}

audio::AudioSlotFacts AppModel::micFactsFor(const QString& slotId,
                                            const net::WifiConnection& conn) const {
    const std::string id = slotId.toStdString();
    audio::AudioSlotFacts mic;
    mic.streaming = audioIsStreaming(conn.state());
    mic.toggleOn = micEnabledStore_.isEnabled(id);
    mic.routeMatched = slotCarriesMicSource(slotId);
    mic.hostCarries = conn.hostMicAvailable();
    mic.muted = micMuteStore_.isMuted(id);
    return mic;
}

// The haptic lanes share the speaker's toggle (one endpoint, one switch) but have their own route
// fact and their own host verdict: a host with the speaker off and haptics on still streams them.
audio::AudioSlotFacts AppModel::speakerFactsFor(const QString& slotId,
                                                const net::WifiConnection& conn) const {
    audio::AudioSlotFacts speaker;
    speaker.streaming = audioIsStreaming(conn.state());
    speaker.toggleOn = speakerEnabledStore_.isEnabled(slotId.toStdString());
    speaker.routeMatched = slotCarriesSpeakerSink(slotId);
    speaker.hostCarries = conn.hostSpeakerAvailable();
    return speaker;
}

audio::AudioSlotFacts AppModel::hapticFactsFor(const QString& slotId,
                                               const net::WifiConnection& conn) const {
    audio::AudioSlotFacts haptic;
    haptic.streaming = audioIsStreaming(conn.state());
    haptic.toggleOn = speakerEnabledStore_.isEnabled(slotId.toStdString());
    haptic.routeMatched = slotCarriesHapticSink(slotId);
    haptic.hostCarries = conn.hostHapticAudioAvailable();
    return haptic;
}

// The hub folds these at bind, with the binding already published, so the bound connection is
// the one the slot is being attached to. An unbound slot promises nothing.
bool AppModel::micCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused = micEngine_.captureRefused(slotId.toStdString(), route.captureDeviceName);
    return audio::audioCapAdvertised(audio::audioCapFactsOf(micFactsFor(slotId, *conn), refused));
}

bool AppModel::speakerCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused =
        speakerEngine_.playbackRefused(slotId.toStdString(), source::audio::PlayoutLane::Speaker,
                                       route.playbackDeviceName, playbackWidthOf(route));
    return audio::audioCapAdvertised(
        audio::audioCapFactsOf(speakerFactsFor(slotId, *conn), refused));
}

bool AppModel::hapticAudioCapAdvertised(const QString& slotId) const {
    const net::WifiConnection* conn = boundWifiConnection(slotId);
    if (conn == nullptr) { return false; }
    const audio::PadAudioRoute route = audioRouteForSlot(slotId);
    const bool refused =
        speakerEngine_.playbackRefused(slotId.toStdString(), source::audio::PlayoutLane::Haptic,
                                       route.playbackDeviceName, playbackWidthOf(route));
    return audio::audioCapAdvertised(
        audio::audioCapFactsOf(hapticFactsFor(slotId, *conn), refused));
}

void AppModel::collectMicForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                                 const audio::PadAudioRoute& route, AudioReconcile& out) const {
    const std::string slotId = s.id.toStdString();
    const audio::AudioSlotFacts mic = micFactsFor(s.id, conn);

    // The app-wide indicator folds the same facts with mute set aside: a muted slot still has a
    // microphone the user must be able to find.
    audio::AudioSlotFacts armed = mic;
    armed.muted = false;
    const bool isCapturing = audio::micCaptureEligible(mic);
    if (audio::micCaptureEligible(armed)) {
        out.armedMicSlotIds.push_back(slotId);
        if (isCapturing) { ++out.capturingMicSlots; }
    }
    if (!isCapturing) { return; }

    source::audio::MicCaptureTarget target;
    target.slotId = slotId;
    target.captureDeviceName = route.captureDeviceName;
    auto sender = router_->micSenderForSlot(s.id);
    if (!sender) { return; }
    target.send = std::move(sender);
    out.micTargets.push_back(std::move(target));
}

// Null when the slot is unbound, and null when it is bound but the host has not yet answered with
// the controller index every audio frame is addressed by.
std::optional<source::audio::SpeakerVoiceTarget>
AppModel::speakerVoiceFor(const models::ControllerSlot& s, net::WifiConnection& conn,
                          const audio::PadAudioRoute& route,
                          source::audio::PlayoutLane lane) const {
    if (!s.boundConnectionId.has_value()) { return std::nullopt; }
    const auto descriptor = conn.descriptorFor(s.id);
    if (!descriptor.has_value()) { return std::nullopt; }
    source::audio::SpeakerVoiceTarget voice;
    voice.connectionId = s.boundConnectionId->toStdString();
    voice.controllerIndex = descriptor->ctrlIdx;
    voice.slotId = s.id.toStdString();
    voice.playbackDeviceName = route.playbackDeviceName;
    voice.lane = lane;
    voice.deviceChannels = playbackWidthOf(route);
    return voice;
}

void AppModel::collectSpeakerForSlot(const models::ControllerSlot& s, net::WifiConnection& conn,
                                     const audio::PadAudioRoute& route, AudioReconcile& out) const {
    if (audio::speakerPlayoutEligible(speakerFactsFor(s.id, conn))) {
        if (auto voice = speakerVoiceFor(s, conn, route, source::audio::PlayoutLane::Speaker)) {
            out.speakerVoices.push_back(std::move(*voice));
        }
    }
    if (audio::speakerPlayoutEligible(hapticFactsFor(s.id, conn))) {
        if (auto voice = speakerVoiceFor(s, conn, route, source::audio::PlayoutLane::Haptic)) {
            out.speakerVoices.push_back(std::move(*voice));
        }
    }
}

// A departed device's voices and captures close first, so a replug that lands between two route
// resolves never keeps a dead handle; then the routes re-resolve and the engines re-converge,
// whether or not the routes read the same by name. The device's refusals leave with it, and the
// slots that lost one re-fold AFTER the reconcile, so a device that came back and refused again is
// on record before its descriptor is read: one PUT with the right answer, not one on and one off.
void AppModel::onAudioDevicesChanged() {
    const audio::RefusedSlots lapsedPlayout =
        speakerEngine_.closeOnDevicesAbsent(audioGateway_.playbackDeviceNames());
    const audio::RefusedSlots lapsedCapture =
        micEngine_.closeOnDevicesAbsent(audioGateway_.captureDeviceNames());
    resolveAudioRoutes();
    reconcileAudioEngines();
    for (const auto& slotId : lapsedPlayout) { republishSlotCaps(QString::fromStdString(slotId)); }
    for (const auto& slotId : lapsedCapture) { republishSlotCaps(QString::fromStdString(slotId)); }
}

// Any bound USB pad, Direct or Standard: the engines talk to the pad's audio endpoints, which the
// OS presents whichever path owns HID. A Bluetooth pad has no route to find, so it is skipped
// before the lookup rather than after.
net::WifiConnection* AppModel::audioConnectionFor(const models::ControllerSlot& s) const {
    if (s.bluetooth || !s.boundConnectionId.has_value()) { return nullptr; }
    return wifi_->get(*s.boundConnectionId);
}

void AppModel::reconcileAudioEngines() {
    AudioReconcile out;
    for (const auto& s : state_.slotList) {
        auto* conn = audioConnectionFor(s);
        if (conn == nullptr) { continue; }
        const auto route = audioRouteForSlot(s.id);
        collectMicForSlot(s, *conn, route, out);
        collectSpeakerForSlot(s, *conn, route, out);
    }

    // A refusal that appeared or lapsed moves the slot's caps, and the descriptor follows: the
    // host turns the haptics into rumble, or stops streaming into a voice that is not there.
    republishSlotCapsLater(micEngine_.reconcile(out.micTargets));
    republishSlotCapsLater(speakerEngine_.reconcile(out.speakerVoices));

    armedMicSlotIds_ = std::move(out.armedMicSlotIds);
    capturingMicSlots_ = out.capturingMicSlots;
    micIndicator_ =
        reducer::micIndicatorFor(static_cast<int>(armedMicSlotIds_.size()), capturingMicSlots_);
    micIndicatorObs_.set(micIndicator_);
}

} // namespace dish
