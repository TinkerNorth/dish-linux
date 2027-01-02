// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Comprehensive unit tests for D-94 desktop Play window, PlayPill decision
// rules, Wayland-safe size clamping & persistence, Linux SNI background sound
// tray items, ScreenSessionManager window/minimize/close/quit/sound-alone
// lifecycle, and static QML/Flatpak invariants.

#include "ScopedThemeState.h"
#include "UI/DesktopShellCopy.h"
#include "UI/DishTokens.h"
#include "UI/Theme.h"
#include "core/util/Hex.h"
#include "architecture/Observable.h"
#include "composer/BackgroundCoordinator.h"
#include "composer/TrayComposer.h"
#include "composer/TrayController.h"
#include "composer/WakeStateComposer.h"
#include "core/reducer/KeepAwake.h"
#include "core/reducer/TrayPresentation.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ViewerIdentity.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"
#include "source/notification/DishNotifications.h"
#include "composer/MultiStreamController.h"
#include "qml/PlayViewModel.h"
#include "source/store/BackgroundPreferenceStore.h"
#include "source/store/UiPreferenceStore.h"
#include "source/system/BackgroundPortal.h"
#include "source/tray/StatusNotifierTrayIcon.h"

#include "ManagerRig.h"

#include <catch2/catch_test_macros.hpp>
#include <sodium.h>

#include <QAccessible>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace dish::screen;
using namespace dish::source::screen;

namespace {

QString readRepoFile(const QString& relPath) {
    QFile file(QStringLiteral(DISH_REPO_ROOT) + QLatin1Char('/') + relPath);
    REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    return QString::fromUtf8(file.readAll());
}

class FakePortal final : public dish::source::BackgroundPortal {
  public:
    void setStatus(const QString& message) override { lastStatus = message; }
    void clearStatus() override { lastStatus.clear(); }
    void requestAutostart(bool, const QString&) override {}
    QString lastStatus;
};

} // namespace

TEST_CASE("D-94 clampedPlayWindowSize: 1280x720 default, 85% 16:9 clamp, 480x270 floor, size-only",
          "[screen][d94][layout]") {
    // Full HD display: opens at exact 1280 x 720.
    const auto fhd = dish::ui::clampedPlayWindowSize(0, 0, 1920, 1080);
    CHECK(fhd.width == 1280);
    CHECK(fhd.height == 720);

    // 1366 x 768 laptop: 85% = 1161.1 x 652.8 -> preserving 16:9 gives 1160 x 652.
    const auto laptop = dish::ui::clampedPlayWindowSize(0, 0, 1366, 768);
    CHECK(laptop.width <= static_cast<int>(1366 * 0.85));
    CHECK(laptop.height <= static_cast<int>(768 * 0.85));
    CHECK(laptop.width == 1160);
    CHECK(laptop.height == 652);

    // 1280 x 800 Steam Deck: 85% width = 1088 -> 1088 x 612 (exact 16:9).
    const auto deck = dish::ui::clampedPlayWindowSize(0, 0, 1280, 800);
    CHECK(deck.width == 1088);
    CHECK(deck.height == 612);

    // Small screen: respects 480 x 270 floor while staying inside work area.
    const auto tiny = dish::ui::clampedPlayWindowSize(0, 0, 640, 360);
    CHECK(tiny.width >= 480);
    CHECK(tiny.height >= 270);
    CHECK(tiny.width <= 640);
    CHECK(tiny.height <= 360);

    // Unknown screen (0 x 0): returns 1280 x 720 default.
    const auto unknown = dish::ui::clampedPlayWindowSize(0, 0, 0, 0);
    CHECK(unknown.width == 1280);
    CHECK(unknown.height == 720);

    // Restored saved size: kept within work area, shrunk if display is smaller, floored at 480x270.
    const auto restored = dish::ui::clampedPlayWindowSize(1440, 810, 1920, 1080);
    CHECK(restored.width == 1440);
    CHECK(restored.height == 810);

    const auto shrunk = dish::ui::clampedPlayWindowSize(2560, 1440, 1366, 768);
    CHECK(shrunk.width == 1366);
    CHECK(shrunk.height == 768);

    const auto floored = dish::ui::clampedPlayWindowSize(320, 180, 1920, 1080);
    CHECK(floored.width == 480);
    CHECK(floored.height == 270);
}

TEST_CASE("D-94 UiPreferenceStore persists Play window size only (never coordinates)",
          "[screen][d94][ui-prefs]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("play-win.ini"));
    {
        dish::source::UiPreferenceStore store(
            std::make_unique<QSettings>(ini, QSettings::IniFormat));
        CHECK(store.playWindowWidth() == 0);
        CHECK(store.playWindowHeight() == 0);

        store.setPlayWindowSize(1400, 788);
        CHECK(store.playWindowWidth() == 1400);
        CHECK(store.playWindowHeight() == 788);

        // Undersized clamps to 480 x 270 floor.
        store.setPlayWindowSize(300, 150);
        CHECK(store.playWindowWidth() == 480);
        CHECK(store.playWindowHeight() == 270);

        // Save final size to check reopen.
        store.setPlayWindowSize(1320, 742);
    }

    QSettings raw(ini, QSettings::IniFormat);
    CHECK(raw.value(QLatin1String(dish::source::UiPreferenceStore::kKeyPlayWindowWidth)).toInt() ==
          1320);
    CHECK(raw.value(QLatin1String(dish::source::UiPreferenceStore::kKeyPlayWindowHeight)).toInt() ==
          742);
    // No coordinate keys are ever written (D-85 Wayland rule).
    for (const QString& key : raw.allKeys()) {
        CHECK_FALSE(key.contains(QStringLiteral("_x")));
        CHECK_FALSE(key.contains(QStringLiteral("_y")));
    }

    dish::source::UiPreferenceStore reopened(
        std::make_unique<QSettings>(ini, QSettings::IniFormat));
    CHECK(reopened.playWindowWidth() == 1320);
    CHECK(reopened.playWindowHeight() == 742);
}

