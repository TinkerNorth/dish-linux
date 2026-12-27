// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Comprehensive verification suite for D-103 (Global, Per-Game & Live
// Mid-Stream Video/HDR/Refresh Settings) and D-104 (Offline Rich Game Library
// Metadata & Box-Art Cards), plus all P0/P1 audit fixes:
//   - 10-knob StreamQuickSettings 3-tier cascade (Auto -> Global -> Per-PC ->
//     Per-Game -> Live Session), provenance tracking, >120 Hz/240 Hz display
//     probing, dynamic Moonlight Auto bitrate, and Fast Path 1/2/3 classification
//   - StreamQuickSettingsStore sparse persistence, pcId migration, cleanup,
//     and D-101 backward compatibility
//   - AppSettings legacy file migration (including stale `.migrated` replacement)
//     and single-file dish.conf unification across all 5 stores
//   - Thread-safe AppArtCache (TSan-clean concurrent writers/readers, magic-byte
//     and 4 MiB validation, ETag disk cache, bounded LRU eviction, revisioned
//     `?v=<rev>` URLs, percent-encoded request parsing)
//   - D-104 ScreenAppDto additive metadata & art variants + legacy fallback,
//     Moonlight `<IsHdrSupported>` parsing, and AppLibraryLogic sorting/filtering
//   - Zero HDR10 latch in ScreenVideoDecoder + MoonlightRtsp 240 Hz/HDR10/4:4:4

#include "Models/ScreenModels.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "core/moonlight/MoonlightXml.h"
#include "core/screen/AppLibraryLogic.h"
#include "core/screen/StreamClock.h"
#include "core/screen/StreamQuickSettings.h"
#include "core/screen/ViewerLink.h"
#include "repository/AppSettings.h"
#include "source/screen/AppArtCache.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/ControllerDbPreferenceStore.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/UiPreferenceStore.h"
#include "source/store/UpdatePreferenceStore.h"

#include <QBuffer>
#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QString>
#include <QTemporaryDir>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

QByteArray makeValidPngBytes(int width, int height, const QColor& color) {
    QImage img(width, height, QImage::Format_ARGB32);
    img.fill(color);
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

} // namespace

