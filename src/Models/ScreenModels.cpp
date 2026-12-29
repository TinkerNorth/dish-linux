// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Models/ScreenModels.h"

#include "core/screen/MediaCrypto.h"
#include "core/screen/ScreenDecisions.h"

namespace dish::models {

namespace {

QString optString(const QJsonObject& obj, const char* key) {
    const auto v = obj.value(QLatin1String(key));
    return v.isString() ? v.toString() : QString();
}

int intOr(const QJsonObject& obj, const char* key, int fallback) {
    const auto v = obj.value(QLatin1String(key));
    return v.isDouble() ? v.toInt(fallback) : fallback;
}

std::uint32_t u32Or(const QJsonObject& obj, const char* key, std::uint32_t fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (!v.isDouble()) { return fallback; }
    const double d = v.toDouble(-1.0);
    if (d < 0.0 || d > 4294967295.0) { return fallback; }
    return static_cast<std::uint32_t>(d);
}

std::uint64_t u64Or(const QJsonObject& obj, const char* key, std::uint64_t fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (!v.isDouble()) { return fallback; }
    const double d = v.toDouble(-1.0);
    if (d < 0.0 || d > 9007199254740992.0) { return fallback; }
    return static_cast<std::uint64_t>(d);
}

std::int64_t i64Or(const QJsonObject& obj, const char* key, std::int64_t fallback) {
    const auto v = obj.value(QLatin1String(key));
    if (!v.isDouble()) { return fallback; }
    const double d = v.toDouble(static_cast<double>(fallback));
    if (d < -9007199254740992.0 || d > 9007199254740992.0) { return fallback; }
    return static_cast<std::int64_t>(d);
}

bool boolOr(const QJsonObject& obj, const char* key, bool fallback) {
    const auto v = obj.value(QLatin1String(key));
    return v.isBool() ? v.toBool(fallback) : fallback;
}

void setIfNonEmpty(std::optional<QString>& slot, const QJsonObject& obj, const char* key) {
    if (auto v = optString(obj, key); !v.isEmpty()) { slot = std::move(v); }
}

bool isKnownPlaceOn(const QString& value) {
    return value == QLatin1String("none") || value == QLatin1String("self") ||
           value == QLatin1String("other") || value == QLatin1String("cast");
}

bool isKnownAudioRoute(const QString& value) {
    return value == QLatin1String("picture") || value == QLatin1String("device") ||
           value == QLatin1String("none");
}

bool isKnownEndedWhat(const QString& value) {
    return value == QLatin1String("picture") || value == QLatin1String("sound");
}

bool isKnownEndReason(const QString& value) {
    return value == QLatin1String("appExited") || value == QLatin1String("launchFailed") ||
           value == QLatin1String("closed") || value == QLatin1String("stopped") ||
           value == QLatin1String("takenOver") || value == QLatin1String("disabledByHost") ||
           value == QLatin1String("captureFailed") || value == QLatin1String("encoderFailed") ||
           value == QLatin1String("viewerLost") || value == QLatin1String("sessionClosed") ||
           value == QLatin1String("shutdown") || value == QLatin1String("restarted") ||
           value == QLatin1String("viewerFailed") || value == QLatin1String("adminStopped");
}

} // namespace

ScreenGrant ScreenGrant::fromAnswer(bool askedForScreen, const HostFeatureGrant& answer,
                                    bool present) {
    if (!askedForScreen) { return notAsked(); }
    if (!present) { return ScreenGrant{true, false, QStringLiteral("notSupported")}; }
    if (answer.granted) { return ScreenGrant{true, true, std::nullopt}; }
    return ScreenGrant{true, false, answer.reason.value_or(QStringLiteral("denied"))};
}

QJsonObject RememberedScreenGrant::toJson() const {
    QJsonObject obj{
        {"id", id},
        {"granted", granted},
    };
    if (denyReason.has_value() && !denyReason->isEmpty()) { obj.insert("denyReason", *denyReason); }
    return obj;
}

RememberedScreenGrant RememberedScreenGrant::fromJson(const QJsonObject& obj) {
    RememberedScreenGrant g;
    g.id = optString(obj, "id");
    g.granted = boolOr(obj, "granted", false);
    setIfNonEmpty(g.denyReason, obj, "denyReason");
    return g;
}

QJsonObject ScreenAppArtVariantDto::toJson() const {
    QJsonObject obj{{"available", available}};
    if (!etag.isEmpty()) { obj.insert("etag", etag); }
    if (!aspect.isEmpty()) { obj.insert("aspect", aspect); }
    return obj;
}

ScreenAppArtVariantDto ScreenAppArtVariantDto::fromJson(const QJsonObject& obj) {
    ScreenAppArtVariantDto v;
    v.available = boolOr(obj, "available", false);
    v.etag = optString(obj, "etag");
    v.aspect = optString(obj, "aspect");
    return v;
}

QJsonObject ScreenAppArtDto::toJson() const {
    QJsonObject obj;
    if (cover.available || !cover.etag.isEmpty()) { obj.insert("cover", cover.toJson()); }
    if (hero.available || !hero.etag.isEmpty()) { obj.insert("hero", hero.toJson()); }
    if (logo.available || !logo.etag.isEmpty()) { obj.insert("logo", logo.toJson()); }
    if (icon.available || !icon.etag.isEmpty()) { obj.insert("icon", icon.toJson()); }
    return obj;
}

ScreenAppArtDto ScreenAppArtDto::fromJson(const QJsonObject& obj) {
    ScreenAppArtDto a;
    if (const auto c = obj.value(QLatin1String("cover")); c.isObject()) {
        a.cover = ScreenAppArtVariantDto::fromJson(c.toObject());
    }
    if (const auto h = obj.value(QLatin1String("hero")); h.isObject()) {
        a.hero = ScreenAppArtVariantDto::fromJson(h.toObject());
    }
    if (const auto l = obj.value(QLatin1String("logo")); l.isObject()) {
        a.logo = ScreenAppArtVariantDto::fromJson(l.toObject());
    }
    if (const auto i = obj.value(QLatin1String("icon")); i.isObject()) {
        a.icon = ScreenAppArtVariantDto::fromJson(i.toObject());
    }
    return a;
}

QJsonObject ScreenAppDto::toJson() const {
    QJsonObject obj{
        {"id", id},
        {"kind", kind},
        {"name", name},
        {"running", running},
    };
    if (!sortTitle.isEmpty()) { obj.insert("sortTitle", sortTitle); }
    if (!source.isEmpty()) { obj.insert("source", source); }
    if (!category.isEmpty()) { obj.insert("category", category); }
    if (steamAppId > 0) { obj.insert("steamAppId", steamAppId); }
    if (!installed) { obj.insert("installed", false); }
    if (lastPlayed > 0) { obj.insert("lastPlayed", static_cast<qint64>(lastPlayed)); }
    if (playtimeMinutes > 0) { obj.insert("playtimeMinutes", playtimeMinutes); }
    if (sizeOnDiskBytes > 0ULL) {
        obj.insert("sizeOnDiskBytes", static_cast<qint64>(sizeOnDiskBytes));
    }
    if (releaseYear > 0) { obj.insert("releaseYear", releaseYear); }
    if (!genres.isEmpty()) {
        QJsonArray arr;
        for (const auto& g : genres) { arr.append(g); }
        obj.insert("genres", arr);
    }
    if (favorite) { obj.insert("favorite", true); }
    if (hidden) { obj.insert("hidden", true); }
    if (hdrSupported) { obj.insert("hdrSupported", true); }
    if (hasArt) { obj.insert("hasArt", true); }
    if (!artEtag.isEmpty()) { obj.insert("artEtag", artEtag); }
    if (art.hasAny()) { obj.insert("art", art.toJson()); }
    if (!closable) { obj.insert("closable", false); }
    if (stillRunning) { obj.insert("stillRunning", true); }
    if (!sessionModeHint.isEmpty()) { obj.insert("sessionModeHint", sessionModeHint); }
    if (closing) { obj.insert("closing", true); }
    if (!closeState.isEmpty()) { obj.insert("closeState", closeState); }
    return obj;
}

ScreenAppDto ScreenAppDto::fromJson(const QJsonObject& obj) {
    ScreenAppDto a;
    a.id = optString(obj, "id");
    a.kind = optString(obj, "kind");
    a.name = optString(obj, "name");
    a.sortTitle = optString(obj, "sortTitle");
    a.source = optString(obj, "source");
    a.category = optString(obj, "category");
    a.steamAppId = intOr(obj, "steamAppId", 0);
    a.installed = boolOr(obj, "installed", true);
    a.lastPlayed = i64Or(obj, "lastPlayed", 0);
    a.playtimeMinutes = std::max(0, intOr(obj, "playtimeMinutes", 0));
    a.sizeOnDiskBytes = u64Or(obj, "sizeOnDiskBytes", 0ULL);
    a.releaseYear = std::max(0, intOr(obj, "releaseYear", 0));
    if (const auto gArr = obj.value(QLatin1String("genres")); gArr.isArray()) {
        for (const auto& entry : gArr.toArray()) {
            if (entry.isString()) {
                const QString g = entry.toString().trimmed();
                if (!g.isEmpty()) { a.genres.append(g); }
            }
        }
    }
    a.favorite = boolOr(obj, "favorite", false);
    a.hidden = boolOr(obj, "hidden", false);
    a.hdrSupported = boolOr(obj, "hdrSupported", false);
    a.hasArt = boolOr(obj, "hasArt", false);
    a.artEtag = optString(obj, "artEtag");
    if (const auto artVal = obj.value(QLatin1String("art")); artVal.isObject()) {
        a.art = ScreenAppArtDto::fromJson(artVal.toObject());
    }
    if (a.art.cover.available) {
        a.hasArt = true;
        if (a.artEtag.isEmpty()) { a.artEtag = a.art.cover.etag; }
    } else if (a.hasArt) {
        a.art.cover.available = true;
        if (a.art.cover.etag.isEmpty()) { a.art.cover.etag = a.artEtag; }
    }
    a.running = boolOr(obj, "running", false);
    a.closing = boolOr(obj, "closing", false);
    a.stillRunning = boolOr(obj, "stillRunning", false);
    a.closable = boolOr(obj, "closable",
                        a.kind != QLatin1String("desktop") && a.id != QLatin1String("desktop"));
    a.sessionModeHint = optString(obj, "sessionModeHint");
    const QString rawCloseState = optString(obj, "closeState");
    if (!rawCloseState.isEmpty()) {
        a.closeState = rawCloseState;
    } else if (a.stillRunning || boolOr(obj, "closeTimedOut", false)) {
        a.closeState = QStringLiteral("stillRunning");
        a.stillRunning = true;
    } else if (a.closing) {
        a.closeState = QStringLiteral("closing");
    }
    return a;
}

CurrentAppDto CurrentAppDto::fromJson(const QJsonObject& obj) {
    CurrentAppDto c;
    c.id = optString(obj, "id");
    c.state = optString(obj, "state");
    return c;
}

ScreenPlaceDto ScreenPlaceDto::fromJson(const QJsonObject& obj) {
    ScreenPlaceDto p;
    const QString rawOn = optString(obj, "on");
    p.on = isKnownPlaceOn(rawOn) ? rawOn : QString();
    p.target = optString(obj, "target");
    p.name = optString(obj, "name");
    if (p.on == QLatin1String("cast")) {
        const QString rawSentBy = optString(obj, "sentBy");
        p.sentBy =
            rawSentBy == QLatin1String("self") ? QStringLiteral("self") : QStringLiteral("other");
    }
    return p;
}

ScreenSoundDto ScreenSoundDto::fromJson(const QJsonObject& obj) {
    ScreenSoundDto s;
    const QString rawOn = optString(obj, "on");
    s.on = isKnownPlaceOn(rawOn) ? rawOn : QString();
    const QString rawRoute = optString(obj, "route");
    s.route = isKnownAudioRoute(rawRoute) ? rawRoute : QString();
    s.target = optString(obj, "target");
    s.name = optString(obj, "name");
    return s;
}

StreamVideoDto StreamVideoDto::fromJson(const QJsonObject& obj) {
    StreamVideoDto v;
    v.codec = optString(obj, "codec");
    v.chroma = optString(obj, "chroma");
    v.width = intOr(obj, "width", 0);
    v.height = intOr(obj, "height", 0);
    v.fps = intOr(obj, "fps", 0);
    v.hdr = optString(obj, "hdr");
    v.bitDepth = intOr(obj, "bitDepth", 8);
    v.colorSpace = optString(obj, "colorSpace");
    v.displayMode = optString(obj, "displayMode");
    v.virtualRefreshHz = intOr(obj, "virtualRefreshHz", 0);
    v.cursorChannel = boolOr(obj, "cursorChannel", false);
    v.fecMode = optString(obj, "fecMode");
    return v;
}

StreamAudioDto StreamAudioDto::fromJson(const QJsonObject& obj) {
    StreamAudioDto a;
    a.codec = optString(obj, "codec");
    a.channels = intOr(obj, "channels", 2);
    a.capturedChannels = intOr(obj, "capturedChannels", 0);
    a.channelLayout = optString(obj, "channelLayout");
    a.sampleRate = intOr(obj, "sampleRate", 48000);
    a.frameUs = intOr(obj, "frameUs", 5000);
    a.bitrateKbps = intOr(obj, "bitrateKbps", 0);
    a.soundStrategy = optString(obj, "soundStrategy");
    a.recovering = boolOr(obj, "recovering", false);
    a.soundStrategyLocked = boolOr(obj, "soundStrategyLocked", false);
    return a;
}

StreamTelemetryDto StreamTelemetryDto::fromJson(const QJsonObject& obj) {
    StreamTelemetryDto t;
    t.captureUs = u32Or(obj, "captureUs", 0U);
    t.encodeUs = u32Or(obj, "encodeUs", 0U);
    t.hostQueueUs = u32Or(obj, "hostQueueUs", 0U);
    t.networkRttUs = u32Or(obj, "networkRttUs", 0U);
    t.clientDecodeUs = u32Or(obj, "clientDecodeUs", 0U);
    t.clientPipelineUs = u32Or(obj, "clientPipelineUs", 0U);
    t.fps = intOr(obj, "fps", 0);
    t.bitrateBps = u64Or(obj, "bitrateBps", 0ULL);
    t.targetBitrateBps = u64Or(obj, "targetBitrateBps", 0ULL);
    const auto lossVal = obj.value(QLatin1String("lossPerMillion"));
    if (lossVal.isDouble()) {
        const double d = lossVal.toDouble(-1.0);
        if (d >= 0.0 && d <= 1'000'000.0) { t.lossPerMillion = static_cast<std::uint32_t>(d); }
    }
    t.codec = optString(obj, "codec");
    t.hdr = optString(obj, "hdr");
    t.displayMode = optString(obj, "displayMode");
    t.strategyActive = optString(obj, "strategyActive");
    t.soundStrategyActive = optString(obj, "soundStrategyActive");
    t.encoderName = optString(obj, "encoderName");
    if (t.encoderName.isEmpty()) { t.encoderName = optString(obj, "encoderBackend"); }
    const auto swVal = obj.value(QLatin1String("softwareEncoder"));
    if (swVal.isBool()) {
        t.softwareEncoder = swVal.toBool();
        t.hasSoftwareEncoder = true;
    }
    return t;
}

ScreenStreamDto ScreenStreamDto::fromJson(const QJsonObject& obj) {
    ScreenStreamDto s;
    s.id = u32Or(obj, "id", 0);
    s.port = intOr(obj, "port", proto::kDefaultScreenPort);
    s.salt = optString(obj, "salt");
    s.viewerTag = optString(obj, "viewerTag");
    s.aead = optString(obj, "aead");
    s.captureStrategy = optString(obj, "captureStrategy");
    const auto video = obj.value(QLatin1String("video"));
    if (video.isObject()) { s.video = StreamVideoDto::fromJson(video.toObject()); }
    const auto audio = obj.value(QLatin1String("audio"));
    if (audio.isObject()) { s.audio = StreamAudioDto::fromJson(audio.toObject()); }
    s.reportEveryFrames = intOr(obj, "reportEveryFrames", 1);
    s.maxFrameBytes = u32Or(obj, "maxFrameBytes", 4U * 1024U * 1024U);
    const auto telemetry = obj.value(QLatin1String("telemetry"));
    if (telemetry.isObject()) { s.telemetry = StreamTelemetryDto::fromJson(telemetry.toObject()); }
    return s;
}

EndedViewingDto EndedViewingDto::fromJson(const QJsonObject& obj) {
    EndedViewingDto e;
    const QString rawReason = optString(obj, "reason");
    // Contract: an unknown reason reads as "stopped".
    e.reason = isKnownEndReason(rawReason) ? rawReason : QStringLiteral("stopped");
    const QString rawWhat = optString(obj, "what");
    e.what = isKnownEndedWhat(rawWhat) ? rawWhat : QString();
    setIfNonEmpty(e.app, obj, "app");
    e.epoch = u32Or(obj, "epoch", 0);
    return e;
}

ScreenStateDto ScreenStateDto::fromJson(const QJsonObject& obj) {
    ScreenStateDto s;
    s.epoch = u32Or(obj, "epoch", 0);
    s.sessionMode = optString(obj, "sessionMode");
    s.onGameExit = optString(obj, "onGameExit");
    s.cursorSeparate = boolOr(obj, "cursorSeparate", false);
    s.captureStrategy = optString(obj, "captureStrategy");
    for (const auto& entry : obj.value(QLatin1String("apps")).toArray()) {
        if (entry.isObject()) { s.apps.append(ScreenAppDto::fromJson(entry.toObject())); }
    }
    const auto app = obj.value(QLatin1String("app"));
    if (app.isObject()) { s.app = CurrentAppDto::fromJson(app.toObject()); }
    const auto video = obj.value(QLatin1String("video"));
    if (video.isObject()) { s.video = ScreenPlaceDto::fromJson(video.toObject()); }
    const auto audio = obj.value(QLatin1String("audio"));
    if (audio.isObject()) { s.audio = ScreenSoundDto::fromJson(audio.toObject()); }
    const auto stream = obj.value(QLatin1String("stream"));
    if (stream.isObject()) { s.stream = ScreenStreamDto::fromJson(stream.toObject()); }
    const auto ended = obj.value(QLatin1String("ended"));
    if (ended.isObject()) { s.ended = EndedViewingDto::fromJson(ended.toObject()); }
    const auto ms = obj.value(QLatin1String("multiStream"));
    if (ms.isObject()) { s.multiStream = MultiStreamListResponseDto::fromJson(ms.toObject()); }
    return s;
}

ScreenLibraryResponse ScreenLibraryResponse::fromJson(const QJsonObject& obj) {
    ScreenLibraryResponse r;
    r.epoch = u32Or(obj, "epoch", 0);
    for (const auto& entry : obj.value(QLatin1String("apps")).toArray()) {
        if (entry.isObject()) { r.apps.append(ScreenAppDto::fromJson(entry.toObject())); }
    }
    r.reachable = true;
    return r;
}

bool ScreenResponse::screenNotGranted() const {
    if (!code.has_value()) { return false; }
    const QLatin1String expected(proto::kErrCodeScreenNotGranted.data(),
                                 static_cast<qsizetype>(proto::kErrCodeScreenNotGranted.size()));
    return *code == expected;
}

ScreenResponse ScreenResponse::fromJson(const QJsonObject& obj) {
    ScreenResponse r;
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    if (obj.contains(QLatin1String("epoch")) || obj.contains(QLatin1String("apps"))) {
        r.state = ScreenStateDto::fromJson(obj);
    }
    r.reachable = true;
    return r;
}

CastTargetNativeDishDto CastTargetNativeDishDto::fromJson(const QJsonObject& obj) {
    CastTargetNativeDishDto d;
    d.deviceId = optString(obj, "deviceId");
    d.name = optString(obj, "name");
    d.online = boolOr(obj, "online", false);
    d.platform = optString(obj, "platform");
    return d;
}

CastTargetDto CastTargetDto::fromJson(const QJsonObject& obj) {
    CastTargetDto t;
    t.id = optString(obj, "id");
    t.kind = optString(obj, "kind");
    t.name = optString(obj, "name");
    t.model = optString(obj, "model");
    t.capabilityTier = optString(obj, "capabilityTier");
    if (const auto nd = obj.value(QLatin1String("nativeDish")); nd.isObject()) {
        t.nativeDish = CastTargetNativeDishDto::fromJson(nd.toObject());
    }
    return t;
}

CastTargetsDto CastTargetsDto::fromJson(const QJsonObject& obj) {
    CastTargetsDto d;
    d.searching = boolOr(obj, "searching", false);
    d.castBlocked = boolOr(obj, "castBlocked", false);
    for (const auto& entry : obj.value(QLatin1String("targets")).toArray()) {
        if (entry.isObject()) { d.targets.append(CastTargetDto::fromJson(entry.toObject())); }
    }
    return d;
}

CastTargetsResponse CastTargetsResponse::fromJson(const QJsonObject& obj) {
    CastTargetsResponse r;
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    if (obj.contains(QLatin1String("targets")) || obj.contains(QLatin1String("searching"))) {
        r.data = CastTargetsDto::fromJson(obj);
    }
    r.reachable = true;
    return r;
}

QJsonObject ViewerVideoOfferDto::toJson() const {
    QJsonObject obj{
        {"codec", codec},   {"maxWidth", maxWidth}, {"maxHeight", maxHeight},
        {"maxFps", maxFps}, {"hdr10", hdr10},
    };
    if (!chroma.isEmpty()) {
        QJsonArray arr;
        for (const auto& c : chroma) { arr.append(c); }
        obj.insert(QStringLiteral("chroma"), arr);
    }
    return obj;
}

QJsonObject ViewerDisplayOfferDto::toJson() const {
    QJsonObject obj{
        {"width", width},
        {"height", height},
        {"refreshHz", refreshHz},
        {"hdr10", hdr10},
    };
    if (maxLuminanceNits > 0) { obj.insert(QStringLiteral("maxLuminanceNits"), maxLuminanceNits); }
    return obj;
}

QJsonObject ViewerAudioOfferDto::toJson() const {
    QJsonArray codecArr;
    for (const auto& c : codecs) { codecArr.append(c); }
    const int prefCh = (preferredChannels == 8 || preferredChannels == 6) ? preferredChannels : 2;
    return QJsonObject{
        {"codecs", codecArr},
        {"maxChannels", maxChannels},
        {"preferredChannels", prefCh},
    };
}

QJsonObject ViewerOfferDto::toJson() const {
    QJsonArray videoArr;
    for (const auto& v : video) { videoArr.append(v.toJson()); }
    QJsonArray aeadArr;
    for (const auto& a : aead) { aeadArr.append(a); }
    QJsonObject obj{
        {"port", port},
        {"salt", salt},
        {"video", videoArr},
        {"display", display.toJson()},
        {"audio", audio.toJson()},
        {"aead", aeadArr},
        {"link", link},
        {"liveCodecSwitch", liveCodecSwitch},
        {"liveAudioSwitch", liveAudioSwitch},
    };
    if (cursor) { obj.insert(QStringLiteral("cursor"), true); }
    return obj;
}

QJsonObject ScreenWriteRequest::toJson() const {
    QJsonObject obj;
    if (app.has_value()) { obj.insert("app", *app); }
    if (video.has_value()) { obj.insert("video", *video); }
    if (audio.has_value()) { obj.insert("audio", *audio); }
    if (sessionMode.has_value()) { obj.insert("sessionMode", *sessionMode); }
    if (onGameExit.has_value()) { obj.insert("onGameExit", *onGameExit); }
    if (quickSettings.has_value()) { obj.insert("quickSettings", *quickSettings); }
    if (keep.has_value()) { obj.insert("keep", static_cast<qint64>(*keep)); }
    if (viewer.has_value()) { obj.insert("viewer", viewer->toJson()); }
    return obj;
}

ScreenDisplayDto ScreenDisplayDto::fromJson(const QJsonObject& obj) {
    ScreenDisplayDto d;
    d.id = optString(obj, "id");
    d.label = optString(obj, "label");
    d.friendlyName = optString(obj, "friendlyName");
    d.kind = optString(obj, "kind");
    if (d.kind.isEmpty()) {
        d.kind =
            boolOr(obj, "virtual", false) ? QStringLiteral("virtual") : QStringLiteral("physical");
    }
    d.width = intOr(obj, "width", 0);
    d.height = intOr(obj, "height", 0);
    d.refreshHz = intOr(obj, "refreshHz", 0);
    d.hdr10 = boolOr(obj, "hdr10", false);
    d.primary = boolOr(obj, "primary", false);
    d.attachCount = intOr(obj, "attachCount", 0);
    d.inUse = boolOr(obj, "inUse", false) || d.attachCount > 0;
    d.ownerDeviceId = optString(obj, "ownerDeviceId");
    return d;
}

VirtualDisplayDriverDto VirtualDisplayDriverDto::fromJson(const QJsonObject& obj) {
    VirtualDisplayDriverDto d;
    d.id = optString(obj, "id");
    d.installed = boolOr(obj, "installed", false);
    d.version = optString(obj, "version");
    d.bundledVersion = optString(obj, "bundledVersion");
    d.versionState = optString(obj, "versionState");
    d.inDriverEncode = boolOr(obj, "inDriverEncode", false);
    d.maxRefreshHz = intOr(obj, "maxRefreshHz", 0);
    d.maxDisplays = intOr(obj, "maxDisplays", 0);
    return d;
}

ScreenDisplaysResponseDto ScreenDisplaysResponseDto::fromJson(const QJsonObject& obj) {
    ScreenDisplaysResponseDto r;
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    for (const auto& entry : obj.value(QLatin1String("displays")).toArray()) {
        if (entry.isObject()) { r.displays.append(ScreenDisplayDto::fromJson(entry.toObject())); }
    }
    if (const auto drv = obj.value(QLatin1String("virtualDisplayDriver")); drv.isObject()) {
        r.driver = VirtualDisplayDriverDto::fromJson(drv.toObject());
        r.virtualDisplayAvailable = r.driver.isReady();
    } else {
        r.virtualDisplayAvailable = boolOr(obj, "virtualDisplayAvailable", false);
    }
    r.maxVirtualDisplays = intOr(obj, "maxVirtualDisplays", r.driver.maxDisplays);
    r.activeVirtualDisplays = intOr(obj, "activeVirtualDisplays", 0);
    r.separateScreenReason = optString(obj, "separateScreenReason");
    r.virtualDisplayUnavailableReason = optString(obj, "virtualDisplayUnavailableReason");
    r.reachable = true;
    return r;
}

MultiStreamSessionSummaryDto MultiStreamSessionSummaryDto::fromJson(const QJsonObject& obj) {
    MultiStreamSessionSummaryDto s;
    s.displayId = optString(obj, "displayId");
    if (s.displayId.isEmpty()) { s.displayId = optString(obj, "displaySourceId"); }
    s.displayLabel = optString(obj, "displayLabel");
    s.displayKind = optString(obj, "displayKind");
    if (const auto appObj = obj.value(QLatin1String("activeApp")); appObj.isObject()) {
        const QJsonObject a = appObj.toObject();
        s.appId = optString(a, "id");
        s.appName = optString(a, "name");
        s.appState = optString(a, "state");
    } else {
        s.appId = optString(obj, "appId");
        s.appName = optString(obj, "appName");
    }
    s.viewerCount = intOr(obj, "viewerCount", 0);
    s.joinable = boolOr(obj, "joinable", true);
    s.isOwn = boolOr(obj, "isOwn", false);
    s.hasAudio = boolOr(obj, "hasAudio", false);
    s.includesCast = boolOr(obj, "includesCast", false);
    s.castTargetName = optString(obj, "castTargetName");
    return s;
}

StreamRosterEntryDto StreamRosterEntryDto::fromJson(const QJsonObject& obj) {
    StreamRosterEntryDto e;
    e.deviceId = optString(obj, "deviceId");
    e.deviceName = optString(obj, "deviceName");
    e.role = optString(obj, "role");
    if (e.role.isEmpty()) { e.role = optString(obj, "ownerRole"); }
    e.inputPolicy = optString(obj, "inputPolicy");
    if (e.inputPolicy.isEmpty()) { e.inputPolicy = QStringLiteral("interactive"); }
    e.isSelf = boolOr(obj, "isSelf", false);
    e.isOwner = boolOr(obj, "isOwner", false);
    if (const auto sid = obj.value(QLatin1String("streamId")); sid.isDouble()) {
        const std::uint32_t n = u32Or(obj, "streamId", 0U);
        if (n > 0U) { e.streamId = QString::number(n); }
    } else {
        e.streamId = optString(obj, "streamId");
    }
    e.displayId = optString(obj, "displaySourceId");
    if (e.displayId.isEmpty()) { e.displayId = optString(obj, "displayId"); }
    e.platform = optString(obj, "platform");
    return e;
}

MultiStreamInfoDto MultiStreamInfoDto::fromJson(const QJsonObject& obj) {
    MultiStreamInfoDto m;
    if (const auto sid = obj.value(QLatin1String("streamId")); sid.isDouble()) {
        m.streamIdNum = u32Or(obj, "streamId", 0U);
        if (m.streamIdNum > 0U) { m.streamId = QString::number(m.streamIdNum); }
    } else if (sid.isString()) {
        m.streamId = sid.toString();
        bool ok = false;
        const unsigned int parsed = m.streamId.toUInt(&ok);
        if (ok) { m.streamIdNum = parsed; }
    } else if (const auto idVal = obj.value(QLatin1String("id")); idVal.isDouble()) {
        m.streamIdNum = u32Or(obj, "id", 0U);
        if (m.streamIdNum > 0U) { m.streamId = QString::number(m.streamIdNum); }
    } else {
        m.streamId = optString(obj, "id");
    }
    m.transport = optString(obj, "transport");
    m.state = optString(obj, "state");
    m.ownerRole = optString(obj, "ownerRole");
    m.displayId = optString(obj, "displaySourceId");
    if (m.displayId.isEmpty()) { m.displayId = optString(obj, "displayId"); }
    m.displayKind = optString(obj, "displayKind");
    m.appId = optString(obj, "appId");
    m.appName = optString(obj, "appName");
    m.ownerDeviceId = optString(obj, "deviceId");
    if (m.ownerDeviceId.isEmpty()) { m.ownerDeviceId = optString(obj, "ownerDeviceId"); }
    m.ownerDeviceName = optString(obj, "deviceName");
    if (m.ownerDeviceName.isEmpty()) { m.ownerDeviceName = optString(obj, "ownerDeviceName"); }
    m.inputPolicy = optString(obj, "inputPolicy");
    if (m.inputPolicy.isEmpty()) { m.inputPolicy = QStringLiteral("interactive"); }
    m.audioRoute = optString(obj, "audioRoute");
    m.soundStrategy = optString(obj, "soundStrategy");
    m.audioChannels = intOr(obj, "audioChannels", 0);
    m.hasVideo = boolOr(obj, "hasVideo", false);
    m.hasAudio = boolOr(obj, "hasAudio", false);
    m.viewerCount = intOr(obj, "viewerCount", 0);
    m.isOwnStream = boolOr(obj, "isOwnStream", false);
    m.canJoin = boolOr(obj, "canJoin", true);
    m.canTakeOver = boolOr(obj, "canTakeOver", false);
    if (const auto vid = obj.value(QLatin1String("video")); vid.isObject()) {
        m.video = StreamVideoDto::fromJson(vid.toObject());
    }
    for (const auto& entry : obj.value(QLatin1String("viewers")).toArray()) {
        if (entry.isObject()) {
            m.viewers.append(StreamRosterEntryDto::fromJson(entry.toObject()));
        }
    }
    if (m.viewerCount == 0) {
        m.viewerCount = m.viewers.isEmpty() ? 1 : static_cast<int>(m.viewers.size());
    }
    if (const auto med = obj.value(QLatin1String("stream")); med.isObject()) {
        m.media = ScreenStreamDto::fromJson(med.toObject());
    }
    return m;
}

MultiStreamListResponseDto MultiStreamListResponseDto::fromJson(const QJsonObject& obj) {
    MultiStreamListResponseDto r;
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    r.supported = boolOr(obj, "supported", true);
    const QString role = optString(obj, "callerRole");
    r.callerRole =
        (role == QLatin1String("admin")) ? QStringLiteral("admin") : QStringLiteral("guest");
    bool sawAdminFields = false;
    for (const auto& entry : obj.value(QLatin1String("streams")).toArray()) {
        if (entry.isObject()) {
            const auto st = MultiStreamInfoDto::fromJson(entry.toObject());
            if (!st.ownerDeviceId.isEmpty()) { sawAdminFields = true; }
            r.streams.append(st);
        }
    }
    for (const auto& entry : obj.value(QLatin1String("sessions")).toArray()) {
        if (entry.isObject()) {
            r.sessions.append(MultiStreamSessionSummaryDto::fromJson(entry.toObject()));
        }
    }
    for (const auto& entry : obj.value(QLatin1String("displays")).toArray()) {
        if (entry.isObject()) { r.displays.append(ScreenDisplayDto::fromJson(entry.toObject())); }
    }
    for (const auto& entry : obj.value(QLatin1String("roster")).toArray()) {
        if (entry.isObject()) { r.roster.append(StreamRosterEntryDto::fromJson(entry.toObject())); }
    }
    r.panicMuteGuests = boolOr(obj, "panicMutedGuests", boolOr(obj, "panicMuteGuests", false));
    r.isAdmin = (r.callerRole == QLatin1String("admin")) || boolOr(obj, "isAdmin", sawAdminFields);
    r.maxStreams = std::max(1, intOr(obj, "maxStreams", 1));
    r.maxCastLanes = std::max(1, intOr(obj, "maxCastLanes", 1));
    r.maxVirtualDisplays = intOr(obj, "maxVirtualDisplays", 0);
    r.activeVirtualDisplays = intOr(obj, "activeVirtualDisplays", 0);
    r.activeStreamCount = intOr(obj, "activeStreamCount", static_cast<int>(r.streams.size()));
    r.activeViewerCount = intOr(obj, "activeViewerCount", 0);
    r.activeVideoStreams = intOr(obj, "activeVideoStreams", 0);
    r.otherActiveVideoStreams = intOr(obj, "otherActiveVideoStreams", 0);
    r.canJoinActiveStream = boolOr(obj, "canJoinActiveStream", false);
    r.canStartSeparateScreen = boolOr(obj, "canStartSeparateScreen", false);
    r.canCreateVirtualDisplay = boolOr(obj, "canCreateVirtualDisplay", false);
    r.hasUnusedPhysicalDisplay = boolOr(obj, "hasUnusedPhysicalDisplay", false);
    r.separateScreenReason = optString(obj, "separateScreenReason");
    r.virtualDisplayUnavailableReason = optString(obj, "virtualDisplayUnavailableReason");
    r.reachable = true;
    return r;
}

MultiStreamResponseDto MultiStreamResponseDto::fromJson(const QJsonObject& obj,
                                                        const QString& defaultAead) {
    MultiStreamResponseDto r;
    setIfNonEmpty(r.error, obj, "error");
    setIfNonEmpty(r.code, obj, "code");
    const auto fpVal = obj.value(QLatin1String("fastPath"));
    if (fpVal.isDouble()) {
        r.fastPath = fpVal.toInt(0);
    } else if (fpVal.isBool()) {
        r.fastPath = fpVal.toBool() ? 1 : 0;
    }
    r.audioChannels = intOr(obj, "audioChannels", 0);
    r.capturedChannels = intOr(obj, "capturedChannels", 0);
    r.displayId = optString(obj, "displayId");
    if (r.displayId.isEmpty()) { r.displayId = optString(obj, "displaySourceId"); }
    r.inputPolicy = optString(obj, "inputPolicy");
    r.fallbackAttachDisplayId = optString(obj, "fallbackAttachDisplayId");
    r.installedVersion = optString(obj, "installedVersion");
    r.bundledVersion = optString(obj, "bundledVersion");
    r.maxVirtualDisplays = intOr(obj, "maxVirtualDisplays", 0);

    if (const auto st = obj.value(QLatin1String("stream")); st.isObject()) {
        const QJsonObject stObj = st.toObject();
        if (stObj.contains(QLatin1String("streamId")) ||
            stObj.contains(QLatin1String("displaySourceId")) ||
            stObj.contains(QLatin1String("displayId")) ||
            stObj.contains(QLatin1String("ownerDeviceId")) ||
            stObj.value(QLatin1String("id")).isString()) {
            r.stream = MultiStreamInfoDto::fromJson(stObj);
        }
    } else if (obj.contains(QLatin1String("streamId")) ||
               obj.contains(QLatin1String("displaySourceId")) ||
               obj.contains(QLatin1String("displayId"))) {
        r.stream = MultiStreamInfoDto::fromJson(obj);
    }
    // Live Satellite POST /api/screen/streams (201) and fastPath == 3 PATCH (200)
    // place all 13 media session parameters at top level alongside `stream`.
    if (r.stream.has_value() && !r.stream->media.has_value() &&
        obj.contains(QLatin1String("salt")) && obj.contains(QLatin1String("viewerTag"))) {
        ScreenStreamDto media;
        media.id = r.stream->streamIdNum;
        media.port = intOr(obj, "port", proto::kDefaultScreenPort);
        media.salt = optString(obj, "salt");
        media.viewerTag = optString(obj, "viewerTag");
        media.aead = optString(obj, "aead");
        if (media.aead.isEmpty()) {
            // MS-LIN-03: never hardcode aes256gcm when omitted; match negotiated client preference.
            media.aead = !defaultAead.isEmpty() ? defaultAead
                                                : (dish::screen::hasHardwareAes()
                                                       ? QStringLiteral("aes256gcm")
                                                       : QStringLiteral("chacha20poly1305"));
        }
        media.reportEveryFrames = intOr(obj, "reportEveryFrames", 1);
        media.maxFrameBytes = u32Or(obj, "maxFrameBytes", 4U * 1024U * 1024U);
        if (r.stream->video.has_value()) { media.video = r.stream->video; }
        const int ch = r.audioChannels > 0 ? r.audioChannels : r.stream->audioChannels;
        if (r.stream->hasAudio || ch > 0) {
            StreamAudioDto au;
            au.codec = QStringLiteral("opus");
            au.channels = ch > 0 ? ch : 2;
            au.capturedChannels = r.capturedChannels;
            au.sampleRate = 48000;
            au.frameUs = 5000;
            au.soundStrategy = r.stream->soundStrategy;
            media.audio = au;
        }
        r.stream->media = std::move(media);
    }
    if (obj.contains(QLatin1String("epoch")) || obj.contains(QLatin1String("apps"))) {
        r.legacyState = ScreenStateDto::fromJson(obj);
    }
    r.reachable = true;
    return r;
}

QJsonObject MultiStreamCreateRequest::toJson() const {
    QJsonObject obj;
    if (!displayMode.isEmpty() || !displayId.isEmpty() || virtualWidth > 0 || virtualHeight > 0 ||
        virtualRefreshHz > 0 || virtualHdr10) {
        QJsonObject ds;
        if (!displayMode.isEmpty()) { ds.insert(QStringLiteral("mode"), displayMode); }
        if (!displayId.isEmpty()) { ds.insert(QStringLiteral("displayId"), displayId); }
        if (virtualWidth > 0) { ds.insert(QStringLiteral("width"), virtualWidth); }
        if (virtualHeight > 0) { ds.insert(QStringLiteral("height"), virtualHeight); }
        if (virtualRefreshHz > 0) { ds.insert(QStringLiteral("refreshHz"), virtualRefreshHz); }
        if (virtualHdr10) { ds.insert(QStringLiteral("hdr10"), true); }
        obj.insert(QStringLiteral("displaySource"), ds);
    }
    if (!audioRoute.isEmpty() || !soundStrategy.isEmpty()) {
        QJsonObject au;
        if (!audioRoute.isEmpty()) {
            const auto wire = dish::screen::v8AudioRouteFromLegacy(audioRoute.toStdString());
            au.insert(QStringLiteral("route"),
                      QString::fromUtf8(wire.data(), static_cast<qsizetype>(wire.size())));
        }
        if (!soundStrategy.isEmpty()) { au.insert(QStringLiteral("soundStrategy"), soundStrategy); }
        obj.insert(QStringLiteral("audio"), au);
    }
    // ERR-WIRE-08: on mode == "attach" (Join), omit `app` so we never relaunch or hijack the
    // session.
    if (!app.isEmpty() && displayMode != QLatin1String("attach")) {
        obj.insert(QStringLiteral("app"), app);
    }
    if (!inputPolicy.isEmpty()) { obj.insert(QStringLiteral("inputPolicy"), inputPolicy); }
    if (takeOver) { obj.insert(QStringLiteral("takeOver"), true); }
    if (quickSettings.has_value()) { obj.insert(QStringLiteral("quickSettings"), *quickSettings); }
    if (viewer.has_value()) { obj.insert(QStringLiteral("viewer"), viewer->toJson()); }
    return obj;
}

QJsonObject MultiStreamPatchRequest::toJson() const {
    QJsonObject obj;
    if (displayMode.has_value() || displayId.has_value()) {
        QJsonObject ds;
        if (displayMode.has_value() && !displayMode->isEmpty()) {
            ds.insert(QStringLiteral("mode"), *displayMode);
        }
        if (displayId.has_value() && !displayId->isEmpty()) {
            ds.insert(QStringLiteral("displayId"), *displayId);
        }
        if (!ds.isEmpty()) { obj.insert(QStringLiteral("displaySource"), ds); }
    }
    if (audioRoute.has_value() || soundStrategy.has_value()) {
        QJsonObject au;
        if (audioRoute.has_value() && !audioRoute->isEmpty()) {
            const auto wire = dish::screen::v8AudioRouteFromLegacy(audioRoute->toStdString());
            au.insert(QStringLiteral("route"),
                      QString::fromUtf8(wire.data(), static_cast<qsizetype>(wire.size())));
        }
        if (soundStrategy.has_value() && !soundStrategy->isEmpty()) {
            au.insert(QStringLiteral("soundStrategy"), *soundStrategy);
        }
        if (!au.isEmpty()) { obj.insert(QStringLiteral("audio"), au); }
    }
    if (sessionMode.has_value() && !sessionMode->isEmpty()) {
        obj.insert(QStringLiteral("sessionMode"), *sessionMode);
    }
    if (quickSettings.has_value()) { obj.insert(QStringLiteral("quickSettings"), *quickSettings); }
    return obj;
}

QJsonObject CastOverlayRequest::toJson() const {
    const auto wire = dish::screen::castOverlayWireToken(mode.toStdString());
    return QJsonObject{{QStringLiteral("overlay"),
                        QString::fromUtf8(wire.data(), static_cast<qsizetype>(wire.size()))}};
}

} // namespace dish::models
