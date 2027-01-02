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

#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "TestEventLoop.h"
#include "Util/FallbackMonogram.h"
#include "core/library/FallbackArt.h"
#include "core/moonlight/MoonlightRtsp.h"
#include "source/moonlight/MoonlightXmlParser.h"
#include "core/screen/AppLibraryLogic.h"
#include "core/screen/StreamClock.h"
#include "core/screen/StreamQuickSettings.h"
#include "core/screen/ViewerLink.h"
#include "repository/AppSettings.h"
#include "source/http/HttpExchange.h"
#include "source/screen/AppArtCache.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/MultiStreamController.h"
#include "source/screen/ScreenVideoDecoder.h"
#include "source/screen/VideoFrameSurface.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/ControllerDbPreferenceStore.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/UiPreferenceStore.h"
#include "source/store/UpdatePreferenceStore.h"

#include <QBuffer>
#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>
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

    // BMP is accepted via QImageReader::imageFormat allowlist (H16).
    QByteArray bmpBytes;
    {
        QImage bmpImg(16, 16, QImage::Format_ARGB32);
        bmpImg.fill(Qt::yellow);
        QBuffer bmpBuf(&bmpBytes);
        REQUIRE(bmpBuf.open(QIODevice::WriteOnly));
        REQUIRE(bmpImg.save(&bmpBuf, "BMP"));
    }
    CHECK(cache.put(QStringLiteral("pc1"), QStringLiteral("bmp1"), QStringLiteral("icon"), bmpBytes,
                    QStringLiteral("e-bmp")));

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
    tightCache.waitForPendingEviction();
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