TEST_CASE("D-103 3-tier cascade resolves Auto -> Global -> Per-PC -> Per-Game -> Live with "
          "exact provenance and >=240 Hz display support",
          "[d103][stream-settings]") {
    using namespace dish::screen;

    DisplayProbeSnapshot oled240{};
    oled240.width = 3840;
    oled240.height = 2160;
    oled240.refreshHz = 240;
    oled240.hdr10 = true;
    oled240.maxLuminanceNits = 1000;
    oled240.chroma444Supported = true;
    oled240.av1Supported = true;
    oled240.hevcSupported = true;
    oled240.hdr10DecodeSupported = true;

    CHECK(formatDisplayProbeSummary(oled240) == "3840\xC3\x97"
                                                "2160 \xC2\xB7 240 Hz \xC2\xB7 HDR10");

    // All Auto resolves directly to the probed 4K 240 Hz HDR10 display (no 120 Hz cap!).
    StreamQuickSettings global{};
    const auto allAuto = resolveStreamSettings(oled240, global);
    CHECK(allAuto.resolvedWidth == 3840);
    CHECK(allAuto.resolvedHeight == 2160);
    CHECK(allAuto.resolvedFps == 240);
    CHECK(allAuto.resolvedHdr10);
    CHECK(allAuto.resolvedCodec == CodecPreference::Av1);
    CHECK(allAuto.source.resolution == StreamSettingsTier::Auto);
    CHECK(allAuto.source.maxFps == StreamSettingsTier::Auto);
    CHECK(allAuto.source.hdr == StreamSettingsTier::Auto);

    // Tier 1 Global sets HEVC + 120 Hz.
    global.codec = CodecPreference::Hevc;
    global.maxFps = 120;

    // Tier 2 Per-PC overrides HDR -> Off and Bitrate -> 80 Mbps.
    StreamSettingsOverride pcOv{};
    pcOv.hdr = HdrPreference::Off;
    pcOv.maxBitrateKbps = 80000;

    // Tier 3 Per-Game overrides Resolution -> 1440p and HDR -> On (HDR10), overriding Per-PC.
    StreamSettingsOverride gameOv{};
    gameOv.resolution = ResolutionPreset::R1440p;
    gameOv.hdr = HdrPreference::On;

    // Tier 4 Live Session overrides Bitrate -> 0 (Auto reset!) and Pacing -> LowestLatency.
    StreamSettingsOverride liveOv{};
    liveOv.maxBitrateKbps = 0;
    liveOv.pacing = FramePacingMode::LowestLatency;

    const auto r = resolveStreamSettings(oled240, global, pcOv, gameOv, liveOv);
    CHECK(r.effective.resolution == ResolutionPreset::R1440p);
    CHECK(r.resolvedWidth == 2560);
    CHECK(r.resolvedHeight == 1440);
    CHECK(r.source.resolution == StreamSettingsTier::PerGame);

    CHECK(r.effective.maxFps == 120);
    CHECK(r.resolvedFps == 120);
    CHECK(r.source.maxFps == StreamSettingsTier::Global);

    CHECK(r.effective.hdr == HdrPreference::On);
    CHECK(r.resolvedHdr10);
    CHECK(r.source.hdr == StreamSettingsTier::PerGame);

    CHECK(r.effective.maxBitrateKbps == 0);
    CHECK(r.source.maxBitrateKbps == StreamSettingsTier::LiveSession);
    CHECK(r.resolvedMoonlightBitrateKbps > 30000);
    CHECK(r.resolvedMoonlightBitrateKbps <= 150000);

    CHECK(r.effective.pacing == FramePacingMode::LowestLatency);
    CHECK(r.source.pacing == StreamSettingsTier::LiveSession);
    CHECK(r.effective.codec == CodecPreference::Hevc);
    CHECK(r.source.codec == StreamSettingsTier::Global);

    // diffFromBase isolates only fields changed relative to base.
    StreamQuickSettings target = global;
    target.audioChannels = 6;
    target.chroma = ChromaSubsampling::Yuv444;
    const auto diff = StreamSettingsOverride::diffFromBase(global, target);
    CHECK(diff.overrideCount() == 2);
    CHECK(diff.audioChannels == 6);
    CHECK(diff.chroma == ChromaSubsampling::Yuv444);
    CHECK_FALSE(diff.maxFps.has_value());
}

TEST_CASE("D-103 dynamic Moonlight Auto bitrate scaling and live Fast Path 1/2/3 classification",
          "[d103][stream-settings][moonlight]") {
    using namespace dish::screen;

    const int deck800p90 =
        computeMoonlightAutoBitrateKbps(1280, 800, 90, CodecPreference::Hevc, true, false);
    const int fhd60 =
        computeMoonlightAutoBitrateKbps(1920, 1080, 60, CodecPreference::H264, false, false);
    const int qhd120 =
        computeMoonlightAutoBitrateKbps(2560, 1440, 120, CodecPreference::Hevc, false, false);
    const int uhd120Hdr =
        computeMoonlightAutoBitrateKbps(3840, 2160, 120, CodecPreference::Hevc, true, false);
    const int uhd120Av1 =
        computeMoonlightAutoBitrateKbps(3840, 2160, 120, CodecPreference::Av1, true, false);

    CHECK(deck800p90 >= 10000);
    CHECK(fhd60 == 20000);
    CHECK(qhd120 > fhd60);
    CHECK(uhd120Hdr > qhd120);
    CHECK(uhd120Av1 < uhd120Hdr);
    CHECK(uhd120Hdr <= 150000);

    // Fast Path classification on Satellite vs Moonlight
    StreamQuickSettings base{};
    CHECK(classifyLiveReconfigurePath(base, base, false) == LiveReconfigurePath::None);

    StreamQuickSettings bitrateOnly = base;
    bitrateOnly.maxBitrateKbps = 50000;
    CHECK(classifyLiveReconfigurePath(base, bitrateOnly, false) == LiveReconfigurePath::FastPath1);
    CHECK(classifyLiveReconfigurePath(base, bitrateOnly, true) == LiveReconfigurePath::FastPath3);

    StreamQuickSettings pacingOnly = base;
    pacingOnly.pacing = FramePacingMode::LowestLatency;
    CHECK(classifyLiveReconfigurePath(base, pacingOnly, false) == LiveReconfigurePath::FastPath1);
    CHECK(classifyLiveReconfigurePath(base, pacingOnly, true) == LiveReconfigurePath::FastPath1);

    StreamQuickSettings hdrChange = base;
    hdrChange.hdr = HdrPreference::Off;
    CHECK(classifyLiveReconfigurePath(base, hdrChange, false) == LiveReconfigurePath::FastPath2);
    CHECK(classifyLiveReconfigurePath(base, hdrChange, true) == LiveReconfigurePath::FastPath3);

    StreamQuickSettings codecChange = base;
    codecChange.codec = CodecPreference::Av1;
    CHECK(classifyLiveReconfigurePath(base, codecChange, false) == LiveReconfigurePath::FastPath3);
    CHECK(classifyLiveReconfigurePath(base, codecChange, true) == LiveReconfigurePath::FastPath3);

    // Verify wire tokens accept both legacy camelCase and canonical snake_case
    CHECK(pacingModeWireToken(FramePacingMode::LowestLatency) == "lowest_latency");
    CHECK(parsePacingMode("lowest_latency") == FramePacingMode::LowestLatency);
    CHECK(parsePacingMode("lowestLatency") == FramePacingMode::LowestLatency);
}

