// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

// QSettings is injected as a throwaway temp-file store so the test never touches
// the real user configuration.

#include "app/FeatureSettings.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QSettings>
#include <QString>
#include <QTemporaryDir>

#include <chrono>
#include <memory>

using dish::FeatureSettings;
using dish::LightbarMode;
using dish::lightbarModeFromKey;
using dish::lightbarModeLabel;
using dish::lightbarModeToKey;

namespace {

// One ini file per `dir`, so a second instance over the same dir stands in for
// an app relaunch.
std::unique_ptr<FeatureSettings> makeSettings(const QTemporaryDir& dir) {
    const QString path = dir.filePath(QStringLiteral("features.ini"));
    auto store = std::make_unique<QSettings>(path, QSettings::IniFormat);
    return std::make_unique<FeatureSettings>(std::move(store));
}

} // namespace

TEST_CASE("lightbarModeToKey round-trips through lightbarModeFromKey",
          "[featuresettings][lightbar]") {
    REQUIRE(lightbarModeFromKey(lightbarModeToKey(LightbarMode::FollowGame)) ==
            LightbarMode::FollowGame);
    REQUIRE(lightbarModeFromKey(lightbarModeToKey(LightbarMode::Off)) == LightbarMode::Off);
}

TEST_CASE("lightbarModeToKey uses the dish-mac vocabulary", "[featuresettings][lightbar]") {
    // Same tokens as dish-mac's LightbarMode rawValue, so a future shared sync
    // layer sees one vocabulary.
    REQUIRE(lightbarModeToKey(LightbarMode::FollowGame) == QStringLiteral("followGame"));
    REQUIRE(lightbarModeToKey(LightbarMode::Off) == QStringLiteral("off"));
}

TEST_CASE("lightbarModeFromKey is lenient -- unknown keys fall back to FollowGame",
          "[featuresettings][lightbar]") {
    REQUIRE(lightbarModeFromKey(QString()) == LightbarMode::FollowGame);
    REQUIRE(lightbarModeFromKey(QStringLiteral("")) == LightbarMode::FollowGame);
    REQUIRE(lightbarModeFromKey(QStringLiteral("garbage")) == LightbarMode::FollowGame);
    REQUIRE(lightbarModeFromKey(QStringLiteral("FollowGame")) == LightbarMode::FollowGame);
    // Only the exact "off" token disables it.
    REQUIRE(lightbarModeFromKey(QStringLiteral("off")) == LightbarMode::Off);
}

TEST_CASE("lightbarModeLabel returns the user-facing strings", "[featuresettings][lightbar]") {
    // The label routes through QCoreApplication::translate, so pin it against the
    // same call rather than the English literal: it must pass under every
    // bundled translator.
    REQUIRE(lightbarModeLabel(LightbarMode::FollowGame) ==
            QCoreApplication::translate("FeatureSettings", "Follow game"));
    REQUIRE(lightbarModeLabel(LightbarMode::Off) ==
            QCoreApplication::translate("FeatureSettings", "Off"));
}

TEST_CASE("FeatureSettings defaults to Follow game on a fresh store",
          "[featuresettings][lightbar]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto settings = makeSettings(dir);
    REQUIRE(settings->lightbarMode() == LightbarMode::FollowGame);
    REQUIRE(settings->lightbarFollowGame());
}

TEST_CASE("setLightbarMode updates the mode and the thread-safe gate",
          "[featuresettings][lightbar]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto settings = makeSettings(dir);

    settings->setLightbarMode(LightbarMode::Off);
    REQUIRE(settings->lightbarMode() == LightbarMode::Off);
    // lightbarFollowGame() is the receive-thread read; it has to flip too.
    REQUIRE_FALSE(settings->lightbarFollowGame());

    settings->setLightbarMode(LightbarMode::FollowGame);
    REQUIRE(settings->lightbarMode() == LightbarMode::FollowGame);
    REQUIRE(settings->lightbarFollowGame());
}

TEST_CASE("setLightbarMode emits changed() only on an actual transition",
          "[featuresettings][lightbar]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto settings = makeSettings(dir);

    int changes = 0;
    QObject::connect(settings.get(), &FeatureSettings::changed, [&] { ++changes; });

    settings->setLightbarMode(LightbarMode::FollowGame); // already the default
    REQUIRE(changes == 0);

    settings->setLightbarMode(LightbarMode::Off);
    REQUIRE(changes == 1);

    settings->setLightbarMode(LightbarMode::Off);
    REQUIRE(changes == 1);
}