TEST_CASE("X-13 AppArtCache rejects truncated PNG, JPEG, and BMP artwork",
          "[d104][artcache][x13]") {
    using namespace dish::source::screen;
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    AppArtCache cache(tmp.filePath(QStringLiteral("art")));

    // 1. Truncated PNG (cut before IEND) is rejected and leaves nothing cached.
    const QByteArray fullPng = makeValidPngBytes(32, 32, Qt::red);
    REQUIRE(fullPng.size() > 24);
    const QByteArray truncatedPng = fullPng.left(fullPng.size() - 8);
    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("png-cut"), QStringLiteral("cover"),
                          truncatedPng, QStringLiteral("e-png")));
    CHECK_FALSE(cache.hasCachedArt(QStringLiteral("pc1"), QStringLiteral("png-cut"),
                                   QStringLiteral("cover")));
    CHECK(cache.put(QStringLiteral("pc1"), QStringLiteral("png-ok"), QStringLiteral("cover"),
                    fullPng, QStringLiteral("e-png-ok")));

    // 2. Truncated JPEG (missing FFD9 EOI, which libjpeg otherwise decodes partially) is rejected,
    //    while a valid JPEG carrying trailing padding bytes after EOI is accepted.
    QByteArray fullJpeg;
    {
        QImage img(48, 48, QImage::Format_RGB32);
        img.fill(Qt::darkGreen);
        QBuffer buf(&fullJpeg);
        REQUIRE(buf.open(QIODevice::WriteOnly));
        REQUIRE(img.save(&buf, "JPEG", 90));
    }
    REQUIRE(fullJpeg.size() > 32);
    const QByteArray truncatedJpeg = fullJpeg.left(fullJpeg.size() / 2);
    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("jpg-cut"), QStringLiteral("cover"),
                          truncatedJpeg, QStringLiteral("e-jpg")));
    CHECK_FALSE(cache.hasCachedArt(QStringLiteral("pc1"), QStringLiteral("jpg-cut"),
                                   QStringLiteral("cover")));
    CHECK(cache.put(QStringLiteral("pc1"), QStringLiteral("jpg-ok"), QStringLiteral("cover"),
                    fullJpeg, QStringLiteral("e-jpg-ok")));
    QByteArray paddedJpeg = fullJpeg;
    paddedJpeg.append(QByteArray("\x00\x00\n", 3));
    CHECK(cache.put(QStringLiteral("pc1"), QStringLiteral("jpg-pad"), QStringLiteral("cover"),
                    paddedJpeg, QStringLiteral("e-jpg-pad")));

    // 3. Truncated BMP (shorter than declared bfSize) is rejected.
    QByteArray fullBmp;
    {
        QImage img(24, 24, QImage::Format_ARGB32);
        img.fill(Qt::cyan);
        QBuffer buf(&fullBmp);
        REQUIRE(buf.open(QIODevice::WriteOnly));
        REQUIRE(img.save(&buf, "BMP"));
    }
    REQUIRE(fullBmp.size() > 40);
    const QByteArray truncatedBmp = fullBmp.left(fullBmp.size() / 2);
    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("bmp-cut"), QStringLiteral("cover"),
                          truncatedBmp, QStringLiteral("e-bmp")));
    CHECK_FALSE(cache.hasCachedArt(QStringLiteral("pc1"), QStringLiteral("bmp-cut"),
                                   QStringLiteral("cover")));

    // 4. Truncated GIF whose cut lands on 0x3B inside an LZW sub-block must be rejected, while a
    //    complete GIF89a (even with trailing padding after 0x3B) passes structural validation.
    const unsigned char kValidGifRaw[] = {
        'G',  'I',  'F',  '8',  '9',  'a',                          // signature
        0x01, 0x00, 0x01, 0x00,                                     // 1x1
        0x80, 0x00, 0x00,                                           // GCT (2 colors)
        0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF,                         // 2 RGB entries
        0x2C, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, // image descriptor
        0x02, 0x02, 0x44, 0x01, 0x00,                               // LZW min=2, sub-block, end
        0x3B                                                        // trailer
    };
    const QByteArray validGif(reinterpret_cast<const char*>(kValidGifRaw),
                              static_cast<qsizetype>(sizeof(kValidGifRaw)));
    QByteArray gifCutOn3B = validGif.left(31);  // mid-LZW sub-block declaring 2 bytes
    gifCutOn3B.append(static_cast<char>(0x3B)); // lands on 0x3B inside sub-block payload!
    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("gif-cut3b"),
                          QStringLiteral("cover"), gifCutOn3B, QStringLiteral("e-gif-cut")));
    if (QImageReader::supportedImageFormats().contains("gif")) {
        QByteArray paddedGif = validGif;
        paddedGif.append(QByteArray("\x00\x00", 2));
        CHECK(cache.put(QStringLiteral("pc1"), QStringLiteral("gif-ok"), QStringLiteral("cover"),
                        paddedGif, QStringLiteral("e-gif-ok")));
    }

    // 5. Truncated ICO (directory claims full PNG payload, buffer cut short) is rejected.
    QByteArray icoWithPng;
    icoWithPng.append(QByteArray("\x00\x00\x01\x00\x01\x00", 6)); // ICONDIR: type=1, count=1
    icoWithPng.append(QByteArray("\x20\x20\x00\x00\x01\x00\x20\x00", 8)); // 32x32, 32bpp
    const auto pngSz = static_cast<std::uint32_t>(fullPng.size());
    const std::uint32_t pngOff = 22U;
    for (int s = 0; s < 32; s += 8) { icoWithPng.append(static_cast<char>((pngSz >> s) & 0xFFU)); }
    for (int s = 0; s < 32; s += 8) { icoWithPng.append(static_cast<char>((pngOff >> s) & 0xFFU)); }
    icoWithPng.append(fullPng);
    const QByteArray truncatedIco = icoWithPng.left(icoWithPng.size() - 10);
    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("ico-cut"), QStringLiteral("cover"),
                          truncatedIco, QStringLiteral("e-ico-cut")));

    // 6. WebP with 32-bit-overflowing RIFF length (0xFFFFFFFC) is rejected without wraparound.
    const unsigned char kBadWebpRaw[] = {'R', 'I', 'F', 'F', 0xFC, 0xFF, 0xFF, 0xFF,
                                         'W', 'E', 'B', 'P', 'V',  'P',  '8',  ' '};
    const QByteArray badWebp(reinterpret_cast<const char*>(kBadWebpRaw),
                             static_cast<qsizetype>(sizeof(kBadWebpRaw)));
    CHECK_FALSE(cache.put(QStringLiteral("pc1"), QStringLiteral("webp-wrap"),
                          QStringLiteral("cover"), badWebp, QStringLiteral("e-webp")));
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
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 2U);
    CHECK((*parsed)[0].title == "Cyberpunk 2077");
    CHECK((*parsed)[0].id == "101");
    CHECK((*parsed)[0].hdrSupported);
    CHECK((*parsed)[1].title == "Desktop");
    CHECK_FALSE((*parsed)[1].hdrSupported);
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

    // Fallback monogram (canonical cross-fleet dish::library::fallbackMonogram)
    CHECK(dish::library::fallbackMonogram(QStringLiteral("Elden Ring")) == QStringLiteral("ER"));
    CHECK(dish::library::fallbackMonogram(QStringLiteral("Hades")) == QStringLiteral("HA"));
    CHECK(dish::library::fallbackMonogram(QStringLiteral("   ")) == QStringLiteral("?"));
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