TEST_CASE("D-94 PlayPill pure decision table: priority, sound actions, and auto-hide rules",
          "[screen][d94][pill]") {
    // 1. Exact priority ladder: Starting > StoppedResponding > ScreenNotAvailable > Closing >
    //    StillRunning > CouldNotPlaySound > SoundOff > Idle.
    {
        PlayPillInputs in;
        in.hasFirstFrame = false;
        in.viewerStalled = true;
        in.cannotCapture = true;
        in.closingApp = true;
        in.stillRunningTransient = true;
        in.soundFailedTransient = true;
        in.soundOffTransient = true;
        CHECK(playPillStatusFor(in) == PlayPillStatus::Starting);

        in.hasFirstFrame = true;
        in.appStarting = true;
        CHECK(playPillStatusFor(in) == PlayPillStatus::Starting);

        in.appStarting = false;
        CHECK(playPillStatusFor(in) == PlayPillStatus::StoppedResponding);

        in.viewerStalled = false;
        CHECK(playPillStatusFor(in) == PlayPillStatus::ScreenNotAvailable);

        in.cannotCapture = false;
        CHECK(playPillStatusFor(in) == PlayPillStatus::Closing);

        in.closingApp = false;
        CHECK(playPillStatusFor(in) == PlayPillStatus::StillRunning);

        in.stillRunningTransient = false;
        CHECK(playPillStatusFor(in) == PlayPillStatus::CouldNotPlaySound);

        in.soundFailedTransient = false;
        CHECK(playPillStatusFor(in) == PlayPillStatus::SoundOff);

        in.soundOffTransient = false;
        CHECK(playPillStatusFor(in) == PlayPillStatus::Idle);
    }

    // 2. D-96 zero-chrome-at-rest: hides when Idle unless overlay is explicitly open
    //    AND held by hover/focus/confirm/screenReader/activity; passive mouse movement
    //    alone (`recentActivity` without `overlayOpen`) NEVER reveals chrome.
    {
        PlayPillInputs idle;
        idle.hasFirstFrame = true;
        const auto hidden = derivePlayPillState(idle);
        CHECK_FALSE(hidden.hasStatus);
        CHECK_FALSE(hidden.visible);

        PlayPillInputs passiveHover = idle;
        passiveHover.recentActivity = true;
        CHECK_FALSE(derivePlayPillState(passiveHover).visible);

        for (auto flag :
             {&PlayPillInputs::hovered, &PlayPillInputs::focused, &PlayPillInputs::confirmOpen,
              &PlayPillInputs::screenReaderActive, &PlayPillInputs::recentActivity}) {
            PlayPillInputs held = idle;
            held.overlayOpen = true;
            held.*flag = true;
            CHECK(derivePlayPillState(held).visible);
        }

        PlayPillInputs withStatus = idle;
        withStatus.soundOffTransient = true;
        const auto st = derivePlayPillState(withStatus);
        CHECK(st.hasStatus);
        CHECK(st.visible);
    }

    // 3. D-96 command overlay sound action: Mute when playing here, Unmute when muted locally,
    //    SoundWithScreen when off on PC, SoundHere when on another device, SoundNotSupported
    //    when PC cannot give sound.
    {
        ScreenSnapshot s;
        s.hostSoundKnown = true;
        s.hostSoundSupported = true;
        s.videoOn = PlaceOn::Self;
        s.audioOn = PlaceOn::Self;
        s.audioRoute = AudioRoute::Picture;
        CHECK(playPillSoundActionFor(s, false) == PlayPillSoundAction::Mute);

        s.audioOn = PlaceOn::None;
        s.audioRoute = AudioRoute::Off;
        CHECK(playPillSoundActionFor(s, false) == PlayPillSoundAction::SoundWithScreen);
        CHECK(playPillSoundActionFor(s, true) == PlayPillSoundAction::Unmute);

        s.audioOn = PlaceOn::Other;
        s.audioRoute = AudioRoute::Device;
        CHECK(playPillSoundActionFor(s, false) == PlayPillSoundAction::SoundHere);

        s.hostSoundSupported = false;
        CHECK(playPillSoundActionFor(s, false) == PlayPillSoundAction::SoundNotSupported);
    }
}

TEST_CASE("D-94 KeepAwake: 10-minute still-picture display lapse, minimize suspends, sound alone "
          "never holds display",
          "[screen][d94][wake]") {
    using namespace dish::reducer;
    constexpr std::int64_t kStart = 1'000'000LL;
    constexpr std::int64_t kTenMin = kScreenPictureStillLapseMs;

    // Visible Play window with recent frame holds SystemAndDisplay even when KeepAwakeMode::Off.
    CHECK(screenPictureAwakeAt(true, true, kStart, kStart));
    CHECK(screenPictureAwakeAt(true, true, kStart, kStart + kTenMin - 1));
    KeepAwakePreferences offPrefs;
    offPrefs.mode = KeepAwakeMode::Off;
    offPrefs.keepDisplayAwake = false;
    CHECK(deriveKeepAwakeReach(offPrefs, 0, false, true) == KeepAwakeReach::SystemAndDisplay);

    // At 10 minutes with no new frame, display hold lapses until a fresh frame arrives.
    CHECK_FALSE(screenPictureAwakeAt(true, true, kStart, kStart + kTenMin));
    CHECK(deriveKeepAwakeReach(offPrefs, 0, false, false) == KeepAwakeReach::None);
    CHECK(screenPictureAwakeAt(true, true, kStart + kTenMin, kStart + kTenMin + 100));

    // Minimizing Play window (surfaceVisible=false) suspends display wake immediately.
    CHECK_FALSE(screenPictureAwakeAt(true, false, kStart, kStart + 100));

    // Sound alone (showingPicture=false) never holds display awake.
    CHECK_FALSE(screenPictureAwakeAt(false, true, kStart, kStart + 100));
}

TEST_CASE("D-94 ThemeBridge always-dark PlayPill palette and TokensBridge Play window/a11y tokens",
          "[screen][d94][chrome]") {
    using namespace dish::ui;
    const dish::test::ScopedThemeState restoreTheme;

    dish::chrome::ThemeBridge theme;
    // Even in Light mode, Play overlay & telemetry HUD stay in Dish's dark-cinema palette.
    setActiveAppearance(Appearance::Light, false);
    CHECK(theme.playPillSurface() == QColor::fromRgba(DishTokens::kDarkComponents.playPillSurface));
    CHECK(theme.playPillText() == QColor::fromRgba(DishTokens::kDarkComponents.playPillText));
    CHECK(theme.playPillMuted() == QColor::fromRgba(DishTokens::kDarkComponents.playPillMuted));
    CHECK(theme.playPillBorder() == QColor::fromRgba(DishTokens::kDarkComponents.playPillBorder));
    CHECK(theme.playTelemetrySurface().alpha() > 0);
    CHECK(theme.playOverlayScrim().alpha() > 0);

    // Under Linux High Contrast (D-47), PlayPill muted text steps to dark High-Contrast token.
    setActiveAppearance(Appearance::Light, true);
    CHECK(theme.playPillMuted() ==
          QColor::fromRgba(DishTokens::kDarkHighContrastComponents.playPillMuted));

    dish::chrome::TokensBridge tokens;
    CHECK(tokens.playWindowDefaultWidth() == 1280);
    CHECK(tokens.playWindowDefaultHeight() == 720);
    CHECK(tokens.playWindowMinWidth() == 480);
    CHECK(tokens.playWindowMinHeight() == 270);

    int srSignals = 0;
    QObject::connect(&tokens, &dish::chrome::TokensBridge::screenReaderActiveChanged,
                     [&] { ++srSignals; });
    tokens.applyPortalSetting(QStringLiteral("org.gnome.desktop.a11y.applications"),
                              QStringLiteral("screen-reader-enabled"), QVariant(true));
    CHECK(tokens.screenReaderActive());
    CHECK(srSignals >= 1);
    tokens.applyPortalSetting(QStringLiteral("org.gnome.desktop.a11y.applications"),
                              QStringLiteral("screen-reader-enabled"), QVariant(false));
    if (!QAccessible::isActive()) { CHECK_FALSE(tokens.screenReaderActive()); }
}

