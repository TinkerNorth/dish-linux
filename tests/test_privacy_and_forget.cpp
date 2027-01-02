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
#include "Network/WifiConnectionManager.h"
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

QString stripCppComments(const QString& text) {
    QString out;
    out.reserve(text.size());
    bool inBlock = false;
    bool inString = false;
    bool inChar = false;
    const qsizetype n = text.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QChar ch = text[i];
        const QChar nxt = (i + 1 < n) ? text[i + 1] : QChar();
        if (inBlock) {
            if (ch == QLatin1Char('*') && nxt == QLatin1Char('/')) {
                out.append(QLatin1String("  "));
                inBlock = false;
                ++i;
            } else {
                out.append(ch == QLatin1Char('\n') ? QLatin1Char('\n') : QLatin1Char(' '));
            }
            continue;
        }
        if (inString) {
            out.append(ch);
            if (ch == QLatin1Char('\\') && i + 1 < n) {
                out.append(nxt);
                ++i;
            } else if (ch == QLatin1Char('"')) {
                inString = false;
            }
            continue;
        }
        if (inChar) {
            out.append(ch);
            if (ch == QLatin1Char('\\') && i + 1 < n) {
                out.append(nxt);
                ++i;
            } else if (ch == QLatin1Char('\'')) {
                inChar = false;
            }
            continue;
        }
        if (ch == QLatin1Char('/') && nxt == QLatin1Char('*')) {
            out.append(QLatin1String("  "));
            inBlock = true;
            ++i;
            continue;
        }
        if (ch == QLatin1Char('/') && nxt == QLatin1Char('/')) {
            while (i < n && text[i] != QLatin1Char('\n')) {
                out.append(QLatin1Char(' '));
                ++i;
            }
            if (i < n) { out.append(QLatin1Char('\n')); }
            continue;
        }
        if (ch == QLatin1Char('"')) {
            inString = true;
        } else if (ch == QLatin1Char('\'')) {
            const bool digitSep = i > 0 && i + 1 < n && text[i - 1].isLetterOrNumber() &&
                                  text[i + 1].isLetterOrNumber();
            if (!digitSep) { inChar = true; }
        }
        out.append(ch);
    }
    return out;
}