TEST_CASE("P0-6 saveLiveSettingsForPc does not leak active Per-Game overrides into Tier 2 PC "
          "override",
          "[d103][stream-settings][regression]") {
    using namespace dish::screen;
    using dish::composer::AudioVideoSettingsController;
    using dish::source::StreamQuickSettingsStore;

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString iniPath = tmp.filePath(QStringLiteral("cascade.conf"));
    StreamQuickSettingsStore store(std::make_unique<QSettings>(iniPath, QSettings::IniFormat));

    // Tier 1 Global: HEVC, 120 Hz
    StreamQuickSettings global{};
    global.codec = CodecPreference::Hevc;
    global.maxFps = 120;
    store.update(global);

    // Tier 2 PC: VirtualDisplay
    StreamSettingsOverride pcOv{};
    pcOv.displayStrategy = DisplayStrategyPreference::VirtualDisplay;
    store.setPcOverride(QStringLiteral("mid:pc-1"), pcOv);

    // Tier 3 Game (running game): 720p + HDR Off + 60 Hz (must NOT leak to PC!)
    StreamSettingsOverride gameOv{};
    gameOv.resolution = ResolutionPreset::R720p;
    gameOv.hdr = HdrPreference::Off;
    gameOv.maxFps = 60;
    store.setGameOverride(QStringLiteral("mid:pc-1"), QStringLiteral("steam:cyberpunk"), gameOv);

    AudioVideoSettingsController settings(nullptr, &store, nullptr);

    // Tier 4 Live override: user changes ONLY bitrate to 80 Mbps and pacing to LowestLatency
    StreamSettingsOverride livePatch{};
    livePatch.maxBitrateKbps = 80000;
    livePatch.pacing = FramePacingMode::LowestLatency;
    settings.applyLiveStreamSettings(livePatch, QStringLiteral("mid:pc-1"),
                                     QStringLiteral("steam:cyberpunk"));

    REQUIRE(settings.saveLiveSettingsForPc(QStringLiteral("mid:pc-1")));

    // Verify saved Tier 2 PC override contains existing PC override + Live changes ONLY,
    // and ZERO leaked Per-Game overrides (resolution/hdr/maxFps)!
    const auto savedPc = store.pcOverride(QStringLiteral("mid:pc-1"));
    REQUIRE(savedPc.has_value());
    CHECK(savedPc->displayStrategy == DisplayStrategyPreference::VirtualDisplay);
    CHECK(savedPc->maxBitrateKbps == 80000);
    CHECK(savedPc->pacing == FramePacingMode::LowestLatency);
    CHECK_FALSE(savedPc->hasResolutionOverride());
    CHECK_FALSE(savedPc->hdr.has_value());
    CHECK_FALSE(savedPc->maxFps.has_value());

    // Per-Game override remains intact for that game, while another game on the same PC
    // inherits Global + PC cleanly without the leaked game settings.
    const auto otherGame = settings.resolvedStreamSettingsFor(QStringLiteral("mid:pc-1"),
                                                              QStringLiteral("steam:hades"));
    CHECK(otherGame.effective.resolution == ResolutionPreset::Auto);
    CHECK(otherGame.effective.hdr == HdrPreference::Auto);
    CHECK(otherGame.effective.maxFps == 120);
    CHECK(otherGame.effective.maxBitrateKbps == 80000);
    CHECK(otherGame.effective.pacing == FramePacingMode::LowestLatency);
}

TEST_CASE("P0-1/P0-5 POST /api/screen wire contract: top-level sessionMode auto, no sessionMode "
          "inside quickSettings, honest 4:2:0/PyroWave/liveCodecSwitch",
          "[d103][wire][regression]") {
    using namespace dish::screen;
    using dish::composer::AudioVideoSettingsController;

    DisplayProbeSnapshot display{};
    display.width = 2560;
    display.height = 1440;
    display.refreshHz = 144;
    display.hdr10 = false;
    display.chroma444Supported = false;

    StreamQuickSettings qs{};
    qs.codec = CodecPreference::PyroWave;  // Unimplemented on dish-linux -> must coerce to "auto"
    qs.chroma = ChromaSubsampling::Yuv444; // Client 4:2:0 only -> must coerce to "420"
    qs.sessionMode = SessionModePreference::Auto;
    qs.maxBitrateKbps = 50000;

    const auto resolved = resolveStreamSettings(display, qs);
    const dish::models::ScreenWriteRequest req =
        AudioVideoSettingsController::buildLiveQuickSettingsWrite(resolved, false);
    const QJsonObject body = req.toJson();

    // Top-level sessionMode MUST be emitted explicitly even when "auto".
    REQUIRE(body.contains(QStringLiteral("sessionMode")));
    CHECK(body.value(QStringLiteral("sessionMode")).toString() == QStringLiteral("auto"));

    // Non-contract sessionMode MUST NOT appear inside quickSettings.
    REQUIRE(body.value(QStringLiteral("quickSettings")).isObject());
    const QJsonObject qsObj = body.value(QStringLiteral("quickSettings")).toObject();
    CHECK_FALSE(qsObj.contains(QStringLiteral("sessionMode")));
    CHECK(qsObj.value(QStringLiteral("codec")).toString() == QStringLiteral("auto"));
    CHECK(qsObj.value(QStringLiteral("chroma")).toString() == QStringLiteral("420"));

    // ViewerOfferDto emits explicit liveCodecSwitch boolean (false on dish-linux).
    dish::models::ViewerOfferDto offer;
    offer.port = 51000;
    offer.salt = QStringLiteral("00112233445566778899aabbccddeeff");
    offer.liveCodecSwitch = false;
    const QJsonObject offerObj = offer.toJson();
    REQUIRE(offerObj.contains(QStringLiteral("liveCodecSwitch")));
    CHECK_FALSE(offerObj.value(QStringLiteral("liveCodecSwitch")).toBool());

    // Honest 4:2:0 capability from ScreenVideoDecoder mapping (fixed input, never vacuous).
    dish::source::screen::OpenedVideoDecoders fullHw;
    fullHw.av1 = {{dish::source::screen::DecoderBackend::Vaapi}, true};
    fullHw.hevc = {{dish::source::screen::DecoderBackend::Vaapi}, true};
    fullHw.h264 = {{dish::source::screen::DecoderBackend::Vaapi}, false};
    const auto videoCaps = dish::source::screen::videoCapabilitiesFromOpened(fullHw);
    REQUIRE(videoCaps.codecs.size() == 3U);
    for (const auto& c : videoCaps.codecs) { CHECK_FALSE(c.chroma444); }
}