TEST_CASE("D-94 Linux SNI tray exposes Sound on <PC> and Stop playing the sound for sound alone",
          "[screen][d94][tray]") {
    using namespace dish::reducer;
    using namespace dish::source;

    StatusNotifierTrayIcon tray;

    // Helper: collect visible menu labels from root menu layout.
    auto menuLabels = [&tray]() -> QStringList {
        const DbusMenuLayoutItem layout = tray.menuLayout(0, 1, {});
        QStringList labels;
        for (const auto& child : layout.children) {
            if (child.properties.contains(QStringLiteral("label"))) {
                labels << child.properties.value(QStringLiteral("label")).toString();
            }
        }
        return labels;
    };

    // Baseline idle: no sound rows.
    const TrayPresentation idlePres = deriveTrayPresentation(true, 0, 1, 0, false);
    tray.setPresentation(idlePres);
    const QStringList idleLabels = menuLabels();
    CHECK_FALSE(idleLabels.contains(QStringLiteral("Stop playing the sound")));
    for (const QString& lbl : idleLabels) {
        CHECK_FALSE(lbl.startsWith(QStringLiteral("Sound on ")));
    }

    // Sound alone on "Den PC": status row + Stop playing the sound appear, menu revision bumps.
    const uint revBefore = tray.menuRevision();
    const TrayPresentation soundPres = deriveTrayPresentation(
        false, 0, 1, 0, false, MicIndicatorState::Hidden, std::string("Den PC"));
    tray.setPresentation(soundPres);
    CHECK(tray.menuRevision() == revBefore + 1U);
    CHECK(tray.toolTip().description == QStringLiteral("Sound on Den PC"));

    const DbusMenuLayoutItem soundLayout = tray.menuLayout(0, 1, {});
    int soundStatusId = -1;
    int stopSoundId = -1;
    for (const auto& child : soundLayout.children) {
        const QString lbl = child.properties.value(QStringLiteral("label")).toString();
        if (lbl == QStringLiteral("Sound on Den PC")) {
            soundStatusId = child.id;
            CHECK_FALSE(child.properties.value(QStringLiteral("enabled")).toBool());
        }
        if (lbl == QStringLiteral("Stop playing the sound")) {
            stopSoundId = child.id;
            CHECK(child.properties.value(QStringLiteral("enabled")).toBool());
        }
    }
    REQUIRE(soundStatusId >= 0);
    REQUIRE(stopSoundId >= 0);

    // Activating "Stop playing the sound" emits stopScreenSoundRequested.
    int stopSoundCalls = 0;
    QObject::connect(&tray, &TrayIcon::stopScreenSoundRequested, [&] { ++stopSoundCalls; });
    tray.handleMenuEvent(stopSoundId, QStringLiteral("clicked"));
    QCoreApplication::processEvents();
    CHECK(stopSoundCalls == 1);

    // BackgroundCoordinator forwards the signal and publishes BackgroundPortal status when hidden.
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    dish::source::BackgroundPreferenceStore prefs(
        std::make_unique<QSettings>(dir.filePath(QStringLiteral("bg.ini")), QSettings::IniFormat));
    FakePortal portal;
    const dish::composer::BackgroundCopy bgCopy{
        &dish::ui::DesktopShellCopy::backgroundAutostartReason,
        &dish::ui::DesktopShellCopy::backgroundPortalStatus,
        &dish::ui::DesktopShellCopy::backgroundStillRunningNotice};
    dish::composer::BackgroundCoordinator coord(&prefs, &tray, nullptr, nullptr, &portal, bgCopy);
    int coordStops = 0;
    QObject::connect(&coord, &dish::composer::BackgroundCoordinator::stopScreenSoundRequested,
                     [&] { ++coordStops; });
    tray.handleMenuEvent(stopSoundId, QStringLiteral("clicked"));
    QCoreApplication::processEvents();
    CHECK(coordStops == 1);

    coord.updateBackgroundStatus(soundPres);
    CHECK(portal.lastStatus == QStringLiteral("Sound on Den PC"));

    // Clearing soundAlonePcName removes both items cleanly.
    tray.setPresentation(idlePres);
    const QStringList afterLabels = menuLabels();
    CHECK_FALSE(afterLabels.contains(QStringLiteral("Stop playing the sound")));
    CHECK_FALSE(afterLabels.contains(QStringLiteral("Sound on Den PC")));
}

