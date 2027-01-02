// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// X-15 regression suite: corrupt JSON blobs or partially corrupted identity keys
// in QSettings must never be silently overwritten by subsequent put/remove/update
// or ensureIdentity calls.

#include "QSettingsFixture.h"
#include "repository/AudioPreferenceRepository.h"
#include "repository/DeadzoneRepository.h"
#include "repository/MoonlightIdentityRepository.h"
#include "repository/MotionPreferenceRepository.h"
#include "repository/RememberedScreenGrantRepository.h"
#include "repository/RumblePreferenceRepository.h"
#include "repository/SettingsKeys.h"
#include "repository/TouchpadModeRepository.h"
#include "repository/TrackpadPickRepository.h"
#include "source/store/JoystickRemapStore.h"
#include "source/store/StreamQuickSettingsStore.h"
#include "source/store/UsbPathPreferenceStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QSettings>
#include <QString>

#include <memory>

using dish::test::makeSharedSettings;

namespace {

const QByteArray kCorruptJson = QByteArrayLiteral("{corrupt-json-must-survive");

} // namespace

TEST_CASE("X-15: StreamQuickSettingsStore preserves corrupt global, PC, and game JSON blobs",
          "[x15][store]") {
    auto shared = makeSharedSettings();
    shared->setValue(QLatin1String(dish::source::StreamQuickSettingsStore::kSettingsKey),
                     kCorruptJson);
    shared->setValue(QLatin1String(dish::source::StreamQuickSettingsStore::kPcOverridesKey),
                     kCorruptJson);
    shared->setValue(QLatin1String(dish::source::StreamQuickSettingsStore::kGameOverridesKey),
                     kCorruptJson);
    shared->sync();

    dish::source::StreamQuickSettingsStore store(
        std::make_unique<QSettings>(shared->fileName(), QSettings::IniFormat));

    dish::screen::StreamQuickSettings nextGlobal;
    nextGlobal.maxFps = 120;
    store.update(nextGlobal);

    dish::screen::StreamSettingsOverride ov;
    ov.maxFps = 90;
    store.setPcOverride(QStringLiteral("pc-1"), ov);
    store.setGameOverride(QStringLiteral("pc-1"), QStringLiteral("game-1"), ov);
    store.migratePcId(QStringLiteral("pc-1"), QStringLiteral("pc-2"));
    store.removePc(QStringLiteral("pc-2"));

    QSettings verify(shared->fileName(), QSettings::IniFormat);
    CHECK(verify.value(QLatin1String(dish::source::StreamQuickSettingsStore::kSettingsKey))
              .toByteArray() == kCorruptJson);
    CHECK(verify.value(QLatin1String(dish::source::StreamQuickSettingsStore::kPcOverridesKey))
              .toByteArray() == kCorruptJson);
    CHECK(verify.value(QLatin1String(dish::source::StreamQuickSettingsStore::kGameOverridesKey))
              .toByteArray() == kCorruptJson);
}

