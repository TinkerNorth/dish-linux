// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/tray/SniIcon.h"
#include "source/tray/StatusNotifierTrayIcon.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QImage>
#include <QLatin1String>
#include <QObject>
#include <QString>

#include <cstdint>

using dish::reducer::TrayActivity;
using dish::reducer::TrayPresentation;
using dish::source::kSniIconName;
using dish::source::kSniSymbolicIconName;
using dish::source::sniIconName;
using dish::source::sniIconNameForActivity;
using dish::source::sniTrayPixmaps;
using dish::source::StatusNotifierTrayIcon;
using dish::source::toSniPixmap;

TEST_CASE("SniIcon: an unresolvable theme icon advertises no IconName", "[tray]") {
    REQUIRE(sniIconName(false).isEmpty());
}

TEST_CASE("SniIcon: a resolvable theme icon advertises the reverse-DNS name", "[tray]") {
    REQUIRE(sniIconName(true) == QLatin1String(kSniIconName));
}

TEST_CASE("SniIcon: idle uses symbolic theme icon and streaming leaves IconName empty for pixmap",
          "[tray]") {
    REQUIRE(sniIconNameForActivity(true, true, TrayActivity::Idle) ==
            QLatin1String(kSniSymbolicIconName));
    REQUIRE(sniIconNameForActivity(false, true, TrayActivity::Idle) == QLatin1String(kSniIconName));
    REQUIRE(sniIconNameForActivity(false, false, TrayActivity::Idle).isEmpty());
    // While streaming, IconName stays empty so SNI hosts render the live streaming IconPixmap.
    REQUIRE(sniIconNameForActivity(true, true, TrayActivity::Streaming).isEmpty());
    REQUIRE(sniIconNameForActivity(true, false, TrayActivity::Streaming).isEmpty());
    REQUIRE(sniIconNameForActivity(false, false, TrayActivity::Streaming).isEmpty());
}

TEST_CASE("SniIcon: idle and streaming pixmaps decode at exact panel sizes and differ", "[tray]") {
    const auto idlePixmaps = sniTrayPixmaps(TrayActivity::Idle);
    const auto streamingPixmaps = sniTrayPixmaps(TrayActivity::Streaming);
    REQUIRE(idlePixmaps.size() == 2);
    REQUIRE(streamingPixmaps.size() == 2);

    const int sizes[] = {22, 48};
    for (int i = 0; i < 2; ++i) {
        for (const auto* list : {&idlePixmaps, &streamingPixmaps}) {
            const auto& pixmap = list->at(i);
            REQUIRE(pixmap.width == sizes[i]);
            REQUIRE(pixmap.height == sizes[i]);
            REQUIRE(pixmap.data.size() == static_cast<qsizetype>(pixmap.width) *
                                              static_cast<qsizetype>(pixmap.height) * 4);
            bool anyInk = false;
            bool anyTransparent = false;
            for (qsizetype offset = 0; offset < pixmap.data.size(); offset += 4) {
                const auto alpha = static_cast<std::uint8_t>(pixmap.data.at(offset));
                if (alpha > 0) { anyInk = true; }
                if (alpha == 0) { anyTransparent = true; }
            }
            REQUIRE(anyInk);
            REQUIRE(anyTransparent);
        }
        REQUIRE(idlePixmaps.at(i).data != streamingPixmaps.at(i).data);
    }
}

TEST_CASE("SniIcon: pixmap bytes are ARGB in network byte order", "[tray]") {
    QImage image(2, 1, QImage::Format_ARGB32);
    image.setPixel(0, 0, 0x80402010U);
    image.setPixel(1, 0, 0x01020304U);

    const auto pixmap = toSniPixmap(image);
    REQUIRE(pixmap.width == 2);
    REQUIRE(pixmap.height == 1);
    REQUIRE(pixmap.data.size() == 8);

    const auto* bytes = reinterpret_cast<const std::uint8_t*>(pixmap.data.constData());
    REQUIRE(bytes[0] == 0x80);
    REQUIRE(bytes[1] == 0x40);
    REQUIRE(bytes[2] == 0x20);
    REQUIRE(bytes[3] == 0x10);
    REQUIRE(bytes[4] == 0x01);
    REQUIRE(bytes[5] == 0x02);
    REQUIRE(bytes[6] == 0x03);
    REQUIRE(bytes[7] == 0x04);
}

TEST_CASE("StatusNotifierTrayIcon: no IconName before the theme is probed", "[tray]") {
    StatusNotifierTrayIcon icon;
    REQUIRE(icon.iconName().isEmpty());
}

TEST_CASE("StatusNotifierTrayIcon: the tooltip mirrors the item's icon fields", "[tray]") {
    StatusNotifierTrayIcon icon;
    const auto tip = icon.toolTip();
    REQUIRE(tip.iconName == icon.iconName());
    REQUIRE(tip.iconPixmap == icon.iconPixmap());
    REQUIRE(tip.title == QStringLiteral("Dish"));
}