TEST_CASE("D-94 ScreenSessionManager lifecycle: open, raise, minimize-wake, close, sound-alone, "
          "ended-out-of-sight, and quit",
          "[screen][d94][lifecycle]") {
    REQUIRE(sodium_init() >= 0);
    dish::test::ManagerRig rig;
    REQUIRE(rig.listener.listening());
    QUdpSocket mediaSink;
    REQUIRE(mediaSink.bind(QHostAddress::LocalHost, 0));
    const int mediaPort = static_cast<int>(mediaSink.localPort());
    rig.server.name = QStringLiteral("Den PC");

    std::mutex mu;
    QString currentApp = QStringLiteral("steamBigPicture");
    QString videoOn = QStringLiteral("none");
    QString audioOn = QStringLiteral("none");
    QString audioRoute = QStringLiteral("picture");
    QString viewerTag;
    std::uint32_t streamId = 100U;
    std::uint32_t epoch = 1U;
    std::optional<QJsonObject> pendingEnded;
    std::vector<QJsonObject> screenWrites;
    std::atomic<int> screenGetCount{0};

    auto makeScreenStateJson = [&]() -> QJsonObject {
        QJsonArray apps;
        apps.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("desktop")},
                                {QStringLiteral("kind"), QStringLiteral("desktop")},
                                {QStringLiteral("name"), QStringLiteral("Desktop")},
                                {QStringLiteral("running"), true}});
        apps.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("steamBigPicture")},
                                {QStringLiteral("kind"), QStringLiteral("steamBigPicture")},
                                {QStringLiteral("name"), QStringLiteral("Steam Big Picture")},
                                {QStringLiteral("running"), true}});
        QJsonObject state{
            {QStringLiteral("epoch"), static_cast<qint64>(epoch)},
            {QStringLiteral("apps"), apps},
            {QStringLiteral("app"),
             QJsonObject{{QStringLiteral("id"), currentApp},
                         {QStringLiteral("state"), QStringLiteral("running")}}},
            {QStringLiteral("video"), QJsonObject{{QStringLiteral("on"), videoOn}}},
            {QStringLiteral("audio"),
             QJsonObject{{QStringLiteral("on"), audioOn}, {QStringLiteral("route"), audioRoute}}},
        };
        if ((videoOn == QLatin1String("self") || audioOn == QLatin1String("self")) &&
            !viewerTag.isEmpty()) {
            QJsonObject stream{
                {QStringLiteral("id"), static_cast<qint64>(streamId)},
                {QStringLiteral("port"), mediaPort},
                {QStringLiteral("salt"), QStringLiteral("a0a1a2a3a4a5a6a7a8a9aaabacadaeaf")},
                {QStringLiteral("viewerTag"), viewerTag},
                {QStringLiteral("aead"), QStringLiteral("chacha20poly1305")},
                {QStringLiteral("reportEveryFrames"), 1},
                {QStringLiteral("maxFrameBytes"), 2097152},
            };
            if (videoOn == QLatin1String("self")) {
                stream.insert(QStringLiteral("video"),
                              QJsonObject{{QStringLiteral("codec"), QStringLiteral("h264")},
                                          {QStringLiteral("width"), 1920},
                                          {QStringLiteral("height"), 1080},
                                          {QStringLiteral("fps"), 60}});
            }
            if (audioOn == QLatin1String("self")) {
                stream.insert(QStringLiteral("audio"),
                              QJsonObject{{QStringLiteral("codec"), QStringLiteral("opus")},
                                          {QStringLiteral("channels"), 2},
                                          {QStringLiteral("sampleRate"), 48000},
                                          {QStringLiteral("frameUs"), 5000}});
            }
            state.insert(QStringLiteral("stream"), stream);
        }
        if (pendingEnded.has_value()) { state.insert(QStringLiteral("ended"), *pendingEnded); }
        return state;
    };

    rig.listener.respond = [&](const dish::test::SeenRequest& r) -> dish::test::PairingAnswer {
        std::lock_guard<std::mutex> lock(mu);
        if (r.path == QStringLiteral("/api/pair")) {
            return {200, QJsonObject{{QStringLiteral("ok"), true},
                                     {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
        }
        if (r.path == QStringLiteral("/api/server/capabilities")) {
            return {200, QJsonObject{{QStringLiteral("protocolVersion"), 6},
                                     {QStringLiteral("host"),
                                      QJsonObject{
                                          {QStringLiteral("screen"),
                                           QJsonObject{{QStringLiteral("supported"), true},
                                                       {QStringLiteral("available"), true}}},
                                          {QStringLiteral("sound"),
                                           QJsonObject{{QStringLiteral("supported"), true},
                                                       {QStringLiteral("available"), true}}},
                                      }}}};
        }
        if (r.path == QStringLiteral("/api/screen")) {
            if (r.method == QStringLiteral("GET")) {
                screenGetCount.fetch_add(1, std::memory_order_relaxed);
            }
            if (r.method == QStringLiteral("POST")) {
                screenWrites.push_back(r.body);
                ++epoch;
                if (r.body.contains(QStringLiteral("app"))) {
                    currentApp = r.body.value(QStringLiteral("app")).toString();
                }
                if (r.body.contains(QStringLiteral("viewer"))) {
                    const QString saltHex = r.body.value(QStringLiteral("viewer"))
                                                .toObject()
                                                .value(QStringLiteral("salt"))
                                                .toString();
                    const auto saltBytes = dish::util::fromHex(saltHex.toStdString());
                    if (saltBytes.has_value() && saltBytes->size() == kViewerSaltBytes) {
                        ViewerSalt salt{};
                        std::copy(saltBytes->begin(), saltBytes->end(), salt.begin());
                        viewerTag = QString::fromStdString(ViewerIdentity(salt).tagHex());
                    }
                }
                if (r.body.contains(QStringLiteral("video"))) {
                    const QString v = r.body.value(QStringLiteral("video")).toString();
                    if (v == QLatin1String("self")) {
                        videoOn = QStringLiteral("self");
                        audioOn = QStringLiteral("self");
                        audioRoute = QStringLiteral("picture");
                        ++streamId;
                    } else if (v == QLatin1String("none")) {
                        videoOn = QStringLiteral("none");
                        if (audioRoute == QLatin1String("picture")) {
                            audioOn = QStringLiteral("none");
                        }
                    }
                }
                if (r.body.contains(QStringLiteral("audio"))) {
                    const QString a = r.body.value(QStringLiteral("audio")).toString();
                    if (a == QLatin1String("self")) {
                        audioOn = QStringLiteral("self");
                        audioRoute = QStringLiteral("device");
                        ++streamId;
                    } else if (a == QLatin1String("none")) {
                        audioOn = QStringLiteral("none");
                        audioRoute = QStringLiteral("none");
                    } else if (a == QLatin1String("picture")) {
                        audioRoute = QStringLiteral("picture");
                        audioOn = videoOn;
                    }
                }
            }
            return {200, makeScreenStateJson()};
        }
        // Session PUT grants hostFeatures.screen.
        return {200, QJsonObject{
                         {QStringLiteral("connectionId"), QStringLiteral("c-1")},
                         {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
                         {QStringLiteral("sessionSalt"), dish::test::nextFixtureSessionSalt()},
                         {QStringLiteral("epoch"), 1},
                         {QStringLiteral("protocolVersion"), 6},
                         {QStringLiteral("hostFeatures"),
                          QJsonObject{{QStringLiteral("screen"),
                                       QJsonObject{{QStringLiteral("granted"), true}}}}},
                     }};
    };

    dish::source::DishNotifications notifications;
    std::vector<QString> postedToasts;
    QObject::connect(
        &notifications, &dish::source::DishNotifications::notificationPosted,
        [&](const dish::models::DishNotification& n) { postedToasts.push_back(n.message); });

    dish::composer::MultiStreamController mgr(rig.wifi.get(), nullptr);
    dish::qml::PlayViewModel ui(&mgr, &notifications);
    mgr.setHeadlessAudioForTest(true);
    int raiseRequests = 0;
    QObject::connect(&mgr, &dish::composer::MultiStreamController::raisePlayWindowRequested,
                     [&] { ++raiseRequests; });

    // Pair and connect the live Protocol 6 Satellite PC.
    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    REQUIRE(dish::test::spinFor(
        [&] {
            auto* conn = rig.wifi->get(rig.server.id());
            return conn != nullptr && conn->state() == dish::net::SessionState::Live &&
                   conn->screenGrant().granted;
        },
        8000));
    const QString pcId = rig.server.id();

    // 1. Background sound alone ("Sound here" while picture is nowhere):
    //    - Sets soundAlonePcName to "Den PC" for Linux SNI tray
    //    - NEVER inhibits display sleep (screenPictureAwake stays false)
    //    - stopSoundAlone() clears soundAlonePcName and sends {"audio":"none"}
    mgr.setSoundRoute(pcId, QStringLiteral("self"));
    REQUIRE(dish::test::spinFor(
        [&] { return mgr.soundAlonePcName().value() == std::string("Den PC"); }, 5000));
    CHECK_FALSE(mgr.playSurfaceOpen());
    CHECK_FALSE(mgr.screenPictureAwake().value());

    mgr.stopSoundAlone();
    CHECK(mgr.soundAlonePcName().value().empty());
    REQUIRE(dish::test::spinFor(
        [&] {
            bool wroteStop = false;
            {
                std::lock_guard<std::mutex> lock(mu);
                wroteStop = !screenWrites.empty() &&
                            screenWrites.back().value(QStringLiteral("audio")).toString() ==
                                QStringLiteral("none") &&
                            !screenWrites.back().contains(QStringLiteral("video"));
            }
            return wroteStop &&
                   ui.screenSectionFor(pcId).value(QStringLiteral("currentSound")).toString() ==
                       QStringLiteral("none");
        },
        5000));

    // 2. Ended out of sight: hide main window, receive sound ending -> queued quietly (0 toasts),
    //    then return main window to view -> exactly 1 Tier 4 toast ("Another device took the
    //    sound").
    mgr.setMainWindowVisible(false);
    postedToasts.clear();
    const int getsBefore = screenGetCount.load(std::memory_order_relaxed);
    std::uint32_t endedEpoch = 0;
    {
        std::lock_guard<std::mutex> lock(mu);
        ++epoch;
        endedEpoch = epoch;
        pendingEnded = QJsonObject{{QStringLiteral("what"), QStringLiteral("sound")},
                                   {QStringLiteral("reason"), QStringLiteral("takenOver")},
                                   {QStringLiteral("epoch"), static_cast<qint64>(epoch)}};
    }
    emit rig.wifi->screenEpochChanged(pcId, endedEpoch);
    REQUIRE(dish::test::spinFor(
        [&] {
            const auto* conn = rig.wifi->get(pcId);
            return screenGetCount.load(std::memory_order_relaxed) > getsBefore && conn != nullptr &&
                   conn->clientScreenEpoch() == endedEpoch;
        },
        5000));
    CHECK(postedToasts.empty());

    mgr.setMainWindowVisible(true);
    REQUIRE(postedToasts.size() == 1U);
    CHECK(postedToasts[0] == QStringLiteral("Another device took the sound"));
    {
        std::lock_guard<std::mutex> lock(mu);
        pendingEnded.reset();
    }

    // 3. Dedicated Play window lifecycle (requires LGPL H.264 SW decoder on host).
    if (mgr.videoCapabilities().supports(VideoCodecId::H264)) {
        mgr.playApp(pcId, QStringLiteral("steamBigPicture"));
        REQUIRE(dish::test::spinFor([&] { return mgr.playSurfaceOpen(); }, 5000));
        CHECK(mgr.soundAlonePcName().value().empty());

        const QVariantMap ws = ui.playWindowState();
        CHECK(ws.value(QStringLiteral("open")).toBool());
        CHECK(ws.value(QStringLiteral("pcLabel")).toString() == QStringLiteral("Den PC"));
        CHECK(ws.value(QStringLiteral("title")).toString() ==
              QStringLiteral("Steam Big Picture · Den PC"));
        CHECK(ws.value(QStringLiteral("showCloseApp")).toBool());
        CHECK(ws.value(QStringLiteral("pillSoundAction")).toString() == QStringLiteral("mute"));

        // A34 card projection on Home while Play window is open.
        const QVariantList cards = ui.playCards();
        REQUIRE(cards.size() == 1);
        const QVariantMap card = cards[0].toMap();
        CHECK(card.value(QStringLiteral("statusText")).toString() ==
              QStringLiteral("Showing here"));
        CHECK(card.value(QStringLiteral("showingHere")).toBool());
        CHECK_FALSE(card.value(QStringLiteral("canShowHere")).toBool());
        CHECK(card.value(QStringLiteral("showStop")).toBool());
        CHECK_FALSE(card.value(QStringLiteral("showSoundHere")).toBool());

        // Visible Play window acquires display wake hold; minimizing suspends it while keeping
        // picture alive; restoring re-acquires it.
        mgr.setPlaySurfaceVisible(true);
        CHECK(mgr.screenPictureAwake().value());
        mgr.setPlaySurfaceVisible(false);
        CHECK(mgr.playSurfaceOpen());
        CHECK_FALSE(mgr.screenPictureAwake().value());
        mgr.setPlaySurfaceVisible(true);
        CHECK(mgr.screenPictureAwake().value());

        // Clicking another tile while already showing here switches app in place AND raises Play
        // window.
        mgr.playApp(pcId, QStringLiteral("desktop"));
        CHECK(raiseRequests == 1);
        mgr.showScreenHere(pcId);
        CHECK(raiseRequests == 2);

        // Close Play window (leavePlaySurface) -> immediately closes Play window, releases display
        // wake, and sends sparse POST /api/screen {"video":"none"}.
        mgr.leavePlaySurface();
        CHECK_FALSE(mgr.playSurfaceOpen());
        CHECK_FALSE(mgr.screenPictureAwake().value());
        REQUIRE(dish::test::spinFor(
            [&] {
                bool wroteStop = false;
                {
                    std::lock_guard<std::mutex> lock(mu);
                    wroteStop = !screenWrites.empty() &&
                                screenWrites.back().value(QStringLiteral("video")).toString() ==
                                    QStringLiteral("none") &&
                                !screenWrites.back().contains(QStringLiteral("audio"));
                }
                return wroteStop &&
                       ui.screenSectionFor(pcId)
                               .value(QStringLiteral("currentShowOn"))
                               .toString() == QStringLiteral("none") &&
                       !ui.playCards().isEmpty() &&
                       !ui.playCards()[0].toMap().value(QStringLiteral("showingHere")).toBool();
            },
            5000));

        // Re-open picture and verify shutdown() (Quit Dish) stops it cleanly and invokes callback.
        mgr.showScreenHere(pcId);
        REQUIRE(dish::test::spinFor([&] { return mgr.playSurfaceOpen(); }, 5000));
        bool quitDone = false;
        const bool dispatched = mgr.shutdown([&] { quitDone = true; });
        CHECK(dispatched);
        CHECK_FALSE(mgr.playSurfaceOpen());
        REQUIRE(dish::test::spinFor([&] { return quitDone; }, 5000));

        // Regression: destroying MultiStreamController directly while a stream,
        // picture wake hold, and sleep-resume wait are active (without calling
        // shutdown() explicitly) must complete cleanly with zero UBSan/ASan UB.
        mgr.showScreenHere(pcId);
        REQUIRE(dish::test::spinFor([&] { return mgr.playSurfaceOpen(); }, 5000));
        mgr.setPlaySurfaceVisible(true);
        CHECK(mgr.screenPictureAwake().value());
        mgr.enterSleepResumeWaitForTest(pcId, QStringLiteral("desktop"));
    }

    rig.wifi->disconnect(pcId);
}

TEST_CASE("D-96 static invariants: ScreenPlayWindow, PlayCommandOverlay, PlayStatusBanner, "
          "PlayTelemetryHud, Main, and Flatpak manifests",
          "[screen][d94][d96][architecture]") {
    const QString playWin = readRepoFile(QStringLiteral("src/qml/ScreenPlayWindow.qml"));
    CHECK(playWin.contains(QStringLiteral("SPDX-License-Identifier: LGPL-3.0-or-later")));
    CHECK(playWin.contains(QStringLiteral("Window.FullScreen")));
    CHECK(playWin.contains(QStringLiteral("Window.Minimized")));
    CHECK(playWin.contains(
        QStringLiteral("App.play.setPlaySurfaceVisible(playWindow.playSurfaceVisible)")));
    CHECK(playWin.contains(QStringLiteral("App.play.leavePlaySurface()")));
    CHECK(playWin.contains(QStringLiteral("App.play.savePlayWindowSize(")));
    CHECK(playWin.contains(QStringLiteral("PlaySurfaceHost {")));
    CHECK(playWin.contains(QStringLiteral("sequence: \"Ctrl+W\"")));
    CHECK(playWin.contains(QStringLiteral("sequence: \"Ctrl+Q\"")));
    CHECK(playWin.contains(QStringLiteral("onQuitDishRequested")) == false);
    CHECK(playWin.contains(QStringLiteral("signal quitDishRequested()")));

    const QString playHost = readRepoFile(QStringLiteral("src/qml/PlaySurfaceHost.qml"));
    CHECK(playHost.contains(QStringLiteral("SPDX-License-Identifier: LGPL-3.0-or-later")));
    CHECK(playHost.contains(QStringLiteral("Qt.Key_F11")));
    CHECK(playHost.contains(QStringLiteral("Qt.Key_Escape")));
    CHECK(playHost.contains(QStringLiteral("App.play.overlay.handleBack(")));
    CHECK(playHost.contains(QStringLiteral("App.play.forceCloseScreenApp(")));

    // Legacy PlayPill.qml is superseded by D-96 PlayCommandOverlay / PlayStatusBanner /
    // PlayTelemetryHud.
    CHECK_FALSE(QFile::exists(QStringLiteral(DISH_REPO_ROOT "/src/qml/PlayPill.qml")));

    const QString overlay = readRepoFile(QStringLiteral("src/qml/PlayCommandOverlay.qml")) +
                            readRepoFile(QStringLiteral("src/qml/PlayOverlayControlsBar.qml"));
    CHECK(overlay.contains(QStringLiteral("SPDX-License-Identifier: LGPL-3.0-or-later")));
    CHECK(overlay.contains(QStringLiteral("autoHideIntervalMs: 4000")));
    CHECK(overlay.contains(QStringLiteral("\"Resume\"")));
    CHECK(overlay.contains(QStringLiteral("\"Video stream\"")));
    CHECK(overlay.contains(QStringLiteral("\"Leave stream\"")));
    CHECK(overlay.contains(QStringLiteral("\"Close app\"")));
    CHECK(overlay.contains(QStringLiteral("\"Force close\"")));
    CHECK(overlay.contains(QStringLiteral("\"Telemetry\"")));
    CHECK(overlay.contains(QStringLiteral("\"Full screen\"")));
    CHECK(overlay.contains(QStringLiteral("\"Exit full screen\"")));

    const QString banner = readRepoFile(QStringLiteral("src/qml/PlayStatusBanner.qml"));
    CHECK(banner.contains(QStringLiteral("SPDX-License-Identifier: LGPL-3.0-or-later")));
    CHECK(banner.contains(QStringLiteral("qsTr(\"%1 is still running.\")")));
    CHECK(banner.contains(QStringLiteral("qsTr(\"Force close\")")));

    const QString hud = readRepoFile(QStringLiteral("src/qml/PlayTelemetryHud.qml"));
    CHECK(hud.contains(QStringLiteral("SPDX-License-Identifier: LGPL-3.0-or-later")));
    CHECK(hud.contains(QStringLiteral("enabled: false")));
    CHECK(hud.contains(QStringLiteral("activeFocusOnTab: false")));

    const QString mainQml = readRepoFile(QStringLiteral("src/qml/Main.qml"));
    CHECK(mainQml.contains(QStringLiteral("ScreenPlayWindow {")));
    CHECK(mainQml.contains(QStringLiteral("PlaySurfaceHost {")));
    CHECK(mainQml.contains(QStringLiteral("App.prepareQuit()")));
    CHECK(mainQml.contains(QStringLiteral("App.play.singleWindowPlay")));

    for (const QString& manifestPath :
         {QStringLiteral("packaging/flatpak/com.tinkernorth.Dish.yml"),
          QStringLiteral("packaging/flatpak/flathub/com.tinkernorth.Dish.yml")}) {
        const QString yml = readRepoFile(manifestPath);
        INFO("manifest: " << manifestPath.toStdString());
        CHECK(yml.contains(QStringLiteral("--own-name=org.mpris.MediaPlayer2.dish")));
        CHECK(yml.contains(QStringLiteral("--filesystem=xdg-run/pipewire-0")));
    }
}

TEST_CASE("ScreenSessionManager: dynamic keep transitions, coalesced first-frame latch, MPRIS "
          "stale Paused clear, forget cleanup, and cross-PC picture handoff",
          "[screen][d94][lifecycle][regression]") {
    REQUIRE(sodium_init() >= 0);
    dish::test::ManagerRig rig;
    REQUIRE(rig.listener.listening());
    QUdpSocket mediaSink;
    REQUIRE(mediaSink.bind(QHostAddress::LocalHost, 0));
    const int mediaPort = static_cast<int>(mediaSink.localPort());
    rig.server.name = QStringLiteral("Den PC");

    std::mutex mu;
    QString currentApp = QStringLiteral("desktop");
    bool hasApp = true;
    QString videoOn = QStringLiteral("none");
    QString videoTarget;
    QString videoName;
    QString audioOn = QStringLiteral("none");
    QString audioRoute = QStringLiteral("picture");
    QString viewerTag;
    std::uint32_t streamId = 200U;
    std::uint32_t epoch = 1U;
    std::vector<QJsonObject> screenWrites;

    auto makeState = [&]() -> QJsonObject {
        QJsonArray apps;
        apps.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("desktop")},
                                {QStringLiteral("kind"), QStringLiteral("desktop")},
                                {QStringLiteral("name"), QStringLiteral("Desktop")},
                                {QStringLiteral("running"), true}});
        QJsonObject videoObj{{QStringLiteral("on"), videoOn}};
        if (videoOn == QLatin1String("cast")) {
            videoObj.insert(QStringLiteral("target"), videoTarget);
            videoObj.insert(QStringLiteral("name"), videoName);
            videoObj.insert(QStringLiteral("sentBy"), QStringLiteral("self"));
        }
        QJsonObject state{
            {QStringLiteral("epoch"), static_cast<qint64>(epoch)},
            {QStringLiteral("apps"), apps},
            {QStringLiteral("video"), videoObj},
            {QStringLiteral("audio"),
             QJsonObject{{QStringLiteral("on"), audioOn}, {QStringLiteral("route"), audioRoute}}},
        };
        if (hasApp) {
            state.insert(QStringLiteral("app"),
                         QJsonObject{{QStringLiteral("id"), currentApp},
                                     {QStringLiteral("state"), QStringLiteral("running")}});
        }
        if ((videoOn == QLatin1String("self") || audioOn == QLatin1String("self")) &&
            !viewerTag.isEmpty()) {
            QJsonObject stream{
                {QStringLiteral("id"), static_cast<qint64>(streamId)},
                {QStringLiteral("port"), mediaPort},
                {QStringLiteral("salt"), QStringLiteral("b0b1b2b3b4b5b6b7b8b9babbbcbdbebf")},
                {QStringLiteral("viewerTag"), viewerTag},
                {QStringLiteral("aead"), QStringLiteral("chacha20poly1305")},
                {QStringLiteral("reportEveryFrames"), 1},
                {QStringLiteral("maxFrameBytes"), 2097152},
            };
            if (videoOn == QLatin1String("self")) {
                stream.insert(QStringLiteral("video"),
                              QJsonObject{{QStringLiteral("codec"), QStringLiteral("h264")},
                                          {QStringLiteral("width"), 1920},
                                          {QStringLiteral("height"), 1080},
                                          {QStringLiteral("fps"), 60}});
            }
            if (audioOn == QLatin1String("self")) {
                stream.insert(QStringLiteral("audio"),
                              QJsonObject{{QStringLiteral("codec"), QStringLiteral("opus")},
                                          {QStringLiteral("channels"), 2},
                                          {QStringLiteral("sampleRate"), 48000},
                                          {QStringLiteral("frameUs"), 5000}});
            }
            state.insert(QStringLiteral("stream"), stream);
        }
        return state;
    };

    rig.listener.respond = [&](const dish::test::SeenRequest& r) -> dish::test::PairingAnswer {
        std::lock_guard<std::mutex> lock(mu);
        if (r.path == QStringLiteral("/api/pair")) {
            return {200, QJsonObject{{QStringLiteral("ok"), true},
                                     {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
        }
        if (r.path == QStringLiteral("/api/server/capabilities")) {
            return {200, QJsonObject{{QStringLiteral("protocolVersion"), 6},
                                     {QStringLiteral("host"),
                                      QJsonObject{
                                          {QStringLiteral("screen"),
                                           QJsonObject{{QStringLiteral("supported"), true},
                                                       {QStringLiteral("available"), true}}},
                                          {QStringLiteral("sound"),
                                           QJsonObject{{QStringLiteral("supported"), true},
                                                       {QStringLiteral("available"), true}}},
                                      }}}};
        }
        if (r.path == QStringLiteral("/api/screen")) {
            if (r.method == QStringLiteral("POST")) {
                screenWrites.push_back(r.body);
                ++epoch;
                hasApp = true;
                if (r.body.contains(QStringLiteral("viewer"))) {
                    const QString saltHex = r.body.value(QStringLiteral("viewer"))
                                                .toObject()
                                                .value(QStringLiteral("salt"))
                                                .toString();
                    const auto saltBytes = dish::util::fromHex(saltHex.toStdString());
                    if (saltBytes.has_value() && saltBytes->size() == kViewerSaltBytes) {
                        ViewerSalt salt{};
                        std::copy(saltBytes->begin(), saltBytes->end(), salt.begin());
                        viewerTag = QString::fromStdString(ViewerIdentity(salt).tagHex());
                    }
                }
                const bool kept = r.body.contains(QStringLiteral("keep")) &&
                                  static_cast<std::uint32_t>(
                                      r.body.value(QStringLiteral("keep")).toInteger()) == streamId;
                if (r.body.contains(QStringLiteral("video"))) {
                    const QString v = r.body.value(QStringLiteral("video")).toString();
                    if (v == QLatin1String("self")) {
                        videoOn = QStringLiteral("self");
                        if (audioRoute == QLatin1String("picture") ||
                            audioRoute == QLatin1String("device")) {
                            audioOn = QStringLiteral("self");
                        }
                        if (!kept) { ++streamId; }
                    } else if (v.startsWith(QLatin1String("cast:"))) {
                        videoOn = QStringLiteral("cast");
                        videoTarget = v;
                        videoName = QStringLiteral("Living room TV");
                    } else if (v == QLatin1String("none")) {
                        videoOn = QStringLiteral("none");
                        if (audioRoute == QLatin1String("picture")) {
                            audioOn = QStringLiteral("none");
                        }
                    }
                }
                if (r.body.contains(QStringLiteral("audio"))) {
                    const QString a = r.body.value(QStringLiteral("audio")).toString();
                    if (a == QLatin1String("self")) {
                        audioOn = QStringLiteral("self");
                        audioRoute = QStringLiteral("device");
                        if (!kept && videoOn != QLatin1String("self")) { ++streamId; }
                    } else if (a == QLatin1String("none")) {
                        audioOn = QStringLiteral("none");
                        audioRoute = QStringLiteral("none");
                    } else if (a == QLatin1String("picture")) {
                        audioRoute = QStringLiteral("picture");
                        audioOn = videoOn;
                    }
                }
            }
            return {200, makeState()};
        }
        return {200, QJsonObject{
                         {QStringLiteral("connectionId"), QStringLiteral("c-2")},
                         {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
                         {QStringLiteral("sessionSalt"), dish::test::nextFixtureSessionSalt()},
                         {QStringLiteral("epoch"), 1},
                         {QStringLiteral("protocolVersion"), 6},
                         {QStringLiteral("hostFeatures"),
                          QJsonObject{{QStringLiteral("screen"),
                                       QJsonObject{{QStringLiteral("granted"), true}}}}},
                     }};
    };

    dish::source::DishNotifications notifications;
    dish::composer::MultiStreamController mgr(rig.wifi.get(), nullptr);
    dish::qml::PlayViewModel ui(&mgr, &notifications);
    mgr.setHeadlessAudioForTest(true);
    int stateChanges = 0;
    QObject::connect(&mgr, &dish::composer::MultiStreamController::stateChanged,
                     [&] { ++stateChanges; });

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    REQUIRE(dish::test::spinFor(
        [&] {
            auto* conn = rig.wifi->get(rig.server.id());
            return conn != nullptr && conn->state() == dish::net::SessionState::Live &&
                   conn->screenGrant().granted;
        },
        8000));
    const QString pcId = rig.server.id();

    if (mgr.videoCapabilities().supports(VideoCodecId::H264)) {
        // 1. Start sound-only -> upgrade via Show here: must omit `keep` so a
        //    fresh video-capable stream opens with decoder running.
        mgr.setSoundRoute(pcId, QStringLiteral("self"));
        REQUIRE(dish::test::spinFor(
            [&] { return mgr.activeAudioRunningForTest() && !mgr.activeVideoRunningForTest(); },
            5000));
        const std::uint32_t soundOnlyStreamId = mgr.activeStreamIdForTest();
        REQUIRE(soundOnlyStreamId > 0U);

        mgr.showScreenHere(pcId);
        REQUIRE(dish::test::spinFor(
            [&] { return mgr.playSurfaceOpen() && mgr.activeVideoRunningForTest(); }, 5000));
        const std::uint32_t videoStreamId = mgr.activeStreamIdForTest();
        CHECK(videoStreamId != soundOnlyStreamId);
        {
            std::lock_guard<std::mutex> lock(mu);
            REQUIRE_FALSE(screenWrites.empty());
            CHECK_FALSE(screenWrites.back().contains(QStringLiteral("keep")));
        }

        // 2. Coalesced eventfd first-frame latch: publishing 2 frames before
        //    the Qt event loop drains eventfd still emits stateChanged().
        CHECK_FALSE(ui.playWindowState().value(QStringLiteral("hasFirstFrame")).toBool());
        const int changesBeforeFrames = stateChanges;
        for (int f = 1; f <= 2; ++f) {
            VideoFrame& dst = mgr.frameExchange()->beginWrite();
            dst.frameId = static_cast<std::uint32_t>(f);
            dst.width = 16U;
            dst.height = 16U;
            dst.yStride = 16U;
            dst.uvStride = 16U;
            dst.yPlane.assign(256U, 0x80U);
            dst.uvPlane.assign(128U, 0x80U);
            mgr.frameExchange()->publishWrite(600U, 2U);
        }
        REQUIRE(dish::test::spinFor([&] { return stateChanges > changesBeforeFrames; }, 2000));
        CHECK(ui.playWindowState().value(QStringLiteral("hasFirstFrame")).toBool());

        // 3. Mute while keeping video stream: same streamId, audio stops cleanly.
        mgr.setSoundRoute(pcId, QStringLiteral("none"));
        REQUIRE(dish::test::spinFor(
            [&] { return mgr.activeVideoRunningForTest() && !mgr.activeAudioRunningForTest(); },
            5000));
        CHECK(mgr.activeStreamIdForTest() == videoStreamId);

        // 4. Restore "Sound with the screen" on muted video stream: same
        //    streamId, audio dynamically restarts.
        mgr.setSoundRoute(pcId, QStringLiteral("picture"));
        REQUIRE(dish::test::spinFor(
            [&] { return mgr.activeVideoRunningForTest() && mgr.activeAudioRunningForTest(); },
            5000));
        CHECK(mgr.activeStreamIdForTest() == videoStreamId);

        // 5. Move picture to Cast while holding sound here: same streamId,
        //    video decoder stops, sound-alone tray & MPRIS Playing remain active.
        mgr.setSoundRoute(pcId, QStringLiteral("self"));
        REQUIRE(dish::test::spinFor(
            [&] {
                bool routedToDevice = false;
                {
                    std::lock_guard<std::mutex> lock(mu);
                    routedToDevice = audioRoute == QLatin1String("device");
                }
                return routedToDevice &&
                       ui.screenSectionFor(pcId).value(QStringLiteral("currentSound")).toString() ==
                           QStringLiteral("self");
            },
            5000));
        mgr.showScreenOn(pcId, QStringLiteral("cast:tv1"));
        REQUIRE(dish::test::spinFor(
            [&] {
                return !mgr.activeVideoRunningForTest() && mgr.activeAudioRunningForTest() &&
                       mgr.soundAlonePcName().value() == std::string("Den PC");
            },
            5000));
        CHECK(mgr.activeStreamIdForTest() == videoStreamId);
        CHECK(mgr.mprisStateForTest() == MprisSoundState::Playing);

        // 6. Pause sound via MPRIS2 while picture is on Cast -> Paused, then
        //    PC stops streaming -> MPRIS2 must unregister (never stuck Paused).
        mgr.pauseMprisForTest();
        REQUIRE(dish::test::spinFor([&] { return !mgr.activeAudioRunningForTest(); }, 5000));
        CHECK(mgr.mprisStateForTest() == MprisSoundState::Paused);

        std::uint32_t stoppedEpoch = 0U;
        {
            std::lock_guard<std::mutex> lock(mu);
            ++epoch;
            stoppedEpoch = epoch;
            hasApp = false;
            videoOn = QStringLiteral("none");
            audioOn = QStringLiteral("none");
            audioRoute = QStringLiteral("picture");
        }
        emit rig.wifi->screenEpochChanged(pcId, stoppedEpoch);
        REQUIRE(dish::test::spinFor(
            [&] { return mgr.mprisStateForTest() == MprisSoundState::Unregistered; }, 5000));

        // 7. Re-open picture, then verify switching to a second PC sends
        //    {"video":"none"} to PC A, and forgetting PC A stops activeStream_.
        mgr.showScreenHere(pcId);
        REQUIRE(dish::test::spinFor([&] { return mgr.playSurfaceOpen(); }, 5000));

        const std::size_t writesBeforeSwitch = [&] {
            std::lock_guard<std::mutex> lock(mu);
            return screenWrites.size();
        }();
        // Ask a second PC for picture -> must release PC A's local picture
        // with {"video":"none"}.
        mgr.showScreenHere(QStringLiteral("other-pc-id"));
        REQUIRE(dish::test::spinFor(
            [&] {
                std::lock_guard<std::mutex> lock(mu);
                return screenWrites.size() > writesBeforeSwitch &&
                       screenWrites.back().value(QStringLiteral("video")).toString() ==
                           QStringLiteral("none");
            },
            5000));
        REQUIRE(dish::test::spinFor([&] { return !mgr.playSurfaceOpen(); }, 5000));

        // Re-open picture on PC A and forget PC A while streaming.
        mgr.showScreenHere(pcId);
        REQUIRE(dish::test::spinFor([&] { return mgr.playSurfaceOpen(); }, 5000));
        rig.wifi->forget(pcId);
        REQUIRE(dish::test::spinFor(
            [&] {
                return !mgr.playSurfaceOpen() && mgr.activeStreamIdForTest() == 0U &&
                       ui.playCards().isEmpty();
            },
            5000));
    }
}

TEST_CASE("WifiConnectionManager: asksForScreen omits screen after remembered notSupported",
          "[screen][grant][regression]") {
    REQUIRE(sodium_init() >= 0);
    dish::test::ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.server.name = QStringLiteral("Legacy GPU PC");

    std::mutex mu;
    int putCount = 0;
    bool secondPutAskedScreen = false;
    bool returnCaps = true;

    rig.listener.respond = [&](const dish::test::SeenRequest& r) -> dish::test::PairingAnswer {
        std::lock_guard<std::mutex> lock(mu);
        if (r.path == QStringLiteral("/api/pair")) {
            return {200, QJsonObject{{QStringLiteral("ok"), true},
                                     {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
        }
        if (r.path == QStringLiteral("/api/server/capabilities")) {
            if (!returnCaps) { return {503, QJsonObject{}}; }
            return {200, QJsonObject{
                             {QStringLiteral("protocolVersion"), 6},
                             {QStringLiteral("host"),
                              QJsonObject{{QStringLiteral("screen"),
                                           QJsonObject{{QStringLiteral("supported"), true},
                                                       {QStringLiteral("available"), false}}}}}}};
        }
        ++putCount;
        const bool asked = r.body.value(QStringLiteral("hostFeatures"))
                               .toArray()
                               .contains(QStringLiteral("screen"));
        if (putCount >= 2) { secondPutAskedScreen = asked; }
        QJsonObject resp{
            {QStringLiteral("connectionId"), QStringLiteral("c-ns")},
            {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
            {QStringLiteral("sessionSalt"), dish::test::nextFixtureSessionSalt()},
            {QStringLiteral("epoch"), 1},
            {QStringLiteral("protocolVersion"), 6},
        };
        if (asked) {
            resp.insert(QStringLiteral("hostFeatures"),
                        QJsonObject{{QStringLiteral("screen"),
                                     QJsonObject{{QStringLiteral("granted"), false},
                                                 {QStringLiteral("reason"),
                                                  QStringLiteral("notSupported")}}}});
        }
        return {200, resp};
    };

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    const QString pcId = rig.server.id();
    REQUIRE(dish::test::spinFor(
        [&] {
            const auto rem = rig.wifi->rememberedScreenGrant(pcId);
            return rem.has_value() && !rem->granted &&
                   rem->denyReason == std::optional<QString>(QStringLiteral("notSupported"));
        },
        8000));

    // Disconnect and reconnect while capabilities are unreachable: must NOT
    // ask for screen because remembered denyReason is "notSupported".
    {
        std::lock_guard<std::mutex> lock(mu);
        returnCaps = false;
        putCount = 1;
        secondPutAskedScreen = false;
    }
    rig.wifi->disconnect(pcId);
    rig.wifi->connectTo(rig.server, dish::net::ConnectIntent::UserInitiated);
    REQUIRE(dish::test::spinFor(
        [&] {
            std::lock_guard<std::mutex> lock(mu);
            return putCount >= 2;
        },
        8000));
    {
        std::lock_guard<std::mutex> lock(mu);
        CHECK_FALSE(secondPutAskedScreen);
    }
    rig.wifi->disconnect(pcId);
}
