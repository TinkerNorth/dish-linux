// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/QSettingsJsonRows.h"
#include "repository/SlotToggleRepository.h"

#include "QSettingsFixture.h"
#include "RepositoryContract.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

using dish::repository::JsonLoadStatus;
using dish::repository::loadJsonArray;
using dish::repository::loadJsonObject;
using dish::repository::readJsonArray;
using dish::repository::SlotToggle;
using dish::repository::SlotToggleRepository;
using dish::repository::writeJsonArray;
using dish::test::makeSharedSettings;

TEST_CASE("SlotToggleRepository satisfies the repository contract", "[repository][slot-toggle]") {
    dish::test::runRepositoryContract<QString, SlotToggle>(
        [] {
            return std::make_unique<SlotToggleRepository>(QStringLiteral("motion_preferences"),
                                                          makeSharedSettings());
        },
        [](int i) { return QStringLiteral("slot-%1").arg(i); },
        [](const QString& k) { return SlotToggle{k, (k.size() % 2) == 0}; });
}

TEST_CASE("SlotToggleRepository round-trips compact JSON across fresh instances",
          "[repository][slot-toggle]") {
    const auto settings = makeSharedSettings();
    {
        SlotToggleRepository repo(QStringLiteral("motion_preferences"), settings);
        repo.put(SlotToggle{QStringLiteral("virtual"), true});
        repo.put(SlotToggle{QStringLiteral("9"), false});
    }
    const QByteArray raw = settings->value(QStringLiteral("motion_preferences")).toByteArray();
    CHECK_FALSE(raw.contains('\n'));

    const SlotToggleRepository reopened(QStringLiteral("motion_preferences"), settings);
    REQUIRE(reopened.get(QStringLiteral("virtual")).has_value());
    CHECK(reopened.get(QStringLiteral("virtual"))->enabled);
    REQUIRE(reopened.get(QStringLiteral("9")).has_value());
    CHECK_FALSE(reopened.get(QStringLiteral("9"))->enabled);
    CHECK_FALSE(reopened.get(QStringLiteral("never-written")).has_value());
}

TEST_CASE("SlotToggleRepository skips non-keyed elements and handles corrupt JSON safely",
          "[repository][slot-toggle][x15]") {
    const auto settings = makeSharedSettings();
    const QString key = QStringLiteral("rumble_preferences");

    settings->setValue(
        key, QByteArrayLiteral(R"([1,{"slot":"9","on":true},{"k":"7","slot":"7","on":false}])"));
    {
        const SlotToggleRepository repo(key, settings);
        CHECK_FALSE(repo.isCorrupt());
        REQUIRE(repo.all().size() == 1);
        REQUIRE(repo.get(QStringLiteral("7")).has_value());
        CHECK_FALSE(repo.get(QStringLiteral("7"))->enabled);
    }

    const QByteArray corrupt = QByteArrayLiteral("{not valid json");
    settings->setValue(key, corrupt);
    SlotToggleRepository corruptRepo(key, settings);
    CHECK(corruptRepo.isCorrupt());
    CHECK(corruptRepo.all().empty());
    CHECK_FALSE(corruptRepo.get(QStringLiteral("anything")).has_value());
    // X-15: put/remove refuse to overwrite a corrupt JSON blob on disk.
    corruptRepo.put(SlotToggle{QStringLiteral("7"), true});
    corruptRepo.remove(QStringLiteral("7"));
    CHECK(settings->value(key).toByteArray() == corrupt);
}