TEST_CASE("P0-3/P0-4 WaylandVideoHints SDR panel classification, fallback guard, and "
          "set_mastering_luminance feature gate",
          "[d103][wayland][hdr][regression]") {
    using namespace dish::source::screen;

    // 1. Bright 400-500 nit SDR sRGB panel with maxLum == refLum (zero headroom) MUST NOT be HDR10.
    {
        OutputColorDescriptor brightSdr{};
        brightSdr.hasTfNamed = true;
        brightSdr.tfNamed = 9U; // srgb
        brightSdr.maxLum = 450U;
        brightSdr.refLum = 450U;
        brightSdr.targetMaxLum = 450U;
        const auto v = classifyWaylandOutputColor(brightSdr);
        CHECK_FALSE(v.hdr10);
        CHECK(v.maxLuminanceNits == 0);
    }

    // 2. 350 nit gamma22 SDR panel with refLum == 0 (no headroom info) MUST NOT be HDR10.
    {
        OutputColorDescriptor sdrNoRef{};
        sdrNoRef.hasTfNamed = true;
        sdrNoRef.tfNamed = 2U; // gamma22
        sdrNoRef.maxLum = 350U;
        sdrNoRef.refLum = 0U;
        const auto v = classifyWaylandOutputColor(sdrNoRef);
        CHECK_FALSE(v.hdr10);
    }

    // 3. Explicit ST 2084 PQ transfer function -> HDR10.
    {
        OutputColorDescriptor pqPanel{};
        pqPanel.hasTfNamed = true;
        pqPanel.tfNamed = 11U; // st2084_pq
        pqPanel.maxLum = 1000U;
        pqPanel.refLum = 203U;
        const auto v = classifyWaylandOutputColor(pqPanel);
        CHECK(v.hdr10);
        CHECK(v.maxLuminanceNits == 1000);
    }

    // 4. Explicit HLG and ext_linear (scRGB) -> HDR10.
    {
        OutputColorDescriptor hlgPanel{};
        hlgPanel.hasTfNamed = true;
        hlgPanel.tfNamed = 13U; // hlg
        CHECK(classifyWaylandOutputColor(hlgPanel).hdr10);

        OutputColorDescriptor scRgbPanel{};
        scRgbPanel.hasTfNamed = true;
        scRgbPanel.tfNamed = 5U; // ext_linear
        CHECK(classifyWaylandOutputColor(scRgbPanel).hdr10);
    }

    // 5. True luminance headroom (maxLum > refLum && refLum > 0) -> HDR10.
    {
        OutputColorDescriptor headroomPanel{};
        headroomPanel.hasTfNamed = true;
        headroomPanel.tfNamed = 2U; // gamma22 with HDR headroom
        headroomPanel.maxLum = 800U;
        headroomPanel.refLum = 203U;
        const auto v = classifyWaylandOutputColor(headroomPanel);
        CHECK(v.hdr10);
        CHECK(v.maxLuminanceNits == 800);
    }

    // 6. Fallback #3: mere compositor global presence (KDE/GNOME/Hyprland/Gamescope) MUST NOT
    //    imply HDR10 without per-output verification or explicit env opt-in.
    {
        WaylandSurfaceCaps globalOnly{};
        globalOnly.isWayland = true;
        globalOnly.colorManagementSupported = true;
        globalOnly.frogColorManagementSupported = true;
        const auto noEnv = resolveFallbackDisplayHdr10(globalOnly, false);
        CHECK_FALSE(noEnv.hdr10);
        CHECK(noEnv.maxLuminanceNits == 0);

        const auto withEnv = resolveFallbackDisplayHdr10(globalOnly, true);
        CHECK(withEnv.hdr10);
        CHECK(withEnv.maxLuminanceNits == 1000);
    }

    // 7. Opcode 7 (set_mastering_luminance) strictly requires feature 5
    //    (set_mastering_display_primaries) and max > min luminance.
    {
        Hdr10MasteringMeta meta{};
        meta.maxLuminanceNits = 1000U;
        meta.minLuminanceTenThousandths = 50U;
        CHECK_FALSE(canSendMasteringLuminance(/*supportsMasteringDisplayPrimaries=*/false, meta));
        CHECK(canSendMasteringLuminance(/*supportsMasteringDisplayPrimaries=*/true, meta));

        Hdr10MasteringMeta invalidMeta{};
        invalidMeta.maxLuminanceNits = 1U;
        invalidMeta.minLuminanceTenThousandths = 10000U; // 1.0 nits == max
        CHECK_FALSE(canSendMasteringLuminance(true, invalidMeta));
    }
}

