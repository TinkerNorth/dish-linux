// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Models/ScreenModels.h"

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
           value == QLatin1String("viewerFailed");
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
    a.channelLayout = optString(obj, "channelLayout");
    a.sampleRate = intOr(obj, "sampleRate", 48000);
    a.frameUs = intOr(obj, "frameUs", 5000);
    a.bitrateKbps = intOr(obj, "bitrateKbps", 0);
    a.soundStrategy = optString(obj, "soundStrategy");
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

CastTargetDto CastTargetDto::fromJson(const QJsonObject& obj) {
    CastTargetDto t;
    t.id = optString(obj, "id");
    t.kind = optString(obj, "kind");
    t.name = optString(obj, "name");
    t.model = optString(obj, "model");
    return t;
}

CastTargetsDto CastTargetsDto::fromJson(const QJsonObject& obj) {
    CastTargetsDto d;
    d.searching = boolOr(obj, "searching", false);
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
    return QJsonObject{
        {"codecs", codecArr},
        {"maxChannels", maxChannels},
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

} // namespace dish::models
