// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tests for:
//   - Canonical 12 64-bit unsigned ASCII-lowercase FNV-1a golden vectors
//   - The 34 fallback monogram golden vectors all five Dish clients carry
//   - AppLibraryModel filtering, Favorites, sorting, and surgical O(batch)
//     notifyArtReady dataChanged updates without model reset
//   - Canonical D-105 11-stop bitrate ladder & HostStreamCapabilitySummary cap
//   - LAN HostDedup precedence across Satellite + Moonlight hosts

#include <catch2/catch_test_macros.hpp>

#include "Util/FallbackMonogram.h"
#include "core/library/FallbackArt.h"
#include "core/reducer/HostDedup.h"
#include "core/screen/StreamQuickSettings.h"
#include "qml/AppLibraryModel.h"

#include <QLocale>
#include <QString>
#include <QStringView>

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

TEST_CASE("FNV-1a 64-bit unsigned ASCII-lowercase matches all 12 canonical golden vectors",
          "[library][fnv1a][golden]") {
    using namespace dish::library;

    struct Vector {
        std::string_view input;
        std::uint64_t expectedHash;
        int expectedBucket;
    };
    static constexpr std::array<Vector, 12> kVectors{{
        {"", 0xCBF29CE484222325ULL, 5},
        {"gog:1207658924", 0x2A6EE0DF6C7A2C00ULL, 0},
        {"steam:1245620", 0xDA4A749B03C56EC1ULL, 1},
        {"STEAM:1245620", 0xDA4A749B03C56EC1ULL, 1},
        {"ubisoft:5059", 0xC0DB1C8A839462B2ULL, 2},
        {"desktop", 0xE177654E8AEB6B13ULL, 3},
        {"steam:367520", 0x3616057905AEDAE4ULL, 4},
        {"steam:1145360", 0xF17B41CA03D5C1A5ULL, 5},
        {"playnite:00000000-0000-0000-0000-000000000001", 0x96826A60CBF7B43EULL, 6},
        {"steam:1091500", 0xCC2076BA6F0BF68FULL, 7},
        {"app:\xC3\x9C"
         "ber-Spiel",
         0xE53344991DC47318ULL, 0},
        {"app:\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0",
         0x526490D0A52B1D5FULL, 7},
    }};

    for (const Vector& v : kVectors) {
        CHECK(fnv1a64AppId(v.input) == v.expectedHash);
        CHECK(fallbackPaletteIndex(v.input) == v.expectedBucket);
    }
}

TEST_CASE("Fallback monogram matches the 34 golden vectors, on a Turkish PC too",
          "[library][monogram][vectors]") {
    struct GoldenVector {
        QStringView title;
        QStringView monogram;
    };
    constexpr std::array<GoldenVector, 34> vectors{{
        {u"The Witcher 3", u"W3"},
        {u"Half-Life 2", u"H2"},
        {u"A Plague Tale", u"PT"},
        {u"Cyberpunk", u"CY"},
        {u"Hades", u"HA"},
        {u"Portal", u"PO"},
        {u"The Matrix", u"MA"},
        {u"X", u"X"},
        {u"Cyberpunk 2077", u"C2"},
        {u"The", u"TH"},
        {u"An Untitled Game", u"UG"},
        {u"An Elder Scrolls Legend", u"ES"},
        {u"Hades II", u"HI"},
        {u"Balatro", u"BA"},
        {u"NieR:Automata", u"NI"},
        {u"Fate/stay night", u"FN"},
        {u"Half_Life", u"HA"},
        {u"Red Dead Redemption 2", u"RD"},
        {u"portal 2", u"P2"},
        {u"the witcher", u"WI"},
        {u"  Hades  ", u"HA"},
        {u"a b", u"B"},
        {u"", u"?"},
        {u"   ", u"?"},
        {u"Über", u"ÜB"},
        {u"日本語", u"日本"},
        {u"Final\u00A0Fantasy", u"FF"},
        {u"日本\u3000語", u"日語"},
        {u"Half\tLife", u"HL"},
        {u"e\u0301clair", u"E\u0301C"},
        {u"\U0001F600 Game", u"\U0001F600G"},
        {u"ßeta", u"SS"},
        {u"inside", u"IN"},
        {u"über", u"ÜB"},
    }};

    const QLocale before;
    for (const QLocale& device : {QLocale::c(), QLocale(QLocale::Turkish)}) {
        QLocale::setDefault(device);
        for (const auto& v : vectors) {
            INFO(device.name().toStdString() << ": " << v.title.toUtf8().toStdString());
            CHECK(dish::library::fallbackMonogram(v.title.toString()).toStdString() ==
                  v.monogram.toUtf8().toStdString());
        }
    }
    QLocale::setDefault(before);
}

