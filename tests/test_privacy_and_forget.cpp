// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// X-18 guards:
//   1. Every QSettings key persisted by src/ is documented in PRIVACY.md.
//   2. AppFavoritesRepository uses the consolidated dish.conf (never legacy TinkerNorth/Dish)
//      and removes/migrates favorites cleanly.
//   3. Forgetting a Satellite or Moonlight PC removes ALL per-PC settings, favorites, stream
//      overrides, cached app libraries, and cached artwork while leaving sibling PCs untouched.

#include "IsolatedModel.h"
#include "QSettingsFixture.h"
#include "composer/MultiStreamController.h"
#include "repository/AppFavoritesRepository.h"
#include "repository/AppSettings.h"
#include "repository/MoonlightHostRepository.h"
#include "repository/OfflineAppLibraryRepository.h"
#include "source/screen/AppArtCache.h"

#include <catch2/catch_test_macros.hpp>

#include <QBuffer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QString>

namespace {

QByteArray makeValidPngBytes() {
    QImage img(8, 8, QImage::Format_ARGB32);
    img.fill(Qt::red);
    QByteArray out;
    QBuffer buf(&out);
    REQUIRE(buf.open(QIODevice::WriteOnly));
    REQUIRE(img.save(&buf, "PNG"));
    return out;
}

QString readTextFile(const QString& path) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly | QIODevice::Text));
    return QString::fromUtf8(f.readAll());
}

} // namespace

