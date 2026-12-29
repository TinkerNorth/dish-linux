// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Models.h"

namespace dish::models {

namespace {

QString optString(const QJsonObject& obj, const char* key) {
    const auto v = obj.value(QLatin1String(key));
    return v.isString() ? v.toString() : QString();
}

int intOr(const QJsonObject& obj, const char* key, int fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (v.isDouble()) { return v.toInt(fallback); }
    return fallback;
}

double doubleOr(const QJsonObject& obj, const char* key, double fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (v.isDouble()) { return v.toDouble(fallback); }
    return fallback;
}

bool boolOr(const QJsonObject& obj, const char* key, bool fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (v.isBool()) { return v.toBool(fallback); }
    return fallback;
}

void setIfNonEmpty(std::optional<QString>& slot, const QJsonObject& obj, const char* key) {
    if (auto v = optString(obj, key); !v.isEmpty()) { slot = v; }
}

// Inverse of ControllerDescriptor::toJson's caps fold. Unknown keys are ignored
// so a newer server can add caps without breaking older clients.
std::uint16_t capsWordFromJson(const QJsonObject& caps) {
    std::uint16_t word = 0;
    if (boolOr(caps, "rumble", false)) { word |= proto::kCapRumble; }
    if (boolOr(caps, "motion", false)) { word |= proto::kCapMotion; }
    if (boolOr(caps, "analogTriggers", false)) { word |= proto::kCapAnalogTriggers; }
    if (boolOr(caps, "lightbar", false)) { word |= proto::kCapLightbar; }
    if (boolOr(caps, "triggerEffects", false)) { word |= proto::kCapTriggerEffects; }
    if (boolOr(caps, "playerLeds", false)) { word |= proto::kCapPlayerLeds; }
    if (boolOr(caps, "mic", false)) { word |= proto::kCapMic; }
    if (boolOr(caps, "speaker", false)) { word |= proto::kCapSpeaker; }
    if (boolOr(caps, "hapticAudio", false)) { word |= proto::kCapHapticAudio; }
    if (boolOr(caps, "extendedButtons", false)) { word |= proto::kCapExtendedButtons; }
    return word;
}

HostCapabilityDto hostCapabilityFromJson(const QJsonObject& obj) {
    HostCapabilityDto d;
    d.supported = boolOr(obj, "supported", false);
    const auto avail = obj.value(QLatin1String("available"));
    if (avail.isBool()) { d.available = avail.toBool(); }
    return d;
}

} // namespace

QJsonObject DiscoveredServer::toJson() const {
    QJsonObject obj{
        {"name", name},         {"ip", ip},
        {"udpPort", udpPort},   {"pairPort", pairPort},
        {"httpPort", httpPort}, {"machineId", machineId},
    };
    if (!macAddress.isEmpty()) { obj.insert("macAddress", macAddress); }
    return obj;
}

DiscoveredServer DiscoveredServer::fromJson(const QJsonObject& obj) {
    DiscoveredServer s;
    s.name = optString(obj, "name");
    s.ip = optString(obj, "ip");
    s.udpPort = intOr(obj, "udpPort", kDefaultUdpPort);
    s.pairPort = intOr(obj, "pairPort", kDefaultPairPort);
    s.httpPort = intOr(obj, "httpPort", kDefaultHttpPort);
    // The beacon calls it "machineId", mDNS TXT calls it "mid". Accept either so
    // both discovery transports populate the keying identity.
    s.machineId = optString(obj, "machineId");
    if (s.machineId.isEmpty()) { s.machineId = optString(obj, "mid"); }
    s.macAddress = optString(obj, "macAddress");
    if (s.macAddress.isEmpty()) { s.macAddress = optString(obj, "mac"); }
    return s;
}

PairResponse PairResponse::fromJson(const QJsonObject& obj) {
    PairResponse r;
    r.ok = boolOr(obj, "ok", false);
    r.pending = boolOr(obj, "pending", false);
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    setIfNonEmpty(r.sharedKey, obj, "sharedKey");
    r.pinBurned = boolOr(obj, "pinBurned", false) ||
                  (r.error.has_value() && *r.error == QLatin1String("pinBurned")) ||
                  (r.code.has_value() && *r.code == QLatin1String("PIN_BURNED"));
    r.retryAfterSec = std::max(0, intOr(obj, "retryAfterSec", 0));
    r.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    // Only on the 409 body; 0 means the server did not name a range.
    r.supportedProtocol = intOr(obj, "supported", 0);
    r.supportedProtocolMin = intOr(obj, "supportedMin", 0);
    // A JSON body parsed, so the server is reachable even when ok=false.
    // HTTPClient sets reachable=false on every network-error path.
    r.reachable = true;
    return r;
}

PairResponse PairResponse::fromStatusJson(const QJsonObject& obj) {
    PairResponse r;
    r.ok = boolOr(obj, "ok", false);
    if (auto st = optString(obj, "status"); !st.isEmpty()) { r.status = st; }
    setIfNonEmpty(r.sharedKey, obj, "sharedKey");
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.pinBurned = boolOr(obj, "pinBurned", false) ||
                  (r.error.has_value() && *r.error == QLatin1String("pinBurned")) ||
                  (r.code.has_value() && *r.code == QLatin1String("PIN_BURNED"));
    r.retryAfterSec = std::max(0, intOr(obj, "retryAfterSec", 0));
    r.reachable = true;
    return r;
}

ControllerApplyDto ControllerApplyDto::fromJson(const QJsonObject& obj) {
    ControllerApplyDto d;
    constexpr int kMissingControllerIndex = -1;
    d.ctrlIdx = intOr(obj, "ctrlIdx", kMissingControllerIndex);
    d.result = optString(obj, "result");
    d.resultCode = proto::applyResultFromName(d.result.toStdString());
    d.appliedType = intOr(obj, "appliedType", proto::kControllerTypeXbox);
    const auto motion = obj.value(QLatin1String("motion")).toObject();
    d.motionSinkSupportedForType = boolOr(motion, "sinkSupportedForType", false);
    d.motionBackendOk = boolOr(motion, "backendOk", false);
    return d;
}

HostFeatureGrant HostFeatureGrant::fromJson(const QJsonObject& obj) {
    HostFeatureGrant g;
    g.granted = boolOr(obj, "granted", false);
    if (auto reason = optString(obj, "reason"); !reason.isEmpty()) { g.reason = reason; }
    return g;
}

SessionResponse SessionResponse::fromJson(const QJsonObject& obj) {
    SessionResponse r;
    setIfNonEmpty(r.connectionId, obj, "connectionId");
    setIfNonEmpty(r.token, obj, "token");
    setIfNonEmpty(r.sessionSalt, obj, "sessionSalt");
    r.epoch = intOr(obj, "epoch", 0);
    r.maxControllers = intOr(obj, "maxControllers", 16);
    r.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    // Only on the 409 body; 0 means the server did not name a range.
    r.supportedProtocol = intOr(obj, "supported", 0);
    r.supportedProtocolMin = intOr(obj, "supportedMin", 0);
    for (const auto& v : obj.value(QLatin1String("controllers")).toArray()) {
        if (v.isObject()) { r.controllers.append(ControllerApplyDto::fromJson(v.toObject())); }
    }
    const auto hf = obj.value(QLatin1String("hostFeatures")).toObject();
    r.mouseControl = HostFeatureGrant::fromJson(hf.value(QLatin1String("mouseControl")).toObject());
    r.keyboardControl =
        HostFeatureGrant::fromJson(hf.value(QLatin1String("keyboardControl")).toObject());
    r.clipboard = HostFeatureGrant::fromJson(hf.value(QLatin1String("clipboard")).toObject());
    const auto screenVal = hf.value(QLatin1String("screen"));
    if (screenVal.isObject()) {
        r.screen = HostFeatureGrant::fromJson(screenVal.toObject());
        r.screenGrantPresent = true;
    }
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.reachable = true;
    return r;
}

ControllerPutResponse ControllerPutResponse::fromJson(const QJsonObject& obj) {
    ControllerPutResponse r;
    r.epoch = intOr(obj, "epoch", 0);
    const auto ctrl = obj.value(QLatin1String("controller"));
    if (ctrl.isObject()) { r.controller = ControllerApplyDto::fromJson(ctrl.toObject()); }
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.reachable = true;
    return r;
}

SessionViewControllerDto SessionViewControllerDto::fromJson(const QJsonObject& obj) {
    SessionViewControllerDto d;
    d.ctrlIdx = intOr(obj, "ctrlIdx", 0);
    d.active = boolOr(obj, "active", false);
    d.appliedType = intOr(obj, "appliedType", proto::kControllerTypeXbox);
    d.touchpadMode = optString(obj, "touchpadMode");
    const auto caps = obj.value(QLatin1String("caps"));
    if (caps.isObject()) {
        d.caps = capsWordFromJson(caps.toObject());
        d.capsPresent = true;
    }
    const auto motion = obj.value(QLatin1String("motion"));
    if (motion.isObject()) {
        const auto mo = motion.toObject();
        const auto sink = mo.value(QLatin1String("sinkSupportedForType"));
        if (sink.isBool()) { d.motionSinkSupportedForType = sink.toBool(); }
        const auto ok = mo.value(QLatin1String("backendOk"));
        if (ok.isBool()) { d.motionBackendOk = ok.toBool(); }
    }
    return d;
}

SessionViewDto SessionViewDto::fromJson(const QJsonObject& obj) {
    SessionViewDto r;
    setIfNonEmpty(r.connectionId, obj, "connectionId");
    r.epoch = intOr(obj, "epoch", 0);
    r.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    r.maxControllers = intOr(obj, "maxControllers", 16);
    for (const auto& v : obj.value(QLatin1String("controllers")).toArray()) {
        if (v.isObject()) {
            r.controllers.append(SessionViewControllerDto::fromJson(v.toObject()));
        }
    }
    const auto hf = obj.value(QLatin1String("hostFeatures")).toObject();
    r.mouseControl = HostFeatureGrant::fromJson(hf.value(QLatin1String("mouseControl")).toObject());
    r.keyboardControl =
        HostFeatureGrant::fromJson(hf.value(QLatin1String("keyboardControl")).toObject());
    r.clipboard = HostFeatureGrant::fromJson(hf.value(QLatin1String("clipboard")).toObject());
    const auto screenVal = hf.value(QLatin1String("screen"));
    if (screenVal.isObject()) {
        r.screen = HostFeatureGrant::fromJson(screenVal.toObject());
        r.screenGrantPresent = true;
    }
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.reachable = true;
    return r;
}

namespace {

// The one backend the host is actually using, named separately from the list below it: a host may
// know of several and be running only this one.
void readActiveBackend(const QJsonObject& obj, CapabilitiesDto& c) {
    const auto backendVal = obj.value(QLatin1String("backend"));
    if (!backendVal.isObject()) { return; }
    const auto backend = backendVal.toObject();
    c.backendId = optString(backend, "id");
    c.backendSupported = boolOr(backend, "supported", false);
    c.backendAvailable = boolOr(backend, "available", false);
    c.hasBackendBlock = !c.backendId.isEmpty();
    if (auto ec = optString(backend, "errorCode"); !ec.isEmpty()) { c.backendErrorCode = ec; }
}

// Every backend the host knows of, in its own order. Entries that are not objects are skipped
// rather than appended empty, so a malformed one cannot present itself as an unnamed backend.
void readBackendList(const QJsonObject& obj, CapabilitiesDto& c) {
    for (const auto& v : obj.value(QLatin1String("backends")).toArray()) {
        if (!v.isObject()) { continue; }
        const auto bo = v.toObject();
        CapabilitiesBackendDto b;
        b.id = optString(bo, "id");
        b.supported = boolOr(bo, "supported", false);
        b.available = boolOr(bo, "available", false);
        b.audio = boolOr(bo, "audio", false);
        c.backends.append(b);
    }
}

// PRESENCE, not truthiness: an absent block is UNKNOWN and falls back to the per-backend audio flag
// (reducer/HostAudioVerdict.h), while a present block with false fields is a host that switched
// audio off. The two are different answers and `hasControllerAudioBlock` is what tells them apart.
void readControllerAudio(const QJsonObject& obj, CapabilitiesDto& c) {
    const auto controllerAudio = obj.value(QLatin1String("controllerAudio"));
    if (!controllerAudio.isObject()) { return; }
    const auto ao = controllerAudio.toObject();
    c.hasControllerAudioBlock = true;
    c.controllerAudioEnabled = boolOr(ao, "enabled", false);
    c.controllerAudioMic = boolOr(ao, "mic", false);
    c.controllerAudioSpeaker = boolOr(ao, "speaker", false);
    // Protocol 3; absent on an older host, which reads false: that host never sends the stream
    // either.
    c.controllerAudioHapticAudio = boolOr(ao, "hapticAudio", false);
}

// Same presence rule as the block above: `hasHostBlock` separates a host that answered "none of
// these" from one too old to have been asked.
void readHostBlock(const QJsonObject& obj, CapabilitiesDto& c) {
    const auto host = obj.value(QLatin1String("host"));
    if (!host.isObject()) { return; }
    const auto ho = host.toObject();
    c.hasHostBlock = true;
    c.hostCatalog = hostCapabilityFromJson(ho.value(QLatin1String("catalog")).toObject());
    c.hostMouseControl = hostCapabilityFromJson(ho.value(QLatin1String("mouseControl")).toObject());
    c.hostKeyboardControl =
        hostCapabilityFromJson(ho.value(QLatin1String("keyboardControl")).toObject());
    c.hostClipboard = hostCapabilityFromJson(ho.value(QLatin1String("clipboard")).toObject());
    c.hostTouchPen = hostCapabilityFromJson(ho.value(QLatin1String("touchPen")).toObject());
    c.hostRumble = hostCapabilityFromJson(ho.value(QLatin1String("rumble")).toObject());
    const auto power = ho.value(QLatin1String("power"));
    if (power.isObject()) {
        const auto po = power.toObject();
        c.hostPowerSleepSupported = boolOr(po, "sleepSupported", false);
        c.hostPowerSleepAllowed = boolOr(po, "sleepAllowed", false);
    }
    const auto gs = ho.value(QLatin1String("gamestreamHost"));
    if (gs.isObject()) {
        const auto go = gs.toObject();
        c.hostGamestreamEnabled = boolOr(go, "enabled", false);
        c.hostGamestreamHttpPort = intOr(go, "httpPort", 47989);
        c.hostGamestreamHttpsPort = intOr(go, "httpsPort", 47984);
    }
    const auto screen = ho.value(QLatin1String("screen"));
    if (screen.isObject()) {
        const auto screenObj = screen.toObject();
        c.hasHostScreen = true;
        c.hostScreen = hostCapabilityFromJson(screenObj);
        c.hostScreenDetail = HostScreenCapabilitiesDto::fromJson(screenObj);
    }
    const auto sound = ho.value(QLatin1String("sound"));
    if (sound.isObject()) {
        const auto soundObj = sound.toObject();
        c.hasHostSound = true;
        c.hostSound = hostCapabilityFromJson(soundObj);
        c.hostSoundDetail = HostSoundCapabilitiesDto::fromJson(soundObj);
    }
}

} // namespace

HostStrategyOptionDto HostStrategyOptionDto::fromJson(const QJsonObject& obj) {
    HostStrategyOptionDto s;
    s.id = optString(obj, "id");
    s.supported = boolOr(obj, "supported", false);
    s.available = boolOr(obj, "available", false);
    setIfNonEmpty(s.reason, obj, "reason");
    return s;
}

HostVirtualDisplayDriverDto HostVirtualDisplayDriverDto::fromJson(const QJsonObject& obj) {
    HostVirtualDisplayDriverDto d;
    d.id = optString(obj, "id");
    d.installed = boolOr(obj, "installed", false);
    setIfNonEmpty(d.version, obj, "version");
    setIfNonEmpty(d.bundledVersion, obj, "bundledVersion");
    d.versionState = optString(obj, "versionState");
    d.inDriverEncode = boolOr(obj, "inDriverEncode", false);
    d.maxRefreshHz = intOr(obj, "maxRefreshHz", 0);
    return d;
}

HostDisplayDto HostDisplayDto::fromJson(const QJsonObject& obj) {
    HostDisplayDto d;
    d.id = optString(obj, "id");
    d.label = optString(obj, "label");
    d.width = intOr(obj, "width", 0);
    d.height = intOr(obj, "height", 0);
    d.refreshHz = intOr(obj, "refreshHz", 0);
    d.hdr10 = boolOr(obj, "hdr10", false);
    d.primary = boolOr(obj, "primary", false);
    d.isVirtual = boolOr(obj, "virtual", false);
    return d;
}

HostEncoderDto HostEncoderDto::fromJson(const QJsonObject& obj) {
    HostEncoderDto e;
    e.codec = optString(obj, "codec").trimmed().toLower();
    e.maxWidth = std::max(0, intOr(obj, "maxWidth", 0));
    e.maxHeight = std::max(0, intOr(obj, "maxHeight", 0));
    e.hdr10 = boolOr(obj, "hdr10", false);
    e.chroma444 = boolOr(obj, "chroma444", false);
    return e;
}

HostScreenCapabilitiesDto HostScreenCapabilitiesDto::fromJson(const QJsonObject& obj) {
    HostScreenCapabilitiesDto d;
    d.supported = boolOr(obj, "supported", false);
    const auto avail = obj.value(QLatin1String("available"));
    if (avail.isBool()) { d.available = avail.toBool(); }

    d.strategyConfigured = optString(obj, "strategyConfigured");
    if (d.strategyConfigured.isEmpty()) {
        d.strategyConfigured = optString(obj, "displayStrategy");
    }
    d.strategyActive = optString(obj, "strategyActive");
    if (d.strategyActive.isEmpty()) { d.strategyActive = optString(obj, "activeDisplayMode"); }

    for (const auto& v : obj.value(QLatin1String("strategies")).toArray()) {
        if (v.isObject()) { d.strategies.append(HostStrategyOptionDto::fromJson(v.toObject())); }
    }
    const auto vddVal = obj.value(QLatin1String("virtualDisplayDriver"));
    if (vddVal.isObject()) {
        d.virtualDisplayDriver = HostVirtualDisplayDriverDto::fromJson(vddVal.toObject());
    } else if (obj.value(QLatin1String("driverInstalled")).isBool()) {
        HostVirtualDisplayDriverDto vdd;
        vdd.installed = obj.value(QLatin1String("driverInstalled")).toBool();
        d.virtualDisplayDriver = vdd;
    }

    d.hdrMode = optString(obj, "hdrMode");
    d.hdr10Supported = boolOr(obj, "hdr10Supported", false);
    const auto hdrActVal = obj.value(QLatin1String("hdrActive"));
    if (hdrActVal.isBool()) { d.hdrActive = hdrActVal.toBool(); }
    d.matchClientMode = boolOr(obj, "matchClientMode", false);
    d.refreshMultiplier = optString(obj, "refreshMultiplier");
    d.blankPhysicalSupported = boolOr(obj, "blankPhysicalSupported", false);
    d.blankPhysicalEnabled = boolOr(obj, "blankPhysicalEnabled", false);
    d.encoderName = optString(obj, "encoderName");
    if (d.encoderName.isEmpty()) { d.encoderName = optString(obj, "encoderBackend"); }
    d.softwareEncoder = boolOr(obj, "softwareEncoder", false);

    for (const auto& v : obj.value(QLatin1String("displays")).toArray()) {
        if (v.isObject()) { d.displays.append(HostDisplayDto::fromJson(v.toObject())); }
    }

    for (const auto& v : obj.value(QLatin1String("codecs")).toArray()) {
        if (v.isString()) {
            const QString c = v.toString().trimmed().toLower();
            if (!c.isEmpty() && !d.codecs.contains(c)) { d.codecs.append(c); }
        }
    }
    for (const auto& v : obj.value(QLatin1String("encoders")).toArray()) {
        if (v.isObject()) {
            HostEncoderDto enc = HostEncoderDto::fromJson(v.toObject());
            if (!enc.codec.isEmpty() && !d.codecs.contains(enc.codec)) {
                d.codecs.append(enc.codec);
            }
            if (enc.chroma444) { d.chroma444 = true; }
            if (enc.codec == QLatin1String("pyrowave")) { d.pyrowave = true; }
            d.encoders.append(std::move(enc));
        }
    }
    if (obj.contains(QLatin1String("chroma444"))) {
        d.chroma444 = boolOr(obj, "chroma444", d.chroma444);
    }
    if (obj.contains(QLatin1String("pyrowave"))) {
        d.pyrowave = boolOr(obj, "pyrowave", d.pyrowave);
    }
    d.virtualDisplayMaxWidth = std::max(0, intOr(obj, "virtualDisplayMaxWidth", 0));
    d.virtualDisplayMaxHeight = std::max(0, intOr(obj, "virtualDisplayMaxHeight", 0));
    d.virtualDisplayMaxRefreshHz = std::max(0, intOr(obj, "virtualDisplayMaxRefreshHz", 0));
    d.physicalMaxRefreshHz = std::max(0, intOr(obj, "physicalMaxRefreshHz", 0));
    d.liveReconfigureSupported = boolOr(obj, "liveReconfigureSupported", true);
    for (const auto& v : obj.value(QLatin1String("pacingModes")).toArray()) {
        if (v.isString()) {
            const QString pm = v.toString().trimmed().toLower();
            if (!pm.isEmpty() && !d.pacingModes.contains(pm)) { d.pacingModes.append(pm); }
        }
    }
    d.hasD103Metadata =
        obj.contains(QLatin1String("codecs")) || obj.contains(QLatin1String("encoders")) ||
        obj.contains(QLatin1String("chroma444")) || obj.contains(QLatin1String("pyrowave")) ||
        obj.contains(QLatin1String("virtualDisplayMaxWidth")) ||
        obj.contains(QLatin1String("virtualDisplayMaxHeight")) ||
        obj.contains(QLatin1String("virtualDisplayMaxRefreshHz")) ||
        obj.contains(QLatin1String("physicalMaxRefreshHz")) ||
        obj.contains(QLatin1String("liveReconfigureSupported")) ||
        obj.contains(QLatin1String("pacingModes"));

    d.hasStrategyMetadata =
        !d.strategyConfigured.isEmpty() || !d.strategyActive.isEmpty() || !d.strategies.isEmpty() ||
        d.virtualDisplayDriver.has_value() || !d.hdrMode.isEmpty() || d.hdrActive.has_value() ||
        !d.encoderName.isEmpty() || obj.contains(QLatin1String("softwareEncoder")) ||
        obj.contains(QLatin1String("hdr10Supported"));
    return d;
}

HostSoundCapabilitiesDto HostSoundCapabilitiesDto::fromJson(const QJsonObject& obj) {
    HostSoundCapabilitiesDto d;
    d.supported = boolOr(obj, "supported", false);
    const auto avail = obj.value(QLatin1String("available"));
    if (avail.isBool()) { d.available = avail.toBool(); }

    d.strategyConfigured = optString(obj, "strategyConfigured");
    if (d.strategyConfigured.isEmpty()) { d.strategyConfigured = optString(obj, "soundStrategy"); }
    d.strategyActive = optString(obj, "strategyActive");
    const auto virtAudio = obj.value(QLatin1String("virtualAudioActive"));
    if (virtAudio.isBool()) {
        d.virtualAudioActive = virtAudio.toBool();
        if (d.strategyActive.isEmpty()) {
            d.strategyActive = *d.virtualAudioActive ? QStringLiteral("virtual_sink")
                                                     : QStringLiteral("loopback_shared");
        }
    }
    for (const auto& v : obj.value(QLatin1String("strategies")).toArray()) {
        if (v.isObject()) { d.strategies.append(HostStrategyOptionDto::fromJson(v.toObject())); }
    }
    d.periodMs = doubleOr(obj, "periodMs", 0.0);
    d.hasStrategyMetadata = !d.strategyConfigured.isEmpty() || !d.strategyActive.isEmpty() ||
                            !d.strategies.isEmpty() || d.virtualAudioActive.has_value() ||
                            obj.contains(QLatin1String("periodMs"));
    return d;
}

CapabilitiesDto CapabilitiesDto::fromJson(const QJsonObject& obj) {
    CapabilitiesDto c;
    c.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    c.serverVersion = optString(obj, "serverVersion");
    c.macAddress = optString(obj, "macAddress");
    for (const auto& m : obj.value(QLatin1String("macAddresses")).toArray()) {
        if (m.isString() && !m.toString().isEmpty()) { c.macAddresses.append(m.toString()); }
    }
    if (c.macAddress.isEmpty() && !c.macAddresses.isEmpty()) { c.macAddress = c.macAddresses[0]; }
    c.maxControllers = intOr(obj, "maxControllers", 16);
    readActiveBackend(obj, c);
    c.motionAvailable = boolOr(obj.value(QLatin1String("motion")).toObject(), "available", false);
    readBackendList(obj, c);
    readControllerAudio(obj, c);
    readHostBlock(obj, c);
    c.reachable = true;
    return c;
}

HostProbeDto HostProbeDto::fromJson(const QJsonObject& obj) {
    HostProbeDto h;
    h.software = optString(obj, "software");
    h.machineId = optString(obj, "machineId");
    h.hostName = optString(obj, "hostName");
    h.serverVersion = optString(obj, "serverVersion");
    h.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    h.macAddress = optString(obj, "macAddress");
    for (const auto& m : obj.value(QLatin1String("macAddresses")).toArray()) {
        if (m.isString() && !m.toString().isEmpty()) { h.macAddresses.append(m.toString()); }
    }
    if (h.macAddress.isEmpty() && !h.macAddresses.isEmpty()) { h.macAddress = h.macAddresses[0]; }
    const auto gs = obj.value(QLatin1String("gamestreamHost"));
    if (gs.isObject()) {
        const auto go = gs.toObject();
        h.gamestreamEnabled = boolOr(go, "enabled", false);
        h.gamestreamHttpPort = intOr(go, "httpPort", 47989);
        h.gamestreamHttpsPort = intOr(go, "httpsPort", 47984);
    }
    h.reachable = true;
    return h;
}

CatalogTypeDto CatalogTypeDto::fromJson(const QJsonObject& obj) {
    CatalogTypeDto t;
    t.id = intOr(obj, "id", 0);
    t.slug = optString(obj, "slug");
    t.name = optString(obj, "name");
    t.shortName = optString(obj, "shortName");
    t.description = optString(obj, "description");
    const auto image = obj.value(QLatin1String("image")).toObject();
    t.imageHref = optString(image, "href");
    t.imageEtag = optString(image, "etag");
    const auto features = obj.value(QLatin1String("features")).toObject();
    for (auto it = features.begin(); it != features.end(); ++it) {
        const auto fo = it.value().toObject();
        CatalogFeatureDto f;
        f.supported = boolOr(fo, "supported", false);
        if (auto req = optString(fo, "requires"); !req.isEmpty()) { f.requires_ = req; }
        for (const auto& m : fo.value(QLatin1String("modes")).toArray()) {
            if (m.isString()) { f.modes.append(m.toString()); }
        }
        t.features.insert(it.key(), f);
    }
    const auto emulates = obj.value(QLatin1String("emulates"));
    if (emulates.isObject()) {
        const auto eo = emulates.toObject();
        CatalogEmulatesDto e;
        e.sdlType = optString(eo, "sdlType");
        for (const auto& u : eo.value(QLatin1String("usb")).toArray()) {
            if (u.isString()) { e.usb.append(u.toString().toLower()); }
        }
        t.emulates = e;
    }
    return t;
}

CatalogDto CatalogDto::fromJson(const QJsonObject& obj) {
    CatalogDto c;
    c.locale = optString(obj, "locale");
    c.protocolVersion = intOr(obj, "protocolVersion", proto::kProtocolVersionMin);
    // Absent = the legacy v1 catalog per contract; never default to current.
    c.catalogVersion = intOr(obj, "catalogVersion", 1);
    c.serverVersion = optString(obj, "serverVersion");
    for (const auto& v : obj.value(QLatin1String("controllerTypes")).toArray()) {
        if (v.isObject()) { c.controllerTypes.append(CatalogTypeDto::fromJson(v.toObject())); }
    }
    const auto hf = obj.value(QLatin1String("hostFeatures")).toObject();
    for (auto it = hf.begin(); it != hf.end(); ++it) {
        const auto fo = it.value().toObject();
        CatalogHostFeatureDto f;
        f.supported = boolOr(fo, "supported", false);
        for (const auto& m : fo.value(QLatin1String("modes")).toArray()) {
            if (m.isString()) { f.modes.append(m.toString()); }
        }
        c.hostFeatures.insert(it.key(), f);
    }
    c.reachable = true;
    return c;
}

QJsonObject ControllerDescriptor::toJson() const {
    return QJsonObject{
        {"ctrlIdx", ctrlIdx},
        {"type", static_cast<int>(type)},
        {"caps",
         QJsonObject{
             {"rumble", (caps & proto::kCapRumble) != 0},
             {"motion", (caps & proto::kCapMotion) != 0},
             {"analogTriggers", (caps & proto::kCapAnalogTriggers) != 0},
             {"lightbar", (caps & proto::kCapLightbar) != 0},
             {"triggerEffects", (caps & proto::kCapTriggerEffects) != 0},
             {"playerLeds", (caps & proto::kCapPlayerLeds) != 0},
             {"mic", (caps & proto::kCapMic) != 0},
             {"speaker", (caps & proto::kCapSpeaker) != 0},
             {"hapticAudio", (caps & proto::kCapHapticAudio) != 0},
             {"extendedButtons", (caps & proto::kCapExtendedButtons) != 0},
         }},
        {"touchpadMode",
         QString::fromUtf8(proto::touchpadModeName(touchpadMode).data(),
                           static_cast<int>(proto::touchpadModeName(touchpadMode).size()))},
    };
}

QJsonArray controllersJson(const QList<ControllerDescriptor>& descriptors) {
    QJsonArray arr;
    for (const auto& d : descriptors) { arr.append(d.toJson()); }
    return arr;
}

DiscoveredServer RememberedWifi::toDiscovered() const {
    DiscoveredServer s;
    s.name = name;
    s.ip = ip;
    s.hostname = hostname;
    s.udpPort = udpPort;
    s.pairPort = pairPort;
    s.httpPort = httpPort;
    s.machineId = machineId;
    s.macAddress = macAddress;
    return s;
}

QJsonObject RememberedWifi::toJson() const {
    QJsonObject obj{
        {"id", id},
        {"name", name},
        {"ip", ip},
        {"hostname", hostname},
        {"udpPort", udpPort},
        {"pairPort", pairPort},
        {"httpPort", httpPort},
        {"machineId", machineId},
    };
    if (!macAddress.isEmpty()) { obj.insert("macAddress", macAddress); }
    return obj;
}

RememberedWifi RememberedWifi::fromJson(const QJsonObject& obj) {
    RememberedWifi r;
    r.id = optString(obj, "id");
    r.name = optString(obj, "name");
    r.ip = optString(obj, "ip");
    r.hostname = optString(obj, "hostname");
    r.udpPort = intOr(obj, "udpPort", kDefaultUdpPort);
    r.pairPort = intOr(obj, "pairPort", kDefaultPairPort);
    r.httpPort = intOr(obj, "httpPort", kDefaultHttpPort);
    r.machineId = optString(obj, "machineId");
    r.macAddress = optString(obj, "macAddress");
    return r;
}

QJsonArray rememberedListToJson(const QList<RememberedWifi>& list) {
    QJsonArray arr;
    for (const auto& r : list) { arr.append(r.toJson()); }
    return arr;
}

QList<RememberedWifi> rememberedListFromJson(const QJsonArray& arr) {
    QList<RememberedWifi> out;
    out.reserve(arr.size());
    for (const auto& v : arr) {
        if (v.isObject()) { out.append(RememberedWifi::fromJson(v.toObject())); }
    }
    return out;
}

} // namespace dish::models
