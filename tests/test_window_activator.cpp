// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wayland WindowActivator safe wl_surface* resolution (never casting winId())
// and AppImage BackgroundPortal autostart command line preservation.

#include <catch2/catch_test_macros.hpp>

#include "source/system/BackgroundPortal.h"
#include "source/system/WindowActivator.h"

TEST_CASE("WindowActivator resolves wl_surface safely without winId cast crash",
          "[system][wayland]") {
    // DishTests uses QCoreApplication (never constructs QWindow); nullptr must
    // resolve safely without dereferencing or casting winId().
    CHECK(dish::source::resolveWaylandSurfaceForActivation(nullptr) == nullptr);
}

TEST_CASE("BackgroundPortal uses APPIMAGE path for AppImage autostart entries",
          "[system][autostart][appimage]") {
    using dish::source::BackgroundPortal;

    const QString appImg = QStringLiteral("/home/deck/Applications/Dish-2.9.0.AppImage");
    const QStringList cmd = BackgroundPortal::autostartCommandLine(appImg);
    REQUIRE(cmd.size() == 2);
    CHECK(cmd[0] == appImg);
    CHECK(cmd[1] == QStringLiteral("--background"));

    const QString desktop = BackgroundPortal::autostartDesktopContents(appImg);
    CHECK(desktop.contains(
        QStringLiteral("Exec=/home/deck/Applications/Dish-2.9.0.AppImage --background")));

    const QString spacedImg = QStringLiteral("/home/deck/My Apps/Dish-2.9.0.AppImage");
    const QString spacedDesktop = BackgroundPortal::autostartDesktopContents(spacedImg);
    CHECK(spacedDesktop.contains(
        QStringLiteral("Exec=\"/home/deck/My Apps/Dish-2.9.0.AppImage\" --background")));
}