TEST_CASE("AppLibraryModel filters, sorts, tracks favorites, and updates art surgically",
          "[library][model]") {
    dish::qml::AppLibraryModel games(QStringLiteral("games"));
    dish::qml::AppLibraryModel launchers(QStringLiteral("launchers"));

    QVariantList raw;
    raw.append(QVariantMap{{QStringLiteral("appId"), QStringLiteral("desktop")},
                           {QStringLiteral("name"), QStringLiteral("Desktop")},
                           {QStringLiteral("kind"), QStringLiteral("desktop")},
                           {QStringLiteral("category"), QStringLiteral("desktop")}});
    raw.append(QVariantMap{{QStringLiteral("appId"), QStringLiteral("steam:1091500")},
                           {QStringLiteral("name"), QStringLiteral("Cyberpunk 2077")},
                           {QStringLiteral("source"), QStringLiteral("steam")},
                           {QStringLiteral("lastPlayed"), 1000},
                           {QStringLiteral("hasArt"), false}});
    raw.append(QVariantMap{{QStringLiteral("appId"), QStringLiteral("steam:1145360")},
                           {QStringLiteral("name"), QStringLiteral("Hades")},
                           {QStringLiteral("source"), QStringLiteral("steam")},
                           {QStringLiteral("running"), true},
                           {QStringLiteral("lastPlayed"), 500},
                           {QStringLiteral("hasArt"), false}});

    games.setSourceApps(QStringLiteral("pc-1"), raw);
    launchers.setSourceApps(QStringLiteral("pc-1"), raw);

    REQUIRE(launchers.count() == 1);
    REQUIRE(games.count() == 2);
    // Running game sorts first by default.
    CHECK(games.firstAppId() == QStringLiteral("steam:1145360"));
    CHECK(
        games.data(games.index(0, 0), dish::qml::AppLibraryModel::FallbackPaletteIdxRole).toInt() ==
        5);
    CHECK(
        games.data(games.index(1, 0), dish::qml::AppLibraryModel::FallbackPaletteIdxRole).toInt() ==
        7);

    // Favorites filter
    games.setLocalFavorites({QStringLiteral("steam:1091500")});
    games.setFilterMode(QStringLiteral("favorites"));
    REQUIRE(games.count() == 1);
    CHECK(games.firstAppId() == QStringLiteral("steam:1091500"));
    games.setFilterMode(QStringLiteral("all"));
    REQUIRE(games.count() == 2);

    // Surgical notifyArtReady must emit dataChanged WITHOUT resetting the model
    // or churning proxy layout.
    int resetCount = 0;
    int layoutChangedCount = 0;
    int dataCount = 0;
    QObject::connect(&games, &QAbstractItemModel::modelReset, [&resetCount] { ++resetCount; });
    QObject::connect(&games, &QAbstractItemModel::layoutChanged,
                     [&layoutChangedCount] { ++layoutChangedCount; });
    QObject::connect(
        &games, &QAbstractItemModel::dataChanged,
        [&dataCount](const QModelIndex&, const QModelIndex&, const QList<int>&) { ++dataCount; });
    games.notifyArtReady(QStringLiteral("pc-1"), {QStringLiteral("steam:1091500")},
                         [](dish::qml::AppLibraryRow& row) {
                             row.hasArt = true;
                             row.artUrl =
                                 QStringLiteral("image://dishart/pc-1/steam:1091500/cover");
                         });
    CHECK(resetCount == 0);
    CHECK(layoutChangedCount == 0);
    CHECK(dataCount == 1);
    CHECK(games.data(games.index(1, 0), dish::qml::AppLibraryModel::HasArtRole).toBool());

    // Diffing a source refresh with an added game must not trigger modelReset,
    // and get(row) exposes all role keys cleanly.
    raw.append(QVariantMap{{QStringLiteral("appId"), QStringLiteral("steam:620")},
                           {QStringLiteral("name"), QStringLiteral("Portal 2")},
                           {QStringLiteral("source"), QStringLiteral("steam")},
                           {QStringLiteral("lastPlayed"), 200}});
    games.setSourceApps(QStringLiteral("pc-1"), raw);
    CHECK(resetCount == 0);
    REQUIRE(games.count() == 3);
    CHECK(games.totalCount() == 4);
    const QVariantMap firstRow = games.get(0);
    CHECK(firstRow.value(QStringLiteral("appId")).toString() == QStringLiteral("steam:1145360"));
    CHECK(firstRow.value(QStringLiteral("name")).toString() == QStringLiteral("Hades"));
    CHECK(games.get(-1).isEmpty());
    CHECK(games.get(99).isEmpty());

    // Filtering out newly inserted source rows still notifies countChanged so
    // QML bindings reading totalCount stay in sync.
    games.setSearchQuery(QStringLiteral("Hades"));
    REQUIRE(games.count() == 1);
    int filteredCountChanges = 0;
    QObject::connect(&games, &dish::qml::AppLibraryModel::countChanged,
                     [&filteredCountChanges] { ++filteredCountChanges; });
    raw.append(QVariantMap{{QStringLiteral("appId"), QStringLiteral("steam:400")},
                           {QStringLiteral("name"), QStringLiteral("Portal")},
                           {QStringLiteral("source"), QStringLiteral("steam")}});
    games.setSourceApps(QStringLiteral("pc-1"), raw);
    CHECK(resetCount == 0);
    CHECK(games.count() == 1);
    CHECK(games.totalCount() == 5);
    CHECK(filteredCountChanges >= 1);
}