TEST_CASE("X-15: every JSON preference repository preserves corrupt blobs across put and remove",
          "[x15][repository]") {
    SECTION("TouchpadModeRepository") {
        auto settings = makeSharedSettings();
        settings->setValue(QLatin1String(dish::repository::kTouchpadModeListKey), kCorruptJson);
        dish::repository::TouchpadModeRepository repo(settings);
        repo.put(QStringLiteral("sat-1"),
                 dish::repository::TouchpadModePreference{QStringLiteral("sat-1"),
                                                          QStringLiteral("ds4")});
        repo.remove(QStringLiteral("sat-1"));
        CHECK(settings->value(QLatin1String(dish::repository::kTouchpadModeListKey))
                  .toByteArray() == kCorruptJson);
    }

    SECTION("TrackpadPickRepository") {
        auto settings = makeSharedSettings();
        settings->setValue(QLatin1String(dish::repository::kTrackpadPickListKey), kCorruptJson);
        dish::repository::TrackpadPickRepository repo(settings);
        repo.put(QStringLiteral("slot-1"),
                 dish::repository::TrackpadPickPreference{QStringLiteral("slot-1"),
                                                          QStringLiteral("mouse")});
        repo.remove(QStringLiteral("slot-1"));
        CHECK(settings->value(QLatin1String(dish::repository::kTrackpadPickListKey))
                  .toByteArray() == kCorruptJson);
    }

    SECTION("AudioPreferenceRepository") {
        auto settings = makeSharedSettings();
        const QString key = QStringLiteral("mic_preferences");
        settings->setValue(key, kCorruptJson);
        dish::repository::AudioPreferenceRepository repo(key, settings);
        repo.put(QStringLiteral("sdl:0"),
                 dish::repository::AudioPreference{QStringLiteral("sdl:0"), true});
        repo.remove(QStringLiteral("sdl:0"));
        CHECK(settings->value(key).toByteArray() == kCorruptJson);
    }

    SECTION("MotionPreferenceRepository") {
        auto settings = makeSharedSettings();
        const QString key = QStringLiteral("motion_preferences");
        settings->setValue(key, kCorruptJson);
        dish::repository::MotionPreferenceRepository repo(settings);
        repo.put(QStringLiteral("sdl:0"),
                 dish::repository::MotionPreference{QStringLiteral("sdl:0"), true});
        repo.remove(QStringLiteral("sdl:0"));
        CHECK(settings->value(key).toByteArray() == kCorruptJson);
    }

    SECTION("RumblePreferenceRepository") {
        auto settings = makeSharedSettings();
        const QString key = QStringLiteral("rumble_preferences");
        settings->setValue(key, kCorruptJson);
        dish::repository::RumblePreferenceRepository repo(settings);
        repo.put(QStringLiteral("sdl:0"),
                 dish::repository::RumblePreference{QStringLiteral("sdl:0"), false});
        repo.remove(QStringLiteral("sdl:0"));
        CHECK(settings->value(key).toByteArray() == kCorruptJson);
    }

    SECTION("JoystickRemapRepository") {
        auto settings = makeSharedSettings();
        settings->setValue(QLatin1String(dish::source::JoystickRemapRepository::kRemapsKey),
                           kCorruptJson);
        dish::source::JoystickRemapRepository repo(settings);
        repo.put(QStringLiteral("045e:028e"),
                 dish::source::JoystickRemapEntry{QStringLiteral("045e:028e"), {}});
        repo.remove(QStringLiteral("045e:028e"));
        CHECK(settings->value(QLatin1String(dish::source::JoystickRemapRepository::kRemapsKey))
                  .toByteArray() == kCorruptJson);
    }

    SECTION("UsbPathPreferenceRepository") {
        auto settings = makeSharedSettings();
        settings->setValue(QLatin1String(dish::source::UsbPathPreferenceRepository::kChoicesKey),
                           kCorruptJson);
        dish::source::UsbPathPreferenceRepository repo(settings);
        repo.put(QStringLiteral("045e:028e"),
                 dish::source::UsbPathEntry{QStringLiteral("045e:028e"),
                                            dish::reducer::PathChoice::Direct});
        repo.remove(QStringLiteral("045e:028e"));
        CHECK(settings->value(QLatin1String(dish::source::UsbPathPreferenceRepository::kChoicesKey))
                  .toByteArray() == kCorruptJson);
    }

    SECTION("RememberedScreenGrantRepository") {
        auto settings = makeSharedSettings();
        settings->setValue(QLatin1String(dish::repository::keys::kScreenGrantListKey),
                           kCorruptJson);
        dish::repository::RememberedScreenGrantRepository repo(settings);
        repo.put(QStringLiteral("mid:pc-1"),
                 dish::repository::RememberedScreenGrant{QStringLiteral("mid:pc-1"), true, {}});
        repo.remove(QStringLiteral("mid:pc-1"));
        CHECK(settings->value(QLatin1String(dish::repository::keys::kScreenGrantListKey))
                  .toByteArray() == kCorruptJson);
    }
}

TEST_CASE("X-15: DeadzoneRepository preserves a corrupt entry while healthy siblings stay writable",
          "[x15][repository]") {
    auto settings = makeSharedSettings();
    const QString corruptKey =
        QLatin1String(dish::repository::keys::kDeadzonePrefix) + QStringLiteral("pad-corrupt");
    settings->setValue(corruptKey, kCorruptJson);

    dish::repository::DeadzoneRepository repo(settings);
    repo.setDeadzones(QStringLiteral("pad-corrupt"), {4000, 12});
    repo.remove(QStringLiteral("pad-corrupt"));
    CHECK(settings->value(corruptKey).toByteArray() == kCorruptJson);

    // A healthy sibling device id continues to read and write normally.
    repo.setDeadzones(QStringLiteral("pad-ok"), {3000, 8});
    const auto ok = repo.deadzonesFor(QStringLiteral("pad-ok"));
    REQUIRE(ok.has_value());
    CHECK(ok->stickFlat == 3000);
    CHECK(ok->triggerFlat == 8);
}

TEST_CASE("X-15: MoonlightIdentityRepository::ensureIdentity refuses to overwrite a partially "
          "corrupted client identity",
          "[x15][repository][moonlight]") {
    auto settings = makeSharedSettings();
    const QString badCert = QStringLiteral("-----BEGIN CORRUPT CERT-----");
    const QString origKey = QStringLiteral("-----BEGIN PRIVATE KEY-----\nkeep\n-----END PRIVATE KEY-----");
    const QString origUid = QStringLiteral("0123456789abcdef");
    settings->setValue(QLatin1String(dish::repository::keys::kMoonlightCertKey), badCert);
    settings->setValue(QLatin1String(dish::repository::keys::kMoonlightKeyKey), origKey);
    settings->setValue(QLatin1String(dish::repository::keys::kMoonlightUniqueIdKey), origUid);
    settings->sync();

    dish::repository::MoonlightIdentityRepository repo(settings);
    CHECK_FALSE(repo.identity().has_value());
    CHECK_FALSE(repo.ensureIdentity().has_value());

    CHECK(settings->value(QLatin1String(dish::repository::keys::kMoonlightCertKey)).toString() ==
          badCert);
    CHECK(settings->value(QLatin1String(dish::repository::keys::kMoonlightKeyKey)).toString() ==
          origKey);
    CHECK(settings->value(QLatin1String(dish::repository::keys::kMoonlightUniqueIdKey)).toString() ==
          origUid);
}