TEST_CASE("P0-5 HostScreenCapabilitiesDto parses all D-103 /api/server/capabilities fields",
          "[d103][models][capabilities][regression]") {
    using namespace dish::models;

    QJsonObject encAv1;
    encAv1.insert(QStringLiteral("codec"), QStringLiteral("av1"));
    encAv1.insert(QStringLiteral("maxWidth"), 3840);
    encAv1.insert(QStringLiteral("maxHeight"), 2160);
    encAv1.insert(QStringLiteral("hdr10"), true);
    encAv1.insert(QStringLiteral("chroma444"), false);

    QJsonObject encHevc;
    encHevc.insert(QStringLiteral("codec"), QStringLiteral("hevc"));
    encHevc.insert(QStringLiteral("maxWidth"), 3840);
    encHevc.insert(QStringLiteral("maxHeight"), 2160);
    encHevc.insert(QStringLiteral("hdr10"), true);
    encHevc.insert(QStringLiteral("chroma444"), true);

    QJsonObject screenObj;
    screenObj.insert(QStringLiteral("supported"), true);
    screenObj.insert(QStringLiteral("available"), true);
    screenObj.insert(QStringLiteral("hdr10Supported"), true);
    screenObj.insert(
        QStringLiteral("codecs"),
        QJsonArray{QStringLiteral("av1"), QStringLiteral("hevc"), QStringLiteral("h264")});
    screenObj.insert(QStringLiteral("encoders"), QJsonArray{encAv1, encHevc});
    screenObj.insert(QStringLiteral("chroma444"), true);
    screenObj.insert(QStringLiteral("pyrowave"), false);
    screenObj.insert(QStringLiteral("virtualDisplayMaxWidth"), 3840);
    screenObj.insert(QStringLiteral("virtualDisplayMaxHeight"), 2160);
    screenObj.insert(QStringLiteral("virtualDisplayMaxRefreshHz"), 240);
    screenObj.insert(QStringLiteral("physicalMaxRefreshHz"), 165);
    screenObj.insert(QStringLiteral("liveReconfigureSupported"), true);
    screenObj.insert(QStringLiteral("pacingModes"),
                     QJsonArray{QStringLiteral("lowest_latency"), QStringLiteral("balanced"),
                                QStringLiteral("smooth")});

    QJsonObject hostObj;
    hostObj.insert(QStringLiteral("screen"), screenObj);
    QJsonObject rootObj;
    rootObj.insert(QStringLiteral("protocolVersion"), 7);
    rootObj.insert(QStringLiteral("host"), hostObj);

    const CapabilitiesDto caps = CapabilitiesDto::fromJson(rootObj);
    REQUIRE(caps.hasHostScreen);
    const auto& s = caps.hostScreenDetail;
    CHECK(s.hasD103Metadata);
    CHECK(s.codecs ==
          QStringList{QStringLiteral("av1"), QStringLiteral("hevc"), QStringLiteral("h264")});
    REQUIRE(s.encoders.size() == 2);
    CHECK(s.encoders[0].codec == QStringLiteral("av1"));
    CHECK(s.encoders[0].maxWidth == 3840);
    CHECK(s.encoders[0].hdr10);
    CHECK_FALSE(s.encoders[0].chroma444);
    CHECK(s.encoders[1].codec == QStringLiteral("hevc"));
    CHECK(s.encoders[1].chroma444);
    CHECK(s.chroma444);
    CHECK_FALSE(s.pyrowave);
    CHECK(s.virtualDisplayMaxWidth == 3840);
    CHECK(s.virtualDisplayMaxHeight == 2160);
    CHECK(s.virtualDisplayMaxRefreshHz == 240);
    CHECK(s.physicalMaxRefreshHz == 165);
    CHECK(s.liveReconfigureSupported);
    CHECK(s.pacingModes == QStringList{QStringLiteral("lowest_latency"), QStringLiteral("balanced"),
                                       QStringLiteral("smooth")});
}