TEST_CASE("X-18 every persisted QSettings key in src/ is documented in PRIVACY.md",
          "[privacy][x18]") {
    const QString repoRoot = QString::fromUtf8(DISH_REPO_ROOT);
    const QString privacy = readTextFile(repoRoot + QStringLiteral("/PRIVACY.md"));

    // Extract every string-literal settings key constant declared across src/repository/,
    // src/source/store/, and src/app/FeatureSettings.cpp, plus dynamic group prefixes.
    QSet<QString> persistedKeys;
    persistedKeys.insert(QStringLiteral("controller_type_memory"));
    persistedKeys.insert(QStringLiteral("libraryFavorites/<id>"));
    persistedKeys.insert(QStringLiteral("mic_preferences"));
    persistedKeys.insert(QStringLiteral("speaker_preferences"));

    const QRegularExpression keyConstRe(QStringLiteral(
        R"re(constexpr\s+const\s+char\*\s+k[A-Za-z0-9_]*(?:Key|Prefix|Mode|TimeoutMinutes|Display|Lid|RunInBackground|NoticeShown|StartAtLogin|ChecksEnabled|LastCheckMs|LastCheckResult|Etag|EtagVersion|CollectionEnabled|WelcomeCompleted|DashboardHintDismissed|ThemeMode|RailCollapsed|UiScale|DeviceName|WindowWidth|WindowHeight|WindowMaximized|PlayWindowWidth|PlayWindowHeight|PlayTelemetryHudEnabled|PlayTelemetryHudMode|LayoutMode|ClipboardSync|SkippedVersion|UpdatesLastCheckUtcMs)\s*=\s*"([^"]+)")re"));

    const QStringList scanRoots = {
        repoRoot + QStringLiteral("/src/repository"),
        repoRoot + QStringLiteral("/src/source/store"),
        repoRoot + QStringLiteral("/src/app/FeatureSettings.cpp"),
    };

    const auto scanFile = [&](const QString& filePath) {
        const QString text = readTextFile(filePath);
        auto it = keyConstRe.globalMatch(text);
        while (it.hasNext()) {
            const auto match = it.next();
            const QString key = match.captured(1);
            // Skip tiny internal JSON field tags ("k", "v", "vk").
            if (key.size() <= 2) { continue; }
            persistedKeys.insert(key);
        }
    };

    for (const QString& root : scanRoots) {
        const QFileInfo fi(root);
        if (fi.isFile()) {
            scanFile(root);
            continue;
        }
        QDirIterator it(root, {QStringLiteral("*.h"), QStringLiteral("*.cpp")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) { scanFile(it.next()); }
    }

    // Sanity check: we actually discovered the real key corpus (>30 keys).
    REQUIRE(persistedKeys.size() >= 30);

    for (const QString& key : persistedKeys) {
        // Normalize trailing prefix separator (`satellite_shared_key:` -> matches
        // `satellite_shared_key:<id>` in PRIVACY.md).
        INFO("Undocumented QSettings key in PRIVACY.md: " << key.toStdString());
        CHECK(privacy.contains(key));
    }

    // Verify PRIVACY.md documents the consolidated dish.conf path and local cache directories.
    CHECK(privacy.contains(QStringLiteral("~/.config/com.tinkernorth.Dish/dish.conf")));
    CHECK(privacy.contains(QStringLiteral("~/.cache/com.tinkernorth.Dish/art/")));
    CHECK(privacy.contains(QStringLiteral("~/.cache/com.tinkernorth.Dish/library/")));
}

TEST_CASE("X-18 AppFavoritesRepository persists in dish.conf and removes/migrates cleanly",
          "[repository][privacy][x18]") {
    dish::repository::AppFavoritesRepository repo;
    const QString pcA = QStringLiteral("mid:fav-a");
    const QString pcB = QStringLiteral("mid:fav-b");

    repo.saveForPc(pcA, {QStringLiteral("app-1"), QStringLiteral("app-2")});
    CHECK(repo.loadForPc(pcA) == QSet<QString>({QStringLiteral("app-1"), QStringLiteral("app-2")}));

    // Must land in the consolidated dish.conf, never legacy TinkerNorth/Dish.conf.
    auto consolidated = dish::repository::makeSettings();
    CHECK(consolidated->contains(QStringLiteral("libraryFavorites/%1").arg(pcA)));
    const QString legacyPath = QSettings(QSettings::NativeFormat, QSettings::UserScope,
                                         QStringLiteral("TinkerNorth"), QStringLiteral("Dish"))
                                   .fileName();
    CHECK_FALSE(QFileInfo::exists(legacyPath));

    repo.migratePcId(pcA, pcB);
    CHECK(repo.loadForPc(pcA).isEmpty());
    CHECK(repo.loadForPc(pcB) == QSet<QString>({QStringLiteral("app-1"), QStringLiteral("app-2")}));

    repo.removeForPc(pcB);
    CHECK(repo.loadForPc(pcB).isEmpty());
    consolidated->sync();
    CHECK_FALSE(consolidated->contains(QStringLiteral("libraryFavorites/%1").arg(pcB)));
}

TEST_CASE("X-18 forgetting a Satellite or Moonlight PC purges every per-PC store and cache",
          "[appmodel][privacy][x18]") {
    auto model = dish::test::isolatedModel();
    const QByteArray png = makeValidPngBytes();

    const auto seedPerPcState = [&](const QString& pcId) {
        model->rememberControllerType(pcId, QStringLiteral("sdl:0"), 2);
        model->touchpadModeStore()->setMode(pcId.toStdString(), "mouse");
        model->appFavoritesRepository()->saveForPc(pcId, {QStringLiteral("steam:100")});
        dish::screen::StreamSettingsOverride pcOv;
        pcOv.maxFps = 60;
        model->quickSettingsStore()->setPcOverride(pcId, pcOv);
        dish::screen::StreamSettingsOverride gameOv;
        gameOv.maxBitrateKbps = 20'000;
        model->quickSettingsStore()->setGameOverride(pcId, QStringLiteral("steam:100"), gameOv);
        REQUIRE(model->multiStream() != nullptr);
        REQUIRE(model->multiStream()->artCache() != nullptr);
        REQUIRE(model->multiStream()->artCache()->put(pcId, QStringLiteral("steam:100"),
                                                      QStringLiteral("cover"), png));
        dish::repository::OfflineAppLibraryRepository offline;
        dish::models::ScreenAppDto app;
        app.id = QStringLiteral("steam:100");
        app.name = QStringLiteral("Portal");
        offline.save(pcId, {app});
        REQUIRE_FALSE(offline.load(pcId).isEmpty());
    };

    const auto assertPurged = [&](const QString& pcId) {
        CHECK_FALSE(model->hasRememberedTypeForConnection(pcId, QStringLiteral("sdl:0")));
        CHECK_FALSE(model->touchpadModeStore()->modeFor(pcId.toStdString()).has_value());
        CHECK(model->appFavoritesRepository()->loadForPc(pcId).isEmpty());
        CHECK_FALSE(model->quickSettingsStore()->hasPcOverride(pcId));
        CHECK_FALSE(
            model->quickSettingsStore()->hasGameOverride(pcId, QStringLiteral("steam:100")));
        CHECK_FALSE(model->multiStream()->artCache()->hasCachedArt(
            pcId, QStringLiteral("steam:100"), QStringLiteral("cover")));
        CHECK(dish::repository::OfflineAppLibraryRepository().load(pcId).isEmpty());
        auto s = dish::repository::makeSettings();
        s->beginGroup(QStringLiteral("controller_type_memory"));
        CHECK_FALSE(s->childGroups().contains(pcId));
        s->endGroup();
    };

    const auto assertKept = [&](const QString& pcId) {
        CHECK(model->hasRememberedTypeForConnection(pcId, QStringLiteral("sdl:0")));
        CHECK(model->touchpadModeStore()->modeFor(pcId.toStdString()) == std::string("mouse"));
        CHECK(
            model->appFavoritesRepository()->loadForPc(pcId).contains(QStringLiteral("steam:100")));
        CHECK(model->quickSettingsStore()->hasPcOverride(pcId));
        CHECK(model->quickSettingsStore()->hasGameOverride(pcId, QStringLiteral("steam:100")));
        CHECK(model->multiStream()->artCache()->hasCachedArt(pcId, QStringLiteral("steam:100"),
                                                             QStringLiteral("cover")));
        CHECK_FALSE(dish::repository::OfflineAppLibraryRepository().load(pcId).isEmpty());
    };

    SECTION("forgetting a Satellite wipes all per-PC state and leaves sibling intact") {
        const QString satForget = QStringLiteral("mid:sat-forget");
        const QString satKeep = QStringLiteral("mid:sat-keep");
        seedPerPcState(satForget);
        seedPerPcState(satKeep);

        model->forgetSatellite(satForget);

        assertPurged(satForget);
        assertKept(satKeep);
        model->forgetSatellite(satKeep);
    }

    SECTION("forgetting a Moonlight host wipes all per-PC state and leaves sibling intact") {
        const QString mlForget = QStringLiteral("ml-uuid-forget");
        const QString mlKeep = QStringLiteral("ml-uuid-keep");
        dish::repository::MoonlightBinding bForget;
        bForget.slotId = QStringLiteral("sdl:0");
        bForget.hostUuid = mlForget;
        bForget.padIdentity = QStringLiteral("guid:a");
        model->moonlight()->rememberBinding(bForget);
        dish::repository::MoonlightBinding bKeep;
        bKeep.slotId = QStringLiteral("sdl:1");
        bKeep.hostUuid = mlKeep;
        bKeep.padIdentity = QStringLiteral("guid:b");
        model->moonlight()->rememberBinding(bKeep);

        seedPerPcState(mlForget);
        seedPerPcState(mlKeep);

        model->forgetMoonlightHost(mlForget);

        assertPurged(mlForget);
        CHECK_FALSE(model->moonlight()->standingBinding(QStringLiteral("sdl:0")).has_value());
        assertKept(mlKeep);
        CHECK(model->moonlight()->standingBinding(QStringLiteral("sdl:1")).has_value());
        model->forgetMoonlightHost(mlKeep);
    }
}