TEST_CASE("D-103 StreamQuickSettingsStore persists 3 tiers, migrates PC IDs, cleans up forgotten "
          "PCs, and reads legacy D-101 payloads",
          "[d103][store]") {
    using namespace dish::screen;
    using dish::source::StreamQuickSettingsStore;

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString iniPath = tmp.filePath(QStringLiteral("settings.conf"));

    // Seed legacy D-101 6-knob payload (with old "lowestLatency" token & no resolution/chroma/etc.)
    {
        QSettings legacy(iniPath, QSettings::IniFormat);
        QJsonObject obj;
        obj.insert(QStringLiteral("maxWidth"), 2560);
        obj.insert(QStringLiteral("maxHeight"), 1440);
        obj.insert(QStringLiteral("maxFps"), 120);
        obj.insert(QStringLiteral("maxBitrateKbps"), 45000);
        obj.insert(QStringLiteral("hdr"), QStringLiteral("on"));
        obj.insert(QStringLiteral("pacing"), QStringLiteral("lowestLatency"));
        obj.insert(QStringLiteral("codec"), QStringLiteral("hevc"));
        obj.insert(QStringLiteral("audioChannels"), 6);
        legacy.setValue(QLatin1String(StreamQuickSettingsStore::kSettingsKey),
                        QJsonDocument(obj).toJson(QJsonDocument::Compact));
        legacy.sync();
    }

    {
        StreamQuickSettingsStore store(std::make_unique<QSettings>(iniPath, QSettings::IniFormat));
        const auto g = store.global();
        CHECK(g.resolution == ResolutionPreset::R1440p);
        CHECK(g.maxWidth == 2560);
        CHECK(g.maxHeight == 1440);
        CHECK(g.maxFps == 120);
        CHECK(g.maxBitrateKbps == 45000);
        CHECK(g.hdr == HdrPreference::On);
        CHECK(g.pacing == FramePacingMode::LowestLatency);
        CHECK(g.codec == CodecPreference::Hevc);
        CHECK(g.audioChannels == 6);

        StreamSettingsOverride pcOv{};
        pcOv.displayStrategy = DisplayStrategyPreference::VirtualDisplay;
        store.setPcOverride(QStringLiteral("mid:old-pc"), pcOv);

        StreamSettingsOverride gameOv{};
        gameOv.maxFps = 90;
        gameOv.chroma = ChromaSubsampling::Yuv444;
        store.setGameOverride(QStringLiteral("mid:old-pc"), QStringLiteral("steam:1091500"),
                              gameOv);
        CHECK(store.hasPcOverride(QStringLiteral("mid:old-pc")));
        CHECK(store.hasGameOverride(QStringLiteral("mid:old-pc"), QStringLiteral("steam:1091500")));

        // Migrate connection ID -> both per-PC and per-game keys move cleanly.
        store.migratePcId(QStringLiteral("mid:old-pc"), QStringLiteral("mid:new-pc"));
        CHECK_FALSE(store.hasPcOverride(QStringLiteral("mid:old-pc")));
        CHECK(store.hasPcOverride(QStringLiteral("mid:new-pc")));
        CHECK(store.hasGameOverride(QStringLiteral("mid:new-pc"), QStringLiteral("steam:1091500")));
    }

    // Reload from disk and verify persistence + removePc cleanup.
    {
        StreamQuickSettingsStore reloaded(
            std::make_unique<QSettings>(iniPath, QSettings::IniFormat));
        REQUIRE(reloaded.hasPcOverride(QStringLiteral("mid:new-pc")));
        REQUIRE(reloaded.hasGameOverride(QStringLiteral("mid:new-pc"),
                                         QStringLiteral("steam:1091500")));

        const auto pcOv = reloaded.pcOverride(QStringLiteral("mid:new-pc"));
        CHECK(pcOv->displayStrategy == DisplayStrategyPreference::VirtualDisplay);
        const auto gameOv =
            reloaded.gameOverride(QStringLiteral("mid:new-pc"), QStringLiteral("steam:1091500"));
        CHECK(gameOv->maxFps == 90);
        CHECK(gameOv->chroma == ChromaSubsampling::Yuv444);

        reloaded.removePc(QStringLiteral("mid:new-pc"));
        CHECK_FALSE(reloaded.hasPcOverride(QStringLiteral("mid:new-pc")));
        CHECK_FALSE(reloaded.hasGameOverride(QStringLiteral("mid:new-pc"),
                                             QStringLiteral("steam:1091500")));
    }
}