TEST_CASE("P1-4 AppSettings migrateLegacyFiles gives Dish/Dish precedence over TinkerNorth/Dish "
          "and tightens .migrated permissions to 0600",
          "[d103][settings][migration][regression]") {
    using namespace dish::repository;

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString targetPath = tmp.filePath(QStringLiteral("dish.conf"));
    const QString tinkerPath = tmp.filePath(QStringLiteral("TinkerNorth_Dish.conf"));
    const QString dishPath = tmp.filePath(QStringLiteral("Dish_Dish.conf"));

    // Lower-trust TinkerNorth/Dish has an older value for a shared key + one unique key.
    {
        QSettings tn(tinkerPath, QSettings::IniFormat);
        tn.setValue(QStringLiteral("shared/key"), QStringLiteral("from-tinkernorth"));
        tn.setValue(QStringLiteral("only/tinkernorth"), QStringLiteral("kept"));
        tn.sync();
    }
    // Higher-trust Dish/Dish has the authoritative value for the shared key.
    {
        QSettings dh(dishPath, QSettings::IniFormat);
        dh.setValue(QStringLiteral("shared/key"), QStringLiteral("from-dish"));
        dh.setValue(QStringLiteral("only/dish"), QStringLiteral("authoritative"));
        dh.sync();
    }

    QSettings target(targetPath, QSettings::IniFormat);
    target.setValue(QStringLiteral("already/set"), QStringLiteral("keep-me"));
    target.sync();

    // Ordered least- to most-trusted (same as kLegacy): TinkerNorth first, Dish second.
    migrateLegacyFiles(target, QStringList{tinkerPath, dishPath});

    CHECK(target.value(QStringLiteral("shared/key")).toString() == QStringLiteral("from-dish"));
    CHECK(target.value(QStringLiteral("only/dish")).toString() == QStringLiteral("authoritative"));
    CHECK(target.value(QStringLiteral("only/tinkernorth")).toString() == QStringLiteral("kept"));
    CHECK(target.value(QStringLiteral("already/set")).toString() == QStringLiteral("keep-me"));

    // Both backups exist with 0600 permissions (no group/other bits).
    for (const QString& orig : {tinkerPath, dishPath}) {
        CHECK_FALSE(QFile::exists(orig));
        const QString backup = orig + QStringLiteral(".migrated");
        REQUIRE(QFile::exists(backup));
        const QFileDevice::Permissions perms = QFileInfo(backup).permissions();
        CHECK((perms & QFileDevice::ReadOwner) != 0);
        CHECK((perms & QFileDevice::WriteOwner) != 0);
        CHECK((perms &
               (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther)) == 0);
    }
}

TEST_CASE("P1-3 AppArtCache::purgeConnection removes on-disk art even after RAM eviction",
          "[d104][artcache][regression]") {
    using namespace dish::source::screen;

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString cacheDir = tmp.filePath(QStringLiteral("art"));
    const QByteArray png = makeValidPngBytes(32, 48, Qt::cyan);

    // Populate art for two PCs in first cache instance, then destroy it (simulating restart /
    // complete RAM eviction).
    {
        AppArtCache writer(cacheDir);
        REQUIRE(writer.put(QStringLiteral("mid:pc-forget"), QStringLiteral("steam:100"),
                           QStringLiteral("cover"), png, QStringLiteral("etag-100")));
        REQUIRE(writer.put(QStringLiteral("mid:pc-forget"), QStringLiteral("steam:100"),
                           QStringLiteral("hero"), png, QStringLiteral("etag-100h")));
        REQUIRE(writer.put(QStringLiteral("mid:pc-keep"), QStringLiteral("steam:200"),
                           QStringLiteral("cover"), png, QStringLiteral("etag-200")));
    }

    // Fresh instance has EMPTY RAM entries_, yet purgeConnection MUST purge disk art cleanly.
    {
        AppArtCache fresh(cacheDir);
        REQUIRE(fresh.hasCachedArt(QStringLiteral("mid:pc-forget"), QStringLiteral("steam:100"),
                                   QStringLiteral("cover")));
        REQUIRE(fresh.hasCachedArt(QStringLiteral("mid:pc-keep"), QStringLiteral("steam:200"),
                                   QStringLiteral("cover")));

        fresh.purgeConnection(QStringLiteral("mid:pc-forget"));

        CHECK_FALSE(fresh.hasCachedArt(QStringLiteral("mid:pc-forget"), QStringLiteral("steam:100"),
                                       QStringLiteral("cover")));
        CHECK_FALSE(fresh.hasCachedArt(QStringLiteral("mid:pc-forget"), QStringLiteral("steam:100"),
                                       QStringLiteral("hero")));
        CHECK(fresh
                  .etagFor(QStringLiteral("mid:pc-forget"), QStringLiteral("steam:100"),
                           QStringLiteral("cover"))
                  .isEmpty());
        CHECK(fresh.hasCachedArt(QStringLiteral("mid:pc-keep"), QStringLiteral("steam:200"),
                                 QStringLiteral("cover")));
    }
}

