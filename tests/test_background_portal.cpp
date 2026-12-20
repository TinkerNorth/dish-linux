// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Native XDG autostart fallback and Notification portal routing tests.

#include "source/notification/DesktopNotifier.h"
#include "source/system/BackgroundPortal.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QTemporaryDir>

using dish::source::BackgroundPortal;
using dish::source::shouldUseNotificationPortal;

TEST_CASE("BackgroundPortal: resolves XDG autostart desktop path cleanly", "[system][portal]") {
    CHECK(BackgroundPortal::autostartDesktopPath(QStringLiteral("/tmp/cfg"),
                                                 QStringLiteral("/home/user")) ==
          QStringLiteral("/tmp/cfg/autostart/com.tinkernorth.Dish.desktop"));
    CHECK(BackgroundPortal::autostartDesktopPath(QString(), QStringLiteral("/home/user")) ==
          QStringLiteral("/home/user/.config/autostart/com.tinkernorth.Dish.desktop"));
    CHECK(BackgroundPortal::autostartDesktopPath(QString(), QString()).isEmpty());
}

TEST_CASE("BackgroundPortal: native autostart desktop entry writes and removes cleanly",
          "[system][portal]") {
    const QString contents = BackgroundPortal::autostartDesktopContents();
    CHECK(contents.contains(QStringLiteral("[Desktop Entry]")));
    CHECK(contents.contains(QStringLiteral("Exec=dish --background")));
    CHECK(contents.contains(QStringLiteral("X-GNOME-Autostart-enabled=true")));
    CHECK_FALSE(contents.contains(QStringLiteral("OnlyShowIn=")));

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path =
        BackgroundPortal::autostartDesktopPath(dir.path(), QStringLiteral("/unused"));
    REQUIRE_FALSE(BackgroundPortal::nativeAutostartExists(path));

    REQUIRE(BackgroundPortal::applyNativeAutostart(path, true));
    REQUIRE(BackgroundPortal::nativeAutostartExists(path));

    QFile written(path);
    REQUIRE(written.open(QIODevice::ReadOnly | QIODevice::Text));
    CHECK(QString::fromUtf8(written.readAll()) == contents);
    written.close();

    // Disabling removes the autostart file cleanly and is idempotent.
    REQUIRE(BackgroundPortal::applyNativeAutostart(path, false));
    REQUIRE_FALSE(BackgroundPortal::nativeAutostartExists(path));
    REQUIRE(BackgroundPortal::applyNativeAutostart(path, false));
}

TEST_CASE("DesktopNotifier: prefers Notification portal in Flatpak or when portal is on the bus",
          "[notification][portal]") {
    CHECK(shouldUseNotificationPortal(true, false));
    CHECK(shouldUseNotificationPortal(true, true));
    CHECK(shouldUseNotificationPortal(false, true));
    CHECK_FALSE(shouldUseNotificationPortal(false, false));
}
