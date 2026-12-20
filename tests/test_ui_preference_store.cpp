// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The rail's collapsed state is persisted shell state, so the key NAME is
// pinned as a literal: renaming it silently re-expands the rail for every user
// on upgrade, and nothing else would fail.
//
// Every case runs against a temp INI through the injecting constructor, so no
// test here touches the user's real settings.

#include "UI/Theme.h"
#include "source/store/UiPreferenceStore.h"

#include "StateSourceProbe.h"

#include <catch2/catch_test_macros.hpp>

#include <QSettings>
#include <QString>
#include <QTemporaryDir>

#include <memory>

using dish::source::UiPreferences;
using dish::source::UiPreferenceStore;
using dish::test::StateSourceProbe;

namespace {

std::unique_ptr<UiPreferenceStore> makeStore(const QString& iniPath) {
    return std::make_unique<UiPreferenceStore>(
        std::make_unique<QSettings>(iniPath, QSettings::IniFormat));
}

} // namespace

TEST_CASE("ui preference store: the key name is a persisted schema", "[ui][ui-prefs]") {
    CHECK(QString::fromLatin1(UiPreferenceStore::kKeyRailCollapsed) ==
          QStringLiteral("ui_rail_collapsed"));
    CHECK(QString::fromLatin1(UiPreferenceStore::kKeyWindowWidth) ==
          QStringLiteral("ui_window_width"));
    CHECK(QString::fromLatin1(UiPreferenceStore::kKeyWindowHeight) ==
          QStringLiteral("ui_window_height"));
    CHECK(QString::fromLatin1(UiPreferenceStore::kKeyWindowMaximized) ==
          QStringLiteral("ui_window_maximized"));
}

TEST_CASE("ui preference store: the rail starts expanded", "[ui][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto store = makeStore(dir.filePath(QStringLiteral("ui.ini")));
    CHECK_FALSE(store->railCollapsed());
    // A fresh file must read back as the struct's own defaults, so the two
    // cannot drift apart.
    CHECK(store->state().value() == UiPreferences{});
}

TEST_CASE("ui preference store: a set persists and survives a reopen", "[ui][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("ui.ini"));
    {
        const auto store = makeStore(ini);
        store->setRailCollapsed(true);
        CHECK(store->railCollapsed());
    }
    QSettings raw(ini, QSettings::IniFormat);
    CHECK(raw.value(QLatin1String(UiPreferenceStore::kKeyRailCollapsed)).toBool());

    const auto reopened = makeStore(ini);
    CHECK(reopened->railCollapsed());
}

TEST_CASE("ui preference store: a seeded file is read at construction", "[ui][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("ui.ini"));
    {
        QSettings seed(ini, QSettings::IniFormat);
        seed.setValue(QLatin1String(UiPreferenceStore::kKeyRailCollapsed), true);
        seed.sync();
    }
    const auto store = makeStore(ini);
    CHECK(store->railCollapsed());
    CHECK(store->state().value().railCollapsed);
}

TEST_CASE("ui preference store: a set republishes exactly once", "[ui][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto store = makeStore(dir.filePath(QStringLiteral("ui.ini")));
    StateSourceProbe<UiPreferences> probe(store->state());
    // The one emission is the current value replayed to the new subscriber.
    CHECK(probe.count() == 1);

    store->setRailCollapsed(true);
    CHECK(probe.count() == 2);
    CHECK(probe.latest().railCollapsed);
}

TEST_CASE("ui preference store: a repeat set does not re-emit", "[ui][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto store = makeStore(dir.filePath(QStringLiteral("ui.ini")));
    StateSourceProbe<UiPreferences> probe(store->state());

    store->setRailCollapsed(true);
    CHECK(probe.count() == 2);
    // Idempotent, so a subscriber that sets from its own callback cannot loop.
    store->setRailCollapsed(true);
    CHECK(probe.count() == 2);

    // Expanding again is a change like any other.
    store->setRailCollapsed(false);
    CHECK(probe.count() == 3);
    CHECK_FALSE(probe.latest().railCollapsed);
    store->setRailCollapsed(false);
    CHECK(probe.count() == 3);
}

TEST_CASE("ui preference store: a set that changes nothing writes nothing", "[ui][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("ui.ini"));
    {
        const auto store = makeStore(ini);
        store->setRailCollapsed(false); // already false
    }
    // The distinct-until-changed guard returns before the write, so the key is
    // not even created: an untouched preference stays absent from the file.
    QSettings raw(ini, QSettings::IniFormat);
    CHECK_FALSE(raw.contains(QLatin1String(UiPreferenceStore::kKeyRailCollapsed)));
}

TEST_CASE("ui preference store: the preference slice compares field-wise", "[ui][ui-prefs]") {
    // This is the distinct-until-changed predicate: a field dropped from it
    // stops republishing, silently.
    UiPreferences a;
    UiPreferences b;
    CHECK(a == b);
    b.railCollapsed = true;
    CHECK(a != b);

    UiPreferences c;
    c.windowWidth = 1280;
    CHECK(a != c);

    UiPreferences d;
    d.windowHeight = 800;
    CHECK(a != d);

    UiPreferences e;
    e.windowMaximized = true;
    CHECK(a != e);
}

TEST_CASE("ui preference store: window size and maximized state persist without position",
          "[ui][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("ui.ini"));
    {
        const auto store = makeStore(ini);
        CHECK(store->windowWidth() == 0);
        CHECK(store->windowHeight() == 0);
        CHECK_FALSE(store->windowMaximized());

        StateSourceProbe<UiPreferences> probe(store->state());
        store->setWindowGeometry(1280, 820, true);
        CHECK(probe.count() == 2);
        CHECK(store->windowWidth() == 1280);
        CHECK(store->windowHeight() == 820);
        CHECK(store->windowMaximized());

        // Idempotent repeat does not re-emit.
        store->setWindowGeometry(1280, 820, true);
        CHECK(probe.count() == 2);

        // Negative dimensions clamp safely to 0.
        store->setWindowGeometry(-50, -10, false);
        CHECK(store->windowWidth() == 0);
        CHECK(store->windowHeight() == 0);
        CHECK_FALSE(store->windowMaximized());

        store->setWindowGeometry(1180, 740, false);
    }

    const auto reopened = makeStore(ini);
    CHECK(reopened->windowWidth() == 1180);
    CHECK(reopened->windowHeight() == 740);
    CHECK_FALSE(reopened->windowMaximized());
}

TEST_CASE("clampedRestoredWindowSize: respects saved size while clamping to screen and D-80 floor",
          "[ui][ui-prefs]") {
    const auto restored = dish::ui::clampedRestoredWindowSize(1280, 800, 1920, 1080);
    CHECK(restored.width == 1280);
    CHECK(restored.height == 800);

    // Oversized saved geometry shrinks to available - 24 when moving to a smaller display.
    const auto shrunk = dish::ui::clampedRestoredWindowSize(2400, 1400, 1366, 768);
    CHECK(shrunk.width == 1342);
    CHECK(shrunk.height == 744);

    // Undersized saved geometry floors at 640 x 560.
    const auto floored = dish::ui::clampedRestoredWindowSize(400, 300, 1920, 1080);
    CHECK(floored.width == 640);
    CHECK(floored.height == 560);

    // Zero (unset) uses default launch size.
    const auto defaults = dish::ui::clampedRestoredWindowSize(0, 0, 1920, 1080);
    CHECK(defaults.width == 1040);
    CHECK(defaults.height == 660);
}