TEST_CASE("P1 AppSettings migrateLegacyFile replaces stale .migrated backup without clobbering",
          "[d103][settings][migration]") {
    using namespace dish::repository;

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString targetPath = tmp.filePath(QStringLiteral("dish.conf"));
    const QString legacyPath = tmp.filePath(QStringLiteral("Dish.conf"));
    const QString migratedPath = legacyPath + QStringLiteral(".migrated");

    // Pre-create a stale `.migrated` file (simulating a previous upgrade before the
    // split QSettings bug re-created TinkerNorth/Dish.conf).
    {
        QFile stale(migratedPath);
        REQUIRE(stale.open(QIODevice::WriteOnly));
        stale.write("stale-backup\n");
    }

    QSettings target(targetPath, QSettings::IniFormat);
    target.setValue(QStringLiteral("ui/scale"), 1.5);
    target.sync();

    {
        QSettings legacy(legacyPath, QSettings::IniFormat);
        legacy.setValue(QStringLiteral("ui/scale"), 1.0); // MUST NOT overwrite target!
        legacy.setValue(QStringLiteral("stream_quick_settings_v1"), QStringLiteral("{\"fps\":90}"));
        legacy.sync();
    }

    CHECK(migrateLegacyFile(target, legacyPath));
    CHECK(target.value(QStringLiteral("ui/scale")).toDouble() == 1.5);
    CHECK(target.value(QStringLiteral("stream_quick_settings_v1")).toString() ==
          QStringLiteral("{\"fps\":90}"));
    CHECK_FALSE(QFile::exists(legacyPath));
    CHECK(QFile::exists(migratedPath));

    // Second call is a clean no-op.
    CHECK_FALSE(migrateLegacyFile(target, legacyPath));
}

