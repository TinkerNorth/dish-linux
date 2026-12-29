// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/StreamSettingsMaps.h"

#include <QStringList>
#include <QVariant>

namespace dish::qml {

namespace {

bool isInheritSentinel(const QVariant& val) {
    return !val.isValid() || val.isNull() ||
           (val.typeId() == QMetaType::QString && val.toString() == QLatin1String("__inherit__"));
}

void applyVideoGeometryPatch(dish::screen::StreamSettingsOverride& ov, const QVariantMap& map) {
    if (map.contains(QStringLiteral("resolution"))) {
        const QVariant v = map.value(QStringLiteral("resolution"));
        if (isInheritSentinel(v)) {
            ov.resolution.reset();
            ov.maxWidth.reset();
            ov.maxHeight.reset();
        } else {
            ov.resolution = dish::screen::parseResolutionPreset(v.toString().toStdString());
            if (*ov.resolution == dish::screen::ResolutionPreset::Auto ||
                *ov.resolution == dish::screen::ResolutionPreset::Native) {
                ov.maxWidth = 0;
                ov.maxHeight = 0;
            }
        }
    }
    if (map.contains(QStringLiteral("maxWidth")) || map.contains(QStringLiteral("maxHeight"))) {
        const QVariant vw = map.value(QStringLiteral("maxWidth"));
        const QVariant vh = map.value(QStringLiteral("maxHeight"));
        if (isInheritSentinel(vw) && isInheritSentinel(vh)) {
            ov.resolution.reset();
            ov.maxWidth.reset();
            ov.maxHeight.reset();
        } else {
            const int w = vw.toInt();
            const int h = vh.toInt();
            ov.maxWidth = w;
            ov.maxHeight = h;
            if (!map.contains(QStringLiteral("resolution"))) {
                ov.resolution = dish::screen::resolutionPresetFromDimensions(w, h);
            }
        }
    }
}

void applyVideoEncodingPatch(dish::screen::StreamSettingsOverride& ov, const QVariantMap& map) {
    if (map.contains(QStringLiteral("maxFps"))) {
        const QVariant v = map.value(QStringLiteral("maxFps"));
        if (isInheritSentinel(v)) {
            ov.maxFps.reset();
        } else {
            ov.maxFps = v.toInt();
        }
    }
    if (map.contains(QStringLiteral("hdr"))) {
        const QVariant v = map.value(QStringLiteral("hdr"));
        if (isInheritSentinel(v)) {
            ov.hdr.reset();
        } else {
            ov.hdr = dish::screen::parseHdrPreference(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("maxBitrateKbps"))) {
        const QVariant v = map.value(QStringLiteral("maxBitrateKbps"));
        if (isInheritSentinel(v)) {
            ov.maxBitrateKbps.reset();
        } else {
            ov.maxBitrateKbps = v.toInt();
        }
    }
    if (map.contains(QStringLiteral("pacing"))) {
        const QVariant v = map.value(QStringLiteral("pacing"));
        if (isInheritSentinel(v)) {
            ov.pacing.reset();
        } else {
            ov.pacing = dish::screen::parsePacingMode(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("codec"))) {
        const QVariant v = map.value(QStringLiteral("codec"));
        if (isInheritSentinel(v)) {
            ov.codec.reset();
        } else {
            ov.codec = dish::screen::parseCodecPreference(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("chroma"))) {
        const QVariant v = map.value(QStringLiteral("chroma"));
        if (isInheritSentinel(v)) {
            ov.chroma.reset();
        } else {
            ov.chroma = dish::screen::parseChromaSubsampling(v.toString().toStdString());
        }
    }
}

void applyAudioAndSessionPatch(dish::screen::StreamSettingsOverride& ov, const QVariantMap& map) {
    if (map.contains(QStringLiteral("audioChannels"))) {
        const QVariant v = map.value(QStringLiteral("audioChannels"));
        if (isInheritSentinel(v)) {
            ov.audioChannels.reset();
        } else {
            ov.audioChannels = v.toInt();
        }
    }
    if (map.contains(QStringLiteral("soundStrategy"))) {
        const QVariant v = map.value(QStringLiteral("soundStrategy"));
        if (isInheritSentinel(v)) {
            ov.soundStrategy.reset();
        } else {
            ov.soundStrategy = dish::screen::parseSoundStrategy(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("displayStrategy"))) {
        const QVariant v = map.value(QStringLiteral("displayStrategy"));
        if (isInheritSentinel(v)) {
            ov.displayStrategy.reset();
        } else {
            ov.displayStrategy = dish::screen::parseDisplayStrategy(v.toString().toStdString());
        }
    }
    if (map.contains(QStringLiteral("sessionMode"))) {
        const QVariant v = map.value(QStringLiteral("sessionMode"));
        if (isInheritSentinel(v)) {
            ov.sessionMode.reset();
        } else {
            ov.sessionMode = dish::screen::parseSessionModePreference(v.toString().toStdString());
        }
    }
}

dish::screen::HostStreamCapabilitySummary parseHostCapsSummary(const QVariantMap& hostCaps) {
    dish::screen::HostStreamCapabilitySummary host{};
    host.known = hostCaps.value(QStringLiteral("known"), false).toBool();
    if (!host.known) { return host; }
    host.hdr10Supported = hostCaps.value(QStringLiteral("hdr10Supported"), true).toBool();
    host.chroma444 = hostCaps.value(QStringLiteral("chroma444"), false).toBool();
    host.pyrowave = hostCaps.value(QStringLiteral("pyrowave"), false).toBool();
    host.virtualDisplayMaxWidth =
        hostCaps.value(QStringLiteral("virtualDisplayMaxWidth"), 0).toInt();
    host.virtualDisplayMaxHeight =
        hostCaps.value(QStringLiteral("virtualDisplayMaxHeight"), 0).toInt();
    host.virtualDisplayMaxRefreshHz =
        hostCaps.value(QStringLiteral("virtualDisplayMaxRefreshHz"), 0).toInt();
    host.physicalMaxRefreshHz = hostCaps.value(QStringLiteral("physicalMaxRefreshHz"), 0).toInt();
    host.maxEncoderWidth = hostCaps.value(QStringLiteral("maxEncoderWidth"), 0).toInt();
    host.maxEncoderHeight = hostCaps.value(QStringLiteral("maxEncoderHeight"), 0).toInt();
    const QStringList codecs = hostCaps.value(QStringLiteral("codecs")).toStringList();
    if (!codecs.isEmpty()) {
        host.hasCodecList = true;
        host.codecAv1 = codecs.contains(QStringLiteral("av1"));
        host.codecHevc = codecs.contains(QStringLiteral("hevc"));
        host.codecH264 = codecs.contains(QStringLiteral("h264"));
    }
    const QStringList pacingModes = hostCaps.value(QStringLiteral("pacingModes")).toStringList();
    if (!pacingModes.isEmpty()) {
        host.hasPacingList = true;
        host.pacingLowestLatency = pacingModes.contains(QStringLiteral("lowest_latency"));
        host.pacingBalanced = pacingModes.contains(QStringLiteral("balanced"));
        host.pacingSmooth = pacingModes.contains(QStringLiteral("smooth"));
    }
    return host;
}

} // namespace

QVariantMap streamSettingsToVariantMap(const dish::screen::StreamQuickSettings& s) {
    QVariantMap m;
    m.insert(QStringLiteral("resolution"),
             QString::fromLatin1(dish::screen::resolutionPresetWireToken(s.resolution).data()));
    m.insert(QStringLiteral("maxWidth"), s.maxWidth);
    m.insert(QStringLiteral("maxHeight"), s.maxHeight);
    m.insert(QStringLiteral("maxFps"), s.maxFps);
    m.insert(QStringLiteral("maxBitrateKbps"), s.maxBitrateKbps);
    m.insert(QStringLiteral("hdr"),
             QString::fromLatin1(dish::screen::hdrPreferenceWireToken(s.hdr).data()));
    m.insert(QStringLiteral("pacing"),
             QString::fromLatin1(dish::screen::pacingModeWireToken(s.pacing).data()));
    m.insert(QStringLiteral("codec"),
             QString::fromLatin1(dish::screen::codecPreferenceWireToken(s.codec).data()));
    m.insert(QStringLiteral("chroma"),
             QString::fromLatin1(dish::screen::chromaWireToken(s.chroma).data()));
    m.insert(QStringLiteral("audioChannels"), s.audioChannels);
    m.insert(QStringLiteral("soundStrategy"),
             QString::fromLatin1(dish::screen::soundStrategyWireToken(s.soundStrategy).data()));
    m.insert(QStringLiteral("displayStrategy"),
             QString::fromLatin1(dish::screen::displayStrategyWireToken(s.displayStrategy).data()));
    m.insert(QStringLiteral("sessionMode"),
             QString::fromLatin1(dish::screen::sessionModeWireToken(s.sessionMode).data()));
    m.insert(QStringLiteral("isAuto"), s.isDefaultAuto());
    return m;
}

QVariantMap provenanceToVariantMap(const dish::screen::StreamFieldProvenance& p) {
    QVariantMap m;
    m.insert(QStringLiteral("resolution"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.resolution).data()));
    m.insert(QStringLiteral("maxFps"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.maxFps).data()));
    m.insert(QStringLiteral("hdr"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.hdr).data()));
    m.insert(QStringLiteral("maxBitrateKbps"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.maxBitrateKbps).data()));
    m.insert(QStringLiteral("pacing"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.pacing).data()));
    m.insert(QStringLiteral("codec"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.codec).data()));
    m.insert(QStringLiteral("chroma"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.chroma).data()));
    m.insert(QStringLiteral("audioChannels"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.audioChannels).data()));
    m.insert(QStringLiteral("soundStrategy"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.soundStrategy).data()));
    m.insert(QStringLiteral("displayStrategy"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.displayStrategy).data()));
    m.insert(QStringLiteral("sessionMode"),
             QString::fromLatin1(dish::screen::streamSettingsTierToken(p.sessionMode).data()));
    return m;
}