TEST_CASE("StatusNotifierTrayIcon: menu layout reflects state and bumps revision only on changes",
          "[tray]") {
    using dish::reducer::MicIndicatorState;
    StatusNotifierTrayIcon icon;
    const uint initialRev = icon.menuRevision();

    // Idle menu: status header (disabled), separator, Show Dish, Scan again, Diagnostics,
    // Settings, separator, Quit (8 entries — mic and Stop streaming hidden when idle/unarmed).
    const auto idleLayout = icon.menuLayout(0, 1, {});
    REQUIRE(idleLayout.children.size() == 8);
    REQUIRE_FALSE(idleLayout.children.at(0).properties.value(QStringLiteral("enabled")).toBool());

    // Repeating an identical presentation leaves menuRevision unchanged.
    icon.setPresentation(
        TrayPresentation{TrayActivity::Idle, 0, true, 0, 0, false, MicIndicatorState::Hidden});
    REQUIRE(icon.menuRevision() == initialRev);

    // Transitioning to Streaming adds Stop streaming (9 entries) and bumps revision once.
    icon.setPresentation(TrayPresentation{TrayActivity::Streaming, 1, false, 1, 0, false,
                                          MicIndicatorState::Hidden});
    REQUIRE(icon.menuRevision() == initialRev + 1);
    const auto streamingLayout = icon.menuLayout(0, 1, {});
    REQUIRE(streamingLayout.children.size() == 9);

    // Changing only windowVisible does not alter menu text or items, so revision stays flat.
    const uint streamingRev = icon.menuRevision();
    icon.setPresentation(
        TrayPresentation{TrayActivity::Streaming, 1, true, 1, 0, false, MicIndicatorState::Hidden});
    REQUIRE(icon.menuRevision() == streamingRev);

    // Arming the microphone adds Mute/Unmute microphone (10 entries) and bumps revision.
    icon.setPresentation(
        TrayPresentation{TrayActivity::Streaming, 1, true, 1, 0, false, MicIndicatorState::Live});
    REQUIRE(icon.menuRevision() == streamingRev + 1);
    REQUIRE(icon.menuLayout(0, 1, {}).children.size() == 10);

    // Flipping mic state Live -> Muted updates label and bumps revision.
    const uint micLiveRev = icon.menuRevision();
    icon.setPresentation(
        TrayPresentation{TrayActivity::Streaming, 1, true, 1, 0, false, MicIndicatorState::Muted});
    REQUIRE(icon.menuRevision() == micLiveRev + 1);

    // Toggling scanning changes the Scan item enabled state and bumps revision.
    const uint micMutedRev = icon.menuRevision();
    icon.setPresentation(
        TrayPresentation{TrayActivity::Streaming, 1, true, 1, 0, true, MicIndicatorState::Muted});
    REQUIRE(icon.menuRevision() == micMutedRev + 1);
}

TEST_CASE("StatusNotifierTrayIcon: ProvideXdgActivationToken forwards one-shot token to actions",
          "[tray]") {
    StatusNotifierTrayIcon icon;
    QString lastShowToken;
    QString lastDiagToken;
    QString lastSettingsToken;
    QString lastQuitToken;
    int micClicks = 0;
    int stopClicks = 0;
    int scanClicks = 0;
    QObject::connect(&icon, &StatusNotifierTrayIcon::showWindowRequested,
                     [&](const QString& token) { lastShowToken = token; });
    QObject::connect(&icon, &StatusNotifierTrayIcon::openDiagnosticsRequested,
                     [&](const QString& token) { lastDiagToken = token; });
    QObject::connect(&icon, &StatusNotifierTrayIcon::openSettingsRequested,
                     [&](const QString& token) { lastSettingsToken = token; });
    QObject::connect(&icon, &StatusNotifierTrayIcon::toggleMicRequested, [&]() { ++micClicks; });
    QObject::connect(&icon, &StatusNotifierTrayIcon::stopStreamingRequested,
                     [&]() { ++stopClicks; });
    QObject::connect(&icon, &StatusNotifierTrayIcon::scanAgainRequested, [&]() { ++scanClicks; });
    QObject::connect(&icon, &StatusNotifierTrayIcon::quitRequested,
                     [&](const QString& token) { lastQuitToken = token; });

    icon.provideXdgActivationToken(QStringLiteral("xdg-tok-1"));
    icon.requestShowWindow();
    QCoreApplication::processEvents();
    REQUIRE(lastShowToken == QStringLiteral("xdg-tok-1"));

    // Token is one-shot: a second request without a fresh token carries empty.
    icon.requestShowWindow();
    QCoreApplication::processEvents();
    REQUIRE(lastShowToken.isEmpty());

    icon.provideXdgActivationToken(QStringLiteral("xdg-tok-2"));
    icon.requestOpenDiagnostics();
    QCoreApplication::processEvents();
    REQUIRE(lastDiagToken == QStringLiteral("xdg-tok-2"));

    icon.provideXdgActivationToken(QStringLiteral("xdg-tok-3"));
    icon.requestOpenSettings();
    QCoreApplication::processEvents();
    REQUIRE(lastSettingsToken == QStringLiteral("xdg-tok-3"));

    icon.provideXdgActivationToken(QStringLiteral("xdg-tok-4"));
    icon.requestQuit();
    QCoreApplication::processEvents();
    REQUIRE(lastQuitToken == QStringLiteral("xdg-tok-4"));

    icon.requestToggleMic();
    icon.requestStopStreaming();
    icon.requestScanAgain();
    QCoreApplication::processEvents();
    REQUIRE(micClicks == 1);
    REQUIRE(stopClicks == 1);
    REQUIRE(scanClicks == 1);
}