TEST_CASE("P0/D-104 AppArtCache is thread-safe, validates magic bytes/size, persists ETags on "
          "disk, evicts LRU, and increments URL revisions",
          "[d104][artcache]") {
    using namespace dish::source::screen;

    // 1. Request ID parsing with percent-encoded connectionId/appId and query rev
    const auto parsed =
        AppArtCache::parseRequestId(QStringLiteral("mid%3Aden-1/steam%3A1091500/hero?v=7"));
    REQUIRE(parsed.valid);
    CHECK(parsed.connectionId == QStringLiteral("mid:den-1"));
    CHECK(parsed.appId == QStringLiteral("steam:1091500"));
    CHECK(parsed.variant == QStringLiteral("hero"));

    // Legacy 2-segment URL defaults to "cover"
    const auto parsedLegacy = AppArtCache::parseRequestId(QStringLiteral("pc1/game1?v=2"));
    REQUIRE(parsedLegacy.valid);
    CHECK(parsedLegacy.variant == QStringLiteral("cover"));

    // 2. Magic-byte & size validation
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString cacheDir = tmp.filePath(QStringLiteral("art"));
    AppArtCache cache(cacheDir, 4U * 1024U * 1024U, 2U * 1024U * 1024U);

    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("bad1"), QStringLiteral("cover"),
                          QByteArrayLiteral("<html>not an image</html>"), QStringLiteral("e0")));
    CHECK_FALSE(cache.hasCachedArt(QStringLiteral("pc1"), QStringLiteral("bad1")));

    // Oversized (> 4 MiB) payload rejected
    QByteArray huge(static_cast<qsizetype>(AppArtCache::kMaxSingleArtBytes + 64U), '\0');
    huge[0] = '\x89';
    huge[1] = 'P';
    huge[2] = 'N';
    huge[3] = 'G';
    huge[4] = '\r';
    huge[5] = '\n';
    huge[6] = '\x1a';
    huge[7] = '\n';
    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("huge"), QStringLiteral("cover"),
                          huge, QStringLiteral("e-huge")));

    // Valid PNG put -> revision bumps, URL includes ?v=<rev>, ETag persisted
    const QByteArray pngRed = makeValidPngBytes(40, 60, Qt::red);
    const QByteArray pngBlue = makeValidPngBytes(40, 60, Qt::blue);
    REQUIRE(cache.put(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                      QStringLiteral("cover"), pngRed, QStringLiteral("\"etag-v1\"")));
    CHECK(cache.hasCachedArt(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                             QStringLiteral("cover")));
    CHECK(cache.etagFor(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                        QStringLiteral("cover")) == QStringLiteral("\"etag-v1\""));
    const std::uint64_t rev1 = cache.revisionFor(
        QStringLiteral("mid:pc1"), QStringLiteral("steam:42"), QStringLiteral("cover"));
    CHECK(rev1 >= 1ULL);
    const QString url1 = cache.imageUrl(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                                        QStringLiteral("cover"));
    CHECK(url1 ==
          QStringLiteral("image://dishart/mid%3Apc1/steam%3A42/cover?v=") + QString::number(rev1));

    const QImage img1 = cache.loadImage(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                                        QStringLiteral("cover"), QSize(20, 30));
    REQUIRE_FALSE(img1.isNull());
    CHECK(img1.width() <= 20);
    CHECK(img1.height() <= 30);

    // Updating the same key bumps revision and invalidates stale cached QImage
    REQUIRE(cache.put(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                      QStringLiteral("cover"), pngBlue, QStringLiteral("\"etag-v2\"")));
    const std::uint64_t rev2 = cache.revisionFor(
        QStringLiteral("mid:pc1"), QStringLiteral("steam:42"), QStringLiteral("cover"));
    CHECK(rev2 > rev1);
    CHECK(cache.etagFor(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                        QStringLiteral("cover")) == QStringLiteral("\"etag-v2\""));

    // Fresh cache instance over same directory recovers ETag and image from disk!
    {
        AppArtCache diskReload(cacheDir);
        CHECK(diskReload.hasCachedArt(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                                      QStringLiteral("cover")));
        CHECK(diskReload.etagFor(QStringLiteral("mid:pc1"), QStringLiteral("steam:42"),
                                 QStringLiteral("cover")) == QStringLiteral("\"etag-v2\""));
        const QImage loaded = diskReload.loadImage(
            QStringLiteral("mid:pc1"), QStringLiteral("steam:42"), QStringLiteral("cover"), {});
        REQUIRE_FALSE(loaded.isNull());
        CHECK(loaded.size() == QSize(40, 60));
    }

    // 3. Multi-threaded stress (TSan-clean concurrent writers + readers + URL builders)
    std::atomic<bool> stop{false};
    std::vector<std::thread> workers;
    workers.emplace_back([&] {
        for (int i = 0; i < 40; ++i) {
            const QByteArray& blob = (i % 2 == 0) ? pngRed : pngBlue;
            cache.put(QStringLiteral("mid:pc1"), QStringLiteral("app-%1").arg(i % 6),
                      QStringLiteral("cover"), blob, QStringLiteral("e-%1").arg(i));
        }
        stop.store(true, std::memory_order_release);
    });
    for (int t = 0; t < 3; ++t) {
        workers.emplace_back([&, t] {
            int iter = 0;
            while (!stop.load(std::memory_order_acquire) || iter < 12) {
                const QString id = QStringLiteral("app-%1").arg((iter + t) % 6);
                (void)cache.imageUrl(QStringLiteral("mid:pc1"), id, QStringLiteral("cover"));
                (void)cache.etagFor(QStringLiteral("mid:pc1"), id, QStringLiteral("cover"));
                (void)cache.loadImage(QStringLiteral("mid:pc1"), id, QStringLiteral("cover"),
                                      QSize(32, 48));
                ++iter;
            }
        });
    }
    for (auto& w : workers) { w.join(); }

    // 4. Disk LRU eviction respects tight disk budget
    QTemporaryDir smallDir;
    REQUIRE(smallDir.isValid());
    const QByteArray bigPng = makeValidPngBytes(128, 128, Qt::green);
    AppArtCache tightCache(smallDir.filePath(QStringLiteral("tight")), 1024U * 1024U,
                           static_cast<std::size_t>(bigPng.size()) * 2U + 128U);
    for (int i = 0; i < 6; ++i) {
        REQUIRE(tightCache.put(QStringLiteral("pc"), QStringLiteral("g%1").arg(i),
                               QStringLiteral("cover"), bigPng, QStringLiteral("e%1").arg(i)));
    }
    int remainingOnDisk = 0;
    for (int i = 0; i < 6; ++i) {
        if (tightCache.hasCachedArt(QStringLiteral("pc"), QStringLiteral("g%1").arg(i),
                                    QStringLiteral("cover"))) {
            ++remainingOnDisk;
        }
    }
    CHECK(remainingOnDisk <= 3);
    CHECK(remainingOnDisk >= 1);
}