TEST_CASE("AppLibraryModel teardown emits destroyed once and zero reset/countChanged signals",
          "[library][model][teardown]") {
    int aboutToResetCount = 0;
    int resetCount = 0;
    int countChangedDuringTeardown = 0;
    int destroyedCount = 0;

    {
        auto model = std::make_unique<dish::qml::AppLibraryModel>(QStringLiteral("games"));
        QVariantList raw;
        raw.append(QVariantMap{{QStringLiteral("appId"), QStringLiteral("steam:620")},
                               {QStringLiteral("name"), QStringLiteral("Portal 2")},
                               {QStringLiteral("source"), QStringLiteral("steam")}});
        model->setSourceApps(QStringLiteral("pc-1"), raw);
        REQUIRE(model->count() == 1);

        QObject::connect(model.get(), &QAbstractItemModel::modelAboutToBeReset,
                         [&aboutToResetCount] { ++aboutToResetCount; });
        QObject::connect(model.get(), &QAbstractItemModel::modelReset,
                         [&resetCount] { ++resetCount; });
        QObject::connect(model.get(), &dish::qml::AppLibraryModel::countChanged,
                         [&countChangedDuringTeardown] { ++countChangedDuringTeardown; });
        QObject::connect(model.get(), &QObject::destroyed, [&destroyedCount] { ++destroyedCount; });
    }

    CHECK(aboutToResetCount == 0);
    CHECK(resetCount == 0);
    CHECK(countChangedDuringTeardown == 0);
    CHECK(destroyedCount == 1);
}

TEST_CASE("Canonical D-105 11-stop bitrate ladder and Auto audio channel probe",
          "[d103][d105][bitrate]") {
    using namespace dish::screen;

    REQUIRE(kBitrateChoicesKbps.size() == 11U);
    constexpr std::array<int, 11> kExpected{0,     5000,   10000,  20000,  35000, 50000,
                                            80000, 100000, 150000, 200000, 250000};
    CHECK(kBitrateChoicesKbps == kExpected);

    DisplayProbeSnapshot display{};
    display.width = 3840;
    display.height = 2160;
    display.refreshHz = 120;
    display.hdr10 = true;
    display.maxAudioChannels = 6;

    HostStreamCapabilitySummary hostCap{};
    hostCap.known = true;
    hostCap.maxEncoderWidth = 2560;
    hostCap.maxEncoderHeight = 1440;
    hostCap.virtualDisplayMaxRefreshHz = 90;
    hostCap.hdr10Supported = false;

    const auto resolved = resolveStreamSettings(display, StreamQuickSettings{}, std::nullopt,
                                                std::nullopt, std::nullopt, hostCap);
    CHECK(resolved.resolvedWidth <= 2560);
    CHECK(resolved.resolvedHeight <= 1440);
    CHECK(resolved.resolvedFps <= 90);
    CHECK_FALSE(resolved.resolvedHdr10);
    CHECK(resolved.resolvedAudioChannels == 6);
}

TEST_CASE("LAN HostDedup merges Satellite and Moonlight records sharing IP or MAC",
          "[net][dedup]") {
    using namespace dish::reducer;

    std::vector<HostCandidate> list;
    list.push_back(HostCandidate{"moon-uuid", "Desk PC", "192.168.1.42", "AA:BB:CC:DD:EE:FF",
                                 HostProtocol::Sunshine, false, false});
    list.push_back(HostCandidate{"sat-mid", "Desk PC", "192.168.1.42", "aa-bb-cc-dd-ee-ff",
                                 HostProtocol::Satellite, false, false});

    const auto groups = deduplicateLanHosts(list);
    REQUIRE(groups.size() == 1U);
    CHECK(groups[0].primary.id == "sat-mid");
    CHECK(groups[0].primary.protocol == HostProtocol::Satellite);
    REQUIRE(groups[0].alternates.size() == 1U);
    CHECK(groups[0].alternates[0].id == "moon-uuid");
}