TEST_CASE("P0-7 HttpExchange enforces pre-buffer maxResponseBytes cap on Content-Length and "
          "unbounded streams",
          "[http][exchange][d104][regression]") {
    using dish::http::exchangeHttp;
    using dish::http::HttpRequest;
    using dish::http::HttpResult;
    using dish::test::spinFor;

    // 1. Declared Content-Length exceeding maxResponseBytes aborts immediately without reading
    // body.
    {
        QTcpServer server;
        REQUIRE(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
            if (QTcpSocket* client = server.nextPendingConnection()) {
                QObject::connect(client, &QTcpSocket::readyRead, client, [client] {
                    (void)client->readAll();
                    // Advertises 10 MiB body but only sends headers; client must abort immediately.
                    client->write("HTTP/1.1 200 OK\r\nContent-Length: 10485760\r\n\r\n");
                    client->flush();
                });
            }
        });

        QObject owner;
        bool done = false;
        HttpResult got;
        HttpRequest req;
        req.url = QUrl(QStringLiteral("http://127.0.0.1:%1/art").arg(server.serverPort()));
        req.method = QByteArrayLiteral("GET");
        req.timeoutMs = 5000;
        req.maxResponseBytes = 4096U;
        exchangeHttp(&owner, std::move(req), {}, [&](const HttpResult& r) {
            got = r;
            done = true;
        });

        REQUIRE(spinFor([&done] { return done; }));
        CHECK(got.response.status == 0);
        CHECK(got.failure == dish::reducer::TransportFailure::Aborted);
        CHECK(got.response.body.empty());
    }

    // 2. Unbounded stream (no Content-Length) exceeding maxResponseBytes aborts cleanly.
    {
        QTcpServer server;
        REQUIRE(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
            if (QTcpSocket* client = server.nextPendingConnection()) {
                QObject::connect(client, &QTcpSocket::readyRead, client, [client] {
                    (void)client->readAll();
                    client->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n\r\n");
                    client->write(QByteArray(16384, 'A'));
                    client->flush();
                    client->disconnectFromHost();
                });
            }
        });

        QObject owner;
        bool done = false;
        HttpResult got;
        HttpRequest req;
        req.url = QUrl(QStringLiteral("http://127.0.0.1:%1/art-stream").arg(server.serverPort()));
        req.method = QByteArrayLiteral("GET");
        req.timeoutMs = 5000;
        req.maxResponseBytes = 4096U;
        exchangeHttp(&owner, std::move(req), {}, [&](const HttpResult& r) {
            got = r;
            done = true;
        });

        REQUIRE(spinFor([&done] { return done; }));
        CHECK(got.response.status == 0);
        CHECK(got.failure == dish::reducer::TransportFailure::Aborted);
        CHECK(got.response.body.empty());
    }

    // 3. Normal response within maxResponseBytes succeeds intact.
    {
        QTcpServer server;
        REQUIRE(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
            if (QTcpSocket* client = server.nextPendingConnection()) {
                QObject::connect(client, &QTcpSocket::readyRead, client, [client] {
                    (void)client->readAll();
                    client->write("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello");
                    client->flush();
                    client->disconnectFromHost();
                });
            }
        });

        QObject owner;
        bool done = false;
        HttpResult got;
        HttpRequest req;
        req.url = QUrl(QStringLiteral("http://127.0.0.1:%1/small").arg(server.serverPort()));
        req.method = QByteArrayLiteral("GET");
        req.timeoutMs = 5000;
        req.maxResponseBytes = 4096U;
        exchangeHttp(&owner, std::move(req), {}, [&](const HttpResult& r) {
            got = r;
            done = true;
        });

        REQUIRE(spinFor([&done] { return done; }));
        CHECK(got.response.status == 200);
        CHECK(got.failure == dish::reducer::TransportFailure::None);
        CHECK(got.response.body == "hello");
    }
}

TEST_CASE("D-103 computeStreamOptionSupport intersects client and host capabilities cleanly",
          "[d103][stream-settings][capabilities]") {
    using namespace dish::screen;

    DisplayProbeSnapshot display{};
    display.av1Supported = true;
    display.hevcSupported = true;
    display.chroma444Supported = false;

    HostStreamCapabilitySummary host{};
    host.known = true;
    host.hdr10Supported = false;
    host.chroma444 = true;
    host.pyrowave = true;
    host.virtualDisplayMaxWidth = 2560;
    host.virtualDisplayMaxHeight = 1440;
    host.virtualDisplayMaxRefreshHz = 120;
    host.physicalMaxRefreshHz = 165;
    host.maxEncoderWidth = 3840;
    host.maxEncoderHeight = 2160;
    host.hasCodecList = true;
    host.codecAv1 = false;
    host.codecHevc = true;
    host.codecH264 = true;
    host.hasPacingList = true;
    host.pacingLowestLatency = true;
    host.pacingBalanced = true;
    host.pacingSmooth = false;

    const auto autoSup =
        computeStreamOptionSupport(display, host, DisplayStrategyPreference::Auto, false);
    CHECK(autoSup.resolution1440p);
    CHECK_FALSE(autoSup.resolution4k);
    CHECK(autoSup.refreshAllowed(165));
    CHECK_FALSE(autoSup.refreshAllowed(240));
    CHECK_FALSE(autoSup.hdrOn);
    CHECK(autoSup.pacingLowestLatency);
    CHECK(autoSup.pacingBalanced);
    CHECK_FALSE(autoSup.pacingSmooth);
    CHECK_FALSE(autoSup.codecAv1);
    CHECK(autoSup.codecHevc);
    CHECK(autoSup.codecH264);
    CHECK_FALSE(autoSup.codecPyrowave);
    CHECK_FALSE(autoSup.chroma444);

    // Physical monitor strategy relaxes the virtual display resolution cap to encoder max (4K)
    // and honors physicalMaxRefreshHz (165 Hz).
    const auto physSup = computeStreamOptionSupport(
        display, host, DisplayStrategyPreference::PhysicalMonitor, false);
    CHECK(physSup.resolution4k);
    CHECK(physSup.refreshAllowed(165));
    CHECK_FALSE(physSup.refreshAllowed(240));

    // Virtual display strategy caps refresh at virtualDisplayMaxRefreshHz (120 Hz).
    const auto virtSup =
        computeStreamOptionSupport(display, host, DisplayStrategyPreference::VirtualDisplay, false);
    CHECK(virtSup.refreshAllowed(120));
    CHECK_FALSE(virtSup.refreshAllowed(144));

    // Unknown host leaves host-scoped caps open while preserving honest local decoder limits.
    const auto unknownHost = computeStreamOptionSupport(display, HostStreamCapabilitySummary{},
                                                        DisplayStrategyPreference::Auto, false);
    CHECK(unknownHost.resolution4k);
    CHECK(unknownHost.refreshAllowed(240));
    CHECK(unknownHost.hdrOn);
    CHECK(unknownHost.codecAv1);
    CHECK_FALSE(unknownHost.codecPyrowave);
    CHECK_FALSE(unknownHost.chroma444);
}