TEST_CASE("D-104 ScreenAppDto parses rich additive metadata, nested art variants, and legacy "
          "fields; Moonlight XML parses <IsHdrSupported>",
          "[d104][models][moonlight]") {
    using namespace dish::models;

    QJsonObject cover;
    cover.insert(QStringLiteral("available"), true);
    cover.insert(QStringLiteral("etag"), QStringLiteral("sha256:cover1"));
    cover.insert(QStringLiteral("aspect"), QStringLiteral("2:3"));
    QJsonObject hero;
    hero.insert(QStringLiteral("available"), true);
    hero.insert(QStringLiteral("etag"), QStringLiteral("sha256:hero1"));
    hero.insert(QStringLiteral("aspect"), QStringLiteral("16:9"));
    QJsonObject art;
    art.insert(QStringLiteral("cover"), cover);
    art.insert(QStringLiteral("hero"), hero);

    QJsonObject raw;
    raw.insert(QStringLiteral("id"), QStringLiteral("steam:1091500"));
    raw.insert(QStringLiteral("kind"), QStringLiteral("game"));
    raw.insert(QStringLiteral("name"), QStringLiteral("The Witcher 3"));
    raw.insert(QStringLiteral("sortTitle"), QStringLiteral("Witcher 3"));
    raw.insert(QStringLiteral("source"), QStringLiteral("steam"));
    raw.insert(QStringLiteral("category"), QStringLiteral("game"));
    raw.insert(QStringLiteral("installed"), true);
    raw.insert(QStringLiteral("lastPlayed"), static_cast<qint64>(1740000000));
    raw.insert(QStringLiteral("playtimeMinutes"), 4320);
    raw.insert(QStringLiteral("sizeOnDiskBytes"), static_cast<qint64>(55000000000LL));
    raw.insert(QStringLiteral("releaseYear"), 2015);
    raw.insert(QStringLiteral("genres"),
               QJsonArray{QStringLiteral("RPG"), QStringLiteral("Action")});
    raw.insert(QStringLiteral("favorite"), true);
    raw.insert(QStringLiteral("hdrSupported"), true);
    raw.insert(QStringLiteral("art"), art);

    const ScreenAppDto dto = ScreenAppDto::fromJson(raw);
    CHECK(dto.id == QStringLiteral("steam:1091500"));
    CHECK(dto.sortTitle == QStringLiteral("Witcher 3"));
    CHECK(dto.lastPlayed == 1740000000);
    CHECK(dto.playtimeMinutes == 4320);
    CHECK(dto.sizeOnDiskBytes == 55000000000ULL);
    CHECK(dto.releaseYear == 2015);
    CHECK(dto.genres == QStringList{QStringLiteral("RPG"), QStringLiteral("Action")});
    CHECK(dto.favorite);
    CHECK(dto.hdrSupported);
    CHECK(dto.art.cover.available);
    CHECK(dto.art.cover.etag == QStringLiteral("sha256:cover1"));
    CHECK(dto.art.hero.available);
    CHECK(dto.hasArt);
    CHECK(dto.artEtag == QStringLiteral("sha256:cover1"));

    // Round-trip through toJson()
    const ScreenAppDto rt = ScreenAppDto::fromJson(dto.toJson());
    CHECK(rt == dto);

    // Legacy Satellite payload (only hasArt + artEtag, no nested art object)
    QJsonObject legacy;
    legacy.insert(QStringLiteral("id"), QStringLiteral("steam:400"));
    legacy.insert(QStringLiteral("name"), QStringLiteral("Portal"));
    legacy.insert(QStringLiteral("hasArt"), true);
    legacy.insert(QStringLiteral("artEtag"), QStringLiteral("legacy-etag"));
    const ScreenAppDto legDto = ScreenAppDto::fromJson(legacy);
    CHECK(legDto.hasArt);
    CHECK(legDto.art.cover.available);
    CHECK(legDto.art.cover.etag == QStringLiteral("legacy-etag"));

    // Moonlight XML <IsHdrSupported> parsing
    const std::string appListXml =
        "<root status_code=\"200\">"
        "<App><IsHdrSupported>1</IsHdrSupported><AppTitle>Cyberpunk "
        "2077</AppTitle><ID>101</ID></App>"
        "<App><IsHdrSupported>0</IsHdrSupported><AppTitle>Desktop</AppTitle><ID>102</ID></App>"
        "</root>";
    const auto parsed = dish::moonxml::parseAppList(appListXml);
    REQUIRE(parsed.size() == 2U);
    CHECK(parsed[0].title == "Cyberpunk 2077");
    CHECK(parsed[0].id == "101");
    CHECK(parsed[0].hdrSupported);
    CHECK(parsed[1].title == "Desktop");
    CHECK_FALSE(parsed[1].hdrSupported);
}