bool isDocumentedAsBacktickToken(const QString& key, const QSet<QString>& docTokens) {
    if (docTokens.contains(key)) { return true; }
    if (key.endsWith(QLatin1Char(':')) || key.endsWith(QLatin1Char('/'))) {
        for (const QString& tok : docTokens) {
            if (tok.startsWith(key) && tok.size() > key.size() &&
                tok[key.size()] == QLatin1Char('<')) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TEST_CASE("X-18 every persisted QSettings key in src/ is documented in PRIVACY.md",
          "[privacy][x18]") {
    const QString repoRoot = QString::fromUtf8(DISH_REPO_ROOT);
    const QString privacy = readTextFile(repoRoot + QStringLiteral("/PRIVACY.md"));

    // Extract backtick-quoted inline code tokens (`key` or `prefix:<id>`) — plain prose
    // substring mentions never satisfy documentation parity.
    QSet<QString> docTokens;
    const QRegularExpression backtickRe(QStringLiteral("`([^`\\n]+)`"));
    auto bit = backtickRe.globalMatch(privacy);
    while (bit.hasNext()) { docTokens.insert(bit.next().captured(1)); }

    // Scan ALL of src/ for string constants AND direct QSettings literals (excluding the two
    // read-only external kdeglobals readers).
    const QSet<QString> externalReaders = {
        QStringLiteral("src/source/system/DesktopPortalSettings.cpp"),
        QStringLiteral("src/UI/Theme.cpp"),
    };
    const QRegularExpression constRe(QStringLiteral(
        R"re(\b(?:(?:inline\s+|static\s+|constexpr\s+)+(?:const\s+)?(?:char\s*\*|char\s+const\s*\*|std::string_view|QStringView|QLatin1StringView|QLatin1String|QString)|(?:const\s+char\s*\*|char\s+const\s*\*))\s+([A-Za-z_]\w*)\s*(?:=\s*(?:QStringLiteral|QLatin1String(?:View)?|QStringView|std::string_view)?\s*\(?\s*|\{\s*|\(\s*)(?:u8|u|U|L)?"([^"\\]*(?:\\.[^"\\]*)*)")re"));
    const QRegularExpression charArrRe(QStringLiteral(
        R"re(\b(?:constexpr|const)\s+(?:const\s+)?char\s+([A-Za-z_]\w*)\s*\[\s*\d*\s*\]\s*=\s*"([^"\\]*(?:\\.[^"\\]*)*)")re"));
    const QRegularExpression qsettingsCallRe(QStringLiteral(
        R"re(\b(?:settings_?|s|store|owned|target)\s*(?:\.|->)\s*(?:setValue|value|remove|contains|beginGroup)\s*\(\s*([^,;\n)]+))re"));
    const QRegularExpression strLitRe(
        QStringLiteral(R"re((?:u8|u|U|L)?"([^"\\]*(?:\\.[^"\\]*)*)")re"));
    const QRegularExpression identRe(
        QStringLiteral(R"re(\b(?:[A-Za-z_]\w*::)*([A-Za-z_]\w*)\b)re"));
    const QRegularExpression placeholderRe(QStringLiteral("%[0-9]+.*$"));

    QHash<QString, QString> headerConsts;
    QHash<QString, QString> strippedFiles;
    QHash<QString, QHash<QString, QString>> fileConsts;
    const QString srcRoot = repoRoot + QStringLiteral("/src");
    QDirIterator it(srcRoot,
                    {QStringLiteral("*.h"), QStringLiteral("*.hpp"), QStringLiteral("*.cpp")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString fullPath = it.next();
        const QString rel = QDir(repoRoot).relativeFilePath(fullPath);
        const QString stripped = stripCppComments(readTextFile(fullPath));
        strippedFiles.insert(rel, stripped);
        QHash<QString, QString> local;
        for (const auto& re : {constRe, charArrRe}) {
            auto mit = re.globalMatch(stripped);
            while (mit.hasNext()) {
                const auto m = mit.next();
                local.insert(m.captured(1), m.captured(2));
                if (rel.endsWith(QStringLiteral(".h")) || rel.endsWith(QStringLiteral(".hpp"))) {
                    if (!headerConsts.contains(m.captured(1))) {
                        headerConsts.insert(m.captured(1), m.captured(2));
                    }
                }
            }
        }
        fileConsts.insert(rel, local);
    }

    QSet<QString> persistedKeys;
    const auto addKey = [&](const QString& raw) {
        QString cleaned = raw;
        cleaned.remove(placeholderRe);
        cleaned = cleaned.trimmed();
        if (!cleaned.isEmpty() && cleaned != QStringLiteral("/") &&
            cleaned != QStringLiteral(":")) {
            persistedKeys.insert(cleaned);
        }
    };

    // Include every constant in SettingsKeys.h and every QSettings call across all of src/.
    for (const QString& val : fileConsts.value(QStringLiteral("src/repository/SettingsKeys.h"))) {
        addKey(val);
    }
    for (auto fit = strippedFiles.cbegin(); fit != strippedFiles.cend(); ++fit) {
        const QString& rel = fit.key();
        const QString& code = fit.value();
        if (externalReaders.contains(rel)) { continue; }
        if (!code.contains(QStringLiteral("QSettings")) &&
            !code.contains(QStringLiteral("makeSettings"))) {
            continue;
        }
        QHash<QString, QString> local = fileConsts.value(rel);
        if (rel.endsWith(QStringLiteral(".cpp"))) {
            const QString hdr = rel.left(rel.size() - 4) + QStringLiteral(".h");
            const auto hConsts = fileConsts.value(hdr);
            for (auto hit = hConsts.cbegin(); hit != hConsts.cend(); ++hit) {
                if (!local.contains(hit.key())) { local.insert(hit.key(), hit.value()); }
            }
        }
        auto cit = qsettingsCallRe.globalMatch(code);
        while (cit.hasNext()) {
            const QString arg0 = cit.next().captured(1);
            auto lit = strLitRe.globalMatch(arg0);
            while (lit.hasNext()) { addKey(lit.next().captured(1)); }
            auto idit = identRe.globalMatch(arg0);
            while (idit.hasNext()) {
                const QString ident = idit.next().captured(1);
                if (local.contains(ident)) {
                    addKey(local.value(ident));
                } else if (headerConsts.contains(ident)) {
                    addKey(headerConsts.value(ident));
                }
            }
        }
    }

    // Sanity check: we discovered the real persisted key corpus (>40 keys across all of src/).
    REQUIRE(persistedKeys.size() >= 40);

    for (const QString& key : persistedKeys) {
        INFO("Undocumented QSettings key (must be backtick-quoted in PRIVACY.md): "
             << key.toStdString());
        CHECK(isDocumentedAsBacktickToken(key, docTokens));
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

TEST_CASE("X-18 onConnectionIdMigrated preserves unplugged pads controller_type_memory",
          "[appmodel][privacy][x18]") {
    auto model = dish::test::isolatedModel();
    const QString oldId = QStringLiteral("ip:192.0.2.55:9876");
    const QString newId = QStringLiteral("mid:migrated-host-1");
    const QString siblingId = QStringLiteral("mid:sibling-host-2");

    // Neither pad is currently plugged in or bound in hub_->bindings().
    model->rememberControllerType(oldId, QStringLiteral("sdl:unplugged-a"), 2);
    model->rememberControllerType(oldId, QStringLiteral("sdl:unplugged-b"), 3);
    // Existing pick on newId must NOT be clobbered by migration.
    model->rememberControllerType(newId, QStringLiteral("sdl:unplugged-b"), 4);
    // Sibling PC must remain untouched.
    model->rememberControllerType(siblingId, QStringLiteral("sdl:unplugged-a"), 1);

    REQUIRE(model->wifi() != nullptr);
    Q_EMIT model->wifi()->connectionIdMigrated(oldId, newId);

    // Unplugged pad A migrated to newId; pad B preserved newId's existing choice.
    CHECK(model->rememberedTypeForConnection(newId, QStringLiteral("sdl:unplugged-a")) == 2);
    CHECK(model->rememberedTypeForConnection(newId, QStringLiteral("sdl:unplugged-b")) == 4);
    CHECK_FALSE(model->hasRememberedTypeForConnection(oldId, QStringLiteral("sdl:unplugged-a")));
    CHECK_FALSE(model->hasRememberedTypeForConnection(oldId, QStringLiteral("sdl:unplugged-b")));
    CHECK(model->rememberedTypeForConnection(siblingId, QStringLiteral("sdl:unplugged-a")) == 1);

    // Verify persistence in consolidated dish.conf (survives restart).
    auto s = dish::repository::makeSettings();
    s->beginGroup(QStringLiteral("controller_type_memory"));
    CHECK_FALSE(s->childGroups().contains(oldId));
    s->beginGroup(newId);
    CHECK(s->value(QStringLiteral("sdl:unplugged-a")).toInt() == 2);
    CHECK(s->value(QStringLiteral("sdl:unplugged-b")).toInt() == 4);
    s->endGroup();
    s->endGroup();

    model->forgetSatellite(newId);
    model->forgetSatellite(siblingId);
}