TEST_CASE("SlotToggleRepository isolates all four switch families in one QSettings",
          "[repository][slot-toggle]") {
    const auto settings = makeSharedSettings();
    SlotToggleRepository motion(QStringLiteral("motion_preferences"), settings);
    SlotToggleRepository rumble(QStringLiteral("rumble_preferences"), settings);
    SlotToggleRepository mic(QStringLiteral("mic_preferences"), settings);
    SlotToggleRepository speaker(QStringLiteral("speaker_preferences"), settings);

    motion.put(SlotToggle{QStringLiteral("9"), false});
    rumble.put(SlotToggle{QStringLiteral("9"), true});
    mic.put(SlotToggle{QStringLiteral("9"), true});
    speaker.put(SlotToggle{QStringLiteral("9"), false});

    rumble.clear();
    speaker.clear();

    REQUIRE(motion.get(QStringLiteral("9")).has_value());
    CHECK_FALSE(motion.get(QStringLiteral("9"))->enabled);
    CHECK_FALSE(rumble.get(QStringLiteral("9")).has_value());
    REQUIRE(mic.get(QStringLiteral("9")).has_value());
    CHECK(mic.get(QStringLiteral("9"))->enabled);
    CHECK_FALSE(speaker.get(QStringLiteral("9")).has_value());
}

TEST_CASE("SlotToggleRepository replaces in place and remove leaves siblings intact",
          "[repository][slot-toggle]") {
    SlotToggleRepository repo(QStringLiteral("mic_preferences"), makeSharedSettings());
    repo.put(SlotToggle{QStringLiteral("sdl:1"), true});
    repo.put(SlotToggle{QStringLiteral("sdl:1"), false});
    repo.put(SlotToggle{QStringLiteral("sdl:1"), true});
    repo.put(SlotToggle{QStringLiteral("9"), false});
    REQUIRE(repo.all().size() == 2);
    CHECK(repo.get(QStringLiteral("sdl:1"))->enabled);

    repo.remove(QStringLiteral("9"));
    CHECK_FALSE(repo.get(QStringLiteral("9")).has_value());
    REQUIRE(repo.get(QStringLiteral("sdl:1")).has_value());
    CHECK(repo.get(QStringLiteral("sdl:1"))->enabled);
}

TEST_CASE("QSettingsJsonRows reports tri-state status for plain, wrapped, missing, and corrupt",
          "[repository][json][x15]") {
    const auto settings = makeSharedSettings();
    const QString key = QStringLiteral("json_rows_test");

    // Missing key
    const auto missingArr = loadJsonArray(*settings, key);
    CHECK(missingArr.status == JsonLoadStatus::Missing);
    CHECK_FALSE(missingArr.isCorrupt());
    CHECK(missingArr.array.isEmpty());

    const auto missingObj = loadJsonObject(*settings, key);
    CHECK(missingObj.status == JsonLoadStatus::Missing);
    CHECK_FALSE(missingObj.isCorrupt());

    // Plain array
    QJsonArray rows;
    rows.append(QJsonObject{{QStringLiteral("k"), QStringLiteral("a")}});
    writeJsonArray(*settings, key, rows, /*wrapEntries=*/false);
    const auto plain = loadJsonArray(*settings, key);
    CHECK(plain.status == JsonLoadStatus::Ok);
    CHECK(plain.array.size() == 1);
    CHECK(readJsonArray(*settings, key).size() == 1);
    CHECK(loadJsonObject(*settings, key).isCorrupt());

    // Wrapped {"entries":[...]}
    writeJsonArray(*settings, key, rows, /*wrapEntries=*/true);
    const auto wrapped = loadJsonArray(*settings, key);
    CHECK(wrapped.status == JsonLoadStatus::Ok);
    CHECK(wrapped.array.size() == 1);
    const auto wrappedObj = loadJsonObject(*settings, key);
    CHECK(wrappedObj.status == JsonLoadStatus::Ok);
    CHECK(wrappedObj.object.contains(QLatin1String("entries")));

    // Corrupt, scalar, and unrelated object blobs
    for (const QByteArray& bad : {QByteArrayLiteral("{corrupt"), QByteArrayLiteral("42"),
                                  QByteArrayLiteral(R"({"other":1})")}) {
        settings->setValue(key, bad);
        const auto res = loadJsonArray(*settings, key);
        CHECK(res.status == JsonLoadStatus::Corrupt);
        CHECK(res.isCorrupt());
        CHECK(res.array.isEmpty());
    }
}