TEST_CASE("FeatureSettings persists the light-bar mode across a relaunch",
          "[featuresettings][lightbar]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    {
        auto settings = makeSettings(dir);
        settings->setLightbarMode(LightbarMode::Off);
    }
    {
        auto reloaded = makeSettings(dir);
        REQUIRE(reloaded->lightbarMode() == LightbarMode::Off);
        REQUIRE_FALSE(reloaded->lightbarFollowGame());
    }
}

TEST_CASE("the pump policy is the default timer until the experiment keys say otherwise",
          "[featuresettings][pump]") {
    const QTemporaryDir dir;
    REQUIRE(dir.isValid());
    CHECK(makeSettings(dir)->pumpPolicy() == dish::input::pump::PumpPolicy{});
    {
        QSettings raw(dir.filePath(QStringLiteral("features.ini")), QSettings::IniFormat);
        raw.setValue(QStringLiteral("input/pumpSpin"), true);
        raw.setValue(QStringLiteral("input/pumpPeriodUs"), 1000);
    }
    const auto policy = makeSettings(dir)->pumpPolicy();
    CHECK(policy.wait == dish::input::pump::WaitStrategy::Spin);
    CHECK(policy.period == std::chrono::microseconds(1000));
}

TEST_CASE("a pump period that is not a number is the default", "[featuresettings][pump]") {
    const QTemporaryDir dir;
    REQUIRE(dir.isValid());
    {
        QSettings raw(dir.filePath(QStringLiteral("features.ini")), QSettings::IniFormat);
        raw.setValue(QStringLiteral("input/pumpPeriodUs"), QStringLiteral("fast"));
    }
    CHECK(makeSettings(dir)->pumpPolicy().period == dish::input::pump::kDefaultPeriod);
}

TEST_CASE("global feature switches default on, mirror atomically, and persist across relaunch",
          "[featuresettings][global-switches]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    {
        auto settings = makeSettings(dir);
        REQUIRE(settings->motionEnabled());
        REQUIRE(settings->rumbleEnabled());
        REQUIRE(settings->touchpadEnabled());
        REQUIRE(settings->lightbarFollowGame());

        int changes = 0;
        QObject::connect(settings.get(), &FeatureSettings::changed, [&] { ++changes; });

        settings->setMotionEnabled(true); // no-op
        settings->setRumbleEnabled(true);
        settings->setTouchpadEnabled(true);
        REQUIRE(changes == 0);

        settings->setMotionEnabled(false);
        settings->setRumbleEnabled(false);
        settings->setTouchpadEnabled(false);
        REQUIRE(changes == 3);
        REQUIRE_FALSE(settings->motionEnabled());
        REQUIRE_FALSE(settings->rumbleEnabled());
        REQUIRE_FALSE(settings->touchpadEnabled());
    }
    {
        auto reloaded = makeSettings(dir);
        REQUIRE_FALSE(reloaded->motionEnabled());
        REQUIRE_FALSE(reloaded->rumbleEnabled());
        REQUIRE_FALSE(reloaded->touchpadEnabled());
    }
}

TEST_CASE("per-controller light-bar overrides default on, persist, carry, and forget cleanly",
          "[featuresettings][lightbar][d88]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString padA = QStringLiteral("sdl:1");
    const QString padB = QStringLiteral("direct:054c:0ce6:0");

    {
        auto settings = makeSettings(dir);
        REQUIRE(settings->slotLightbarFollowGame(padA));
        REQUIRE(settings->slotLightbarFollowGame(padB));

        int changes = 0;
        QObject::connect(settings.get(), &FeatureSettings::changed, [&] { ++changes; });

        settings->setSlotLightbarFollowGame(padA, true); // already default
        REQUIRE(changes == 0);

        settings->setSlotLightbarFollowGame(padA, false);
        REQUIRE(changes == 1);
        REQUIRE_FALSE(settings->slotLightbarFollowGame(padA));
        REQUIRE(settings->slotLightbarFollowGame(padB));

        settings->setSlotLightbarFollowGame(padA, false); // idempotent
        REQUIRE(changes == 1);

        // Carrying across Standard <-> Direct twin migration preserves the Off override.
        settings->carrySlotLightbar(padA, padB);
        REQUIRE(changes == 2);
        REQUIRE_FALSE(settings->slotLightbarFollowGame(padB));
    }
    {
        auto reloaded = makeSettings(dir);
        REQUIRE_FALSE(reloaded->slotLightbarFollowGame(padA));
        REQUIRE_FALSE(reloaded->slotLightbarFollowGame(padB));

        reloaded->forgetSlotLightbar(padA);
        REQUIRE(reloaded->slotLightbarFollowGame(padA));
        REQUIRE_FALSE(reloaded->slotLightbarFollowGame(padB));

        reloaded->setSlotLightbarFollowGame(padB, true);
        REQUIRE(reloaded->slotLightbarFollowGame(padB));
    }
}