TEST_CASE(
    "D-104 AppLibraryLogic deterministic sort, filtering, launcher partitioning, and monogram",
    "[d104][library]") {
    using namespace dish::screen;

    LibraryItemKey desktop{
        .id = "desktop", .name = "Desktop", .kind = "desktop", .category = "desktop"};
    LibraryItemKey bigPic{.id = "steam",
                          .name = "Steam Big Picture",
                          .kind = "steamBigPicture",
                          .category = "launcher"};
    LibraryItemKey runningGame{.id = "g1",
                               .name = "Hades II",
                               .source = "steam",
                               .running = true,
                               .lastPlayed = 100,
                               .playtimeMinutes = 50};
    LibraryItemKey recentGame{.id = "g2",
                              .name = "Elden Ring",
                              .source = "steam",
                              .hasCustomSettings = true,
                              .lastPlayed = 500,
                              .playtimeMinutes = 120};
    LibraryItemKey mostPlayed{.id = "g3",
                              .name = "Baldur's Gate 3",
                              .source = "gog",
                              .lastPlayed = 0,
                              .playtimeMinutes = 900};
    LibraryItemKey alphaA{.id = "g4", .name = "Alan Wake 2", .source = "epic"};

    CHECK(isWidescreenLauncherItem(desktop));
    CHECK(isWidescreenLauncherItem(bigPic));
    CHECK_FALSE(isWidescreenLauncherItem(runningGame));

    // Launcher ordering: Desktop always first
    CHECK(compareLauncherItems(desktop, bigPic));
    CHECK_FALSE(compareLauncherItems(bigPic, desktop));

    // Default game sort: Running desc -> Recently played desc -> Most played desc -> Name asc
    std::vector<LibraryItemKey> games{alphaA, mostPlayed, recentGame, runningGame};
    std::sort(games.begin(), games.end(), [](const auto& a, const auto& b) {
        return compareLibraryItems(a, b, LibrarySortMode::Default);
    });
    REQUIRE(games.size() == 4U);
    CHECK(games[0].id == "g1"); // Running
    CHECK(games[1].id == "g2"); // Recently played
    CHECK(games[2].id == "g3"); // Most played
    CHECK(games[3].id == "g4"); // Name A-Z

    // Filters
    CHECK(matchesLibraryFilter(recentGame, "elden", "all"));
    CHECK(matchesLibraryFilter(recentGame, "", "custom"));
    CHECK_FALSE(matchesLibraryFilter(mostPlayed, "", "custom"));
    CHECK(matchesLibraryFilter(mostPlayed, "", "source:gog"));
    CHECK_FALSE(matchesLibraryFilter(recentGame, "", "source:gog"));
    CHECK(matchesLibraryFilter(runningGame, "", "running"));

    // Fallback monogram
    CHECK(fallbackMonogram("Elden Ring") == "ER");
    CHECK(fallbackMonogram("Hades") == "H");
    CHECK(fallbackMonogram("   ") == "G");
}

