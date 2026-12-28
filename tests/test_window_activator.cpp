// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Wayland WindowActivator safe wl_surface* resolution (never casting winId())
// and AppImage BackgroundPortal autostart command line preservation.

#include <catch2/catch_test_macros.hpp>

#include "source/system/BackgroundPortal.h"
#include "source/system/WindowActivator.h"

#include <QWindow>

TEST_CASE("WindowActivator resolves wl_surface safely without winId cast crash",
          "[system][wayland]") {
    CHECK(dish::source::resolveWaylandSurfaceForActivation(nullptr) == nullptr);

    QWindow win;
    // Under offscreen/X11/uncreated window, resolver returns nullptr cleanly.
    CHECK(dish::source::resolveWaylandSurfaceForActivation(&win) == nullptr);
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
        QStringLiteral("Exec=\"/home/deck/Applications/Dish-2.9.0.AppImage\" --background")));
}