TEST_CASE("Audio stream soundStrategy cascade, FastPath1 classification, store round-trip, "
          "Satellite Auto bitrate estimate, and ScreenAudioOutput recovery policy",
          "[d103][audio][bitrate]") {
    using namespace dish::screen;
    using Policy = dish::source::screen::ScreenAudioOutput::EndpointLossPolicy;

    DisplayProbeSnapshot display{};
    display.width = 2560;
    display.height = 1440;
    display.refreshHz = 120;
    display.av1Supported = false;
    display.hevcSupported = true;

    const auto base = resolveStreamSettings(display, StreamQuickSettings{});
    CHECK(base.effective.soundStrategy == SoundStrategyPreference::Auto);
    CHECK(base.resolvedSatelliteAutoBitrate.floorMbps == 2);
    CHECK(base.resolvedSatelliteAutoBitrate.startMbps > 2);
    CHECK(base.resolvedSatelliteAutoBitrate.ceilingMbps <= 150);
    CHECK(base.resolvedSatelliteAutoBitrate.ceilingMbps >=
          base.resolvedSatelliteAutoBitrate.startMbps);

    StreamSettingsOverride liveSound;
    liveSound.soundStrategy = SoundStrategyPreference::LoopbackShared;
    const auto next = resolveStreamSettings(display, StreamQuickSettings{}, std::nullopt,
                                            std::nullopt, liveSound);
    CHECK(next.effective.soundStrategy == SoundStrategyPreference::LoopbackShared);
    CHECK(next.source.soundStrategy == StreamSettingsTier::LiveSession);
    CHECK(classifyLiveReconfigurePath(base.effective, next.effective, false) ==
          LiveReconfigurePath::FastPath1);

    // QuickSettings JSON serialization includes soundStrategy.
    const auto req = dish::composer::AudioVideoSettingsController::buildLiveQuickSettingsWrite(
        next, /*clientChroma444Supported=*/false);
    REQUIRE(req.quickSettings.has_value());
    CHECK(req.quickSettings->value(QStringLiteral("soundStrategy")).toString() ==
          QLatin1String("loopback_shared"));

    // Store persistence round-trip.
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    auto settings = std::make_unique<QSettings>(tmp.filePath(QStringLiteral("sound.ini")),
                                                QSettings::IniFormat);
    dish::source::StreamQuickSettingsStore store(std::move(settings));
    store.setPcOverride(QStringLiteral("pc-1"), liveSound);
    const auto loaded = store.pcOverride(QStringLiteral("pc-1"));
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->soundStrategy.has_value());
    CHECK(*loaded->soundStrategy == SoundStrategyPreference::LoopbackShared);

    // ScreenAudioOutput endpoint recovery policy (6-step 3.5 s transient backoff).
    CHECK(dish::source::screen::ScreenAudioOutput::shouldAttemptReopen(Policy::RecoverOrStop, 0));
    CHECK(dish::source::screen::ScreenAudioOutput::shouldAttemptReopen(Policy::RecoverOrStop, 5));
    CHECK_FALSE(
        dish::source::screen::ScreenAudioOutput::shouldAttemptReopen(Policy::RecoverOrStop, 6));
    CHECK(dish::source::screen::ScreenAudioOutput::shouldAttemptReopen(Policy::AlwaysRecover, 5));
    CHECK_FALSE(
        dish::source::screen::ScreenAudioOutput::shouldAttemptReopen(Policy::StopImmediately, 0));
}