TEST_CASE("D-103 zero HDR10 latch in ScreenVideoDecoder and MoonlightRtsp 240 Hz/HDR10/4:4:4 SDP",
          "[d103][hdr][moonlight]") {
    using namespace dish::source::screen;

    dish::screen::DecoderLink link{};
    dish::screen::StreamClock clock{};
    VideoFrameExchange exchange{};
    ScreenVideoDecoder::Callbacks cbs{};
    ScreenVideoDecoder decoder(VideoCodecId::Hevc, {DecoderBackend::Software}, 60U, link, clock,
                               exchange, cbs, -1, true);
    CHECK(decoder.streamHdr10());
    decoder.setStreamHdr10(false);
    CHECK_FALSE(decoder.streamHdr10());
    decoder.setStreamHdr10(true);
    CHECK(decoder.streamHdr10());

    // Moonlight RTSP ANNOUNCE carries 240 Hz, HDR10, 4:4:4, and 7.1 surround cleanly.
    dish::moonrtsp::StreamConfig cfg{};
    cfg.width = 2560;
    cfg.height = 1440;
    cfg.fps = 240;
    cfg.bitrateKbps = 95000;
    cfg.bitStreamFormat = 1; // HEVC
    cfg.hdr10 = true;
    cfg.chroma444 = true;
    cfg.audioChannels = 8;
    const std::string sdp = dish::moonrtsp::buildAnnouncePayload(cfg);
    CHECK(sdp.find("x-nv-video[0].clientViewportWd:2560") != std::string::npos);
    CHECK(sdp.find("x-nv-video[0].clientViewportHt:1440") != std::string::npos);
    CHECK(sdp.find("x-nv-video[0].maxFPS:240") != std::string::npos);
    CHECK(sdp.find("x-nv-vqos[0].bw.maximumBitrateKbps:95000") != std::string::npos);
    CHECK(sdp.find("x-nv-video[0].dynamicRangeMode:1") != std::string::npos);
    CHECK(sdp.find("x-nv-video[0].encoderCscMode:5") != std::string::npos);
    CHECK(sdp.find("x-nv-video[0].chromaSamplingType:1") != std::string::npos);
    CHECK(sdp.find("x-nv-audio.surround.numChannels:8") != std::string::npos);
}