QVariantMap overrideCustomFieldsMap(const std::optional<dish::screen::StreamSettingsOverride>& ov) {
    QVariantMap m;
    const bool has = ov.has_value();
    m.insert(QStringLiteral("resolution"), has && ov->hasResolutionOverride());
    m.insert(QStringLiteral("maxFps"), has && ov->maxFps.has_value());
    m.insert(QStringLiteral("hdr"), has && ov->hdr.has_value());
    m.insert(QStringLiteral("maxBitrateKbps"), has && ov->maxBitrateKbps.has_value());
    m.insert(QStringLiteral("pacing"), has && ov->pacing.has_value());
    m.insert(QStringLiteral("codec"), has && ov->codec.has_value());
    m.insert(QStringLiteral("chroma"), has && ov->chroma.has_value());
    m.insert(QStringLiteral("audioChannels"), has && ov->audioChannels.has_value());
    m.insert(QStringLiteral("soundStrategy"), has && ov->soundStrategy.has_value());
    m.insert(QStringLiteral("displayStrategy"), has && ov->displayStrategy.has_value());
    m.insert(QStringLiteral("sessionMode"), has && ov->sessionMode.has_value());
    return m;
}

void applyMapToGlobalSettings(dish::screen::StreamQuickSettings& s, const QVariantMap& map) {
    if (map.contains(QStringLiteral("resolution"))) {
        s.resolution = dish::screen::parseResolutionPreset(
            map.value(QStringLiteral("resolution")).toString().toStdString());
        s.syncDimensionsFromPreset();
    }
    if (map.contains(QStringLiteral("maxWidth")) || map.contains(QStringLiteral("maxHeight"))) {
        if (map.contains(QStringLiteral("maxWidth"))) {
            s.maxWidth = map.value(QStringLiteral("maxWidth")).toInt();
        }
        if (map.contains(QStringLiteral("maxHeight"))) {
            s.maxHeight = map.value(QStringLiteral("maxHeight")).toInt();
        }
        if (!map.contains(QStringLiteral("resolution"))) {
            s.resolution = dish::screen::resolutionPresetFromDimensions(s.maxWidth, s.maxHeight);
        }
    }
    if (map.contains(QStringLiteral("maxFps"))) {
        s.maxFps = map.value(QStringLiteral("maxFps")).toInt();
    }
    if (map.contains(QStringLiteral("maxBitrateKbps"))) {
        s.maxBitrateKbps = map.value(QStringLiteral("maxBitrateKbps")).toInt();
    }
    if (map.contains(QStringLiteral("hdr"))) {
        s.hdr = dish::screen::parseHdrPreference(
            map.value(QStringLiteral("hdr")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("pacing"))) {
        s.pacing = dish::screen::parsePacingMode(
            map.value(QStringLiteral("pacing")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("codec"))) {
        s.codec = dish::screen::parseCodecPreference(
            map.value(QStringLiteral("codec")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("chroma"))) {
        s.chroma = dish::screen::parseChromaSubsampling(
            map.value(QStringLiteral("chroma")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("audioChannels"))) {
        s.audioChannels = map.value(QStringLiteral("audioChannels")).toInt();
    }
    if (map.contains(QStringLiteral("soundStrategy"))) {
        s.soundStrategy = dish::screen::parseSoundStrategy(
            map.value(QStringLiteral("soundStrategy")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("displayStrategy"))) {
        s.displayStrategy = dish::screen::parseDisplayStrategy(
            map.value(QStringLiteral("displayStrategy")).toString().toStdString());
    }
    if (map.contains(QStringLiteral("sessionMode"))) {
        s.sessionMode = dish::screen::parseSessionModePreference(
            map.value(QStringLiteral("sessionMode")).toString().toStdString());
    }
    s.clamp();
}

dish::screen::StreamSettingsOverride applyPatchToOverride(dish::screen::StreamSettingsOverride ov,
                                                          const QVariantMap& map) {
    applyVideoGeometryPatch(ov, map);
    applyVideoEncodingPatch(ov, map);
    applyAudioAndSessionPatch(ov, map);
    ov.clamp();
    return ov;
}

QVariantMap hostStreamCapabilitiesToMap(const composer::HostStreamCapabilitiesView& caps) {
    QVariantMap out;
    out.insert(QStringLiteral("known"), caps.known);
    out.insert(QStringLiteral("liveReconfigureSupported"), caps.liveReconfigureSupported);
    if (!caps.known) { return out; }
    out.insert(QStringLiteral("codecs"), caps.codecs);
    out.insert(QStringLiteral("chroma444"), caps.chroma444);
    out.insert(QStringLiteral("pyrowave"), caps.pyrowave);
    out.insert(QStringLiteral("hdr10Supported"), caps.hdr10Supported);
    out.insert(QStringLiteral("virtualDisplayMaxWidth"), caps.virtualDisplayMaxWidth);
    out.insert(QStringLiteral("virtualDisplayMaxHeight"), caps.virtualDisplayMaxHeight);
    out.insert(QStringLiteral("virtualDisplayMaxRefreshHz"), caps.virtualDisplayMaxRefreshHz);
    out.insert(QStringLiteral("physicalMaxRefreshHz"), caps.physicalMaxRefreshHz);
    out.insert(QStringLiteral("maxEncoderWidth"), caps.maxEncoderWidth);
    out.insert(QStringLiteral("maxEncoderHeight"), caps.maxEncoderHeight);
    out.insert(QStringLiteral("pacingModes"), caps.pacingModes);
    return out;
}

QVariantMap allowedStreamOptionsMap(const dish::screen::DisplayProbeSnapshot& display,
                                    const QVariantMap& hostCaps,
                                    dish::screen::DisplayStrategyPreference strategy) {
    const auto host = parseHostCapsSummary(hostCaps);
    const auto support =
        dish::screen::computeStreamOptionSupport(display, host, strategy, /*clientPyrowave=*/false);

    QVariantMap resolution;
    resolution.insert(QStringLiteral("auto"), true);
    resolution.insert(QStringLiteral("720p"), support.resolution720p);
    resolution.insert(QStringLiteral("1080p"), support.resolution1080p);
    resolution.insert(QStringLiteral("1440p"), support.resolution1440p);
    resolution.insert(QStringLiteral("4k"), support.resolution4k);
    resolution.insert(QStringLiteral("native"), true);

    QVariantMap refresh;
    for (const int fps : dish::screen::kRefreshRateChoicesHz) {
        refresh.insert(QString::number(fps), support.refreshAllowed(fps));
    }

    QVariantMap hdr;
    hdr.insert(QStringLiteral("auto"), true);
    hdr.insert(QStringLiteral("hdr10"), support.hdrOn);
    hdr.insert(QStringLiteral("sdr"), true);
    hdr.insert(QStringLiteral("on"), support.hdrOn);
    hdr.insert(QStringLiteral("off"), true);

    QVariantMap pacing;
    pacing.insert(QStringLiteral("lowest_latency"), support.pacingLowestLatency);
    pacing.insert(QStringLiteral("balanced"), support.pacingBalanced);
    pacing.insert(QStringLiteral("smooth"), support.pacingSmooth);

    QVariantMap codec;
    codec.insert(QStringLiteral("auto"), true);
    codec.insert(QStringLiteral("av1"), support.codecAv1);
    codec.insert(QStringLiteral("hevc"), support.codecHevc);
    codec.insert(QStringLiteral("h264"), support.codecH264);
    codec.insert(QStringLiteral("pyrowave"), support.codecPyrowave);

    QVariantMap chroma;
    chroma.insert(QStringLiteral("420"), true);
    chroma.insert(QStringLiteral("444"), support.chroma444);

    QVariantMap out;
    out.insert(QStringLiteral("resolution"), resolution);
    out.insert(QStringLiteral("refresh"), refresh);
    out.insert(QStringLiteral("hdr"), hdr);
    out.insert(QStringLiteral("pacing"), pacing);
    out.insert(QStringLiteral("codec"), codec);
    out.insert(QStringLiteral("chroma"), chroma);
    return out;
}

void attachResolvedBitrateMeta(QVariantMap& m, const dish::screen::ResolvedStreamSettings& r) {
    m.insert(QStringLiteral("resolvedWidth"), r.resolvedWidth);
    m.insert(QStringLiteral("resolvedHeight"), r.resolvedHeight);
    m.insert(QStringLiteral("resolvedFps"), r.resolvedFps);
    m.insert(QStringLiteral("autoBitrateStartMbps"), r.resolvedSatelliteAutoBitrate.startMbps);
    m.insert(QStringLiteral("autoBitrateCeilingMbps"), r.resolvedSatelliteAutoBitrate.ceilingMbps);
}

QVariantMap displayCapabilitiesToMap(const dish::screen::DisplayProbeSnapshot& d,
                                     const QString& autoSummary) {
    QVariantMap m;
    m.insert(QStringLiteral("width"), d.width);
    m.insert(QStringLiteral("height"), d.height);
    m.insert(QStringLiteral("refreshHz"), d.refreshHz);
    m.insert(QStringLiteral("hdr10"), d.hdr10);
    m.insert(QStringLiteral("maxLuminanceNits"), d.maxLuminanceNits);
    m.insert(QStringLiteral("chroma444Supported"), d.chroma444Supported);
    m.insert(QStringLiteral("av1Supported"), d.av1Supported);
    m.insert(QStringLiteral("hevcSupported"), d.hevcSupported);
    m.insert(QStringLiteral("pyrowaveSupported"), false);
    m.insert(QStringLiteral("hdr10DecodeSupported"), d.hdr10DecodeSupported);
    m.insert(QStringLiteral("maxAudioChannels"), d.maxAudioChannels);
    m.insert(QStringLiteral("summary"), autoSummary);
    return m;
}

} // namespace dish::qml
