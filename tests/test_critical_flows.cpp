// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// End-to-end C++ critical-flow tests for Thread B (D-96):
//   1. Pairing continuity: unpaired discovered PC stays out of persisted
//      pairings during reverse pairing, 1 Hz reversePairingRemainingSec ticks
//      down cleanly, wrong Path A PIN does not disturb Path B countdown/poll,
//      retries always mint a strictly distinct fresh 4-digit PIN,
//      abandonPairing() cleans up transient unpaired connections, and approval
//      flips hasPersistedPairing() true.
//   2. D-96 pure decisions: resolvePlayEscape 4-level precedence, 4-line
//      tabular formatTelemetryHud, derivePlayPillState zero-chrome-at-rest,
//      playPillSoundActionFor Mute/Unmute.
//   3. D-96 UiPreferenceStore play_telemetry_hud_enabled persistence (Off default).
//   4. D-96 ScreenSessionManager live Protocol 6 lifecycle: Leave stream vs
//      Close app vs server/8 s stillRunning persistence vs dismissStillRunningBanner
//      vs Force close (?force=true) and 2 Hz playTelemetryState projection.

#include "ManagerRig.h"

#include "Network/WifiConnectionManager.h"
#include "core/util/Hex.h"
#include "core/screen/ScreenDecisions.h"
#include "core/screen/ViewerIdentity.h"
#include "source/notification/DishNotifications.h"
#include "composer/MultiStreamController.h"
#include "qml/PlayViewModel.h"
#include "source/store/UiPreferenceStore.h"

#include <catch2/catch_test_macros.hpp>
#include <sodium.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QSettings>
#include <QString>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace dish::screen;
using namespace dish::source::screen;
using dish::net::ReversePairingPhase;
using dish::test::ManagerRig;
using dish::test::PairingAnswer;
using dish::test::SeenRequest;
using dish::test::spinFor;

TEST_CASE("D-96 pairing continuity: unpaired PC stays out of persisted pairings, countdown ticks "
          "at 1 Hz, Path A wrong PIN stays isolated, retry mints fresh PIN, abandon cleans up",
          "[flows][pairing][d96]") {
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    rig.server.name = QStringLiteral("Living Room PC");
    const QString pcId = rig.server.id();

    std::mutex mu;
    QString statusMode = QStringLiteral("pending");
    bool rejectForwardPin = true;

    rig.listener.respond = [&](const SeenRequest& r) -> PairingAnswer {
        std::lock_guard<std::mutex> lock(mu);
        if (r.path == QStringLiteral("/api/pair")) {
            const QString operatorPin = r.body.value(QStringLiteral("pin")).toString();
            if (!operatorPin.isEmpty()) {
                if (rejectForwardPin) {
                    return {200,
                            QJsonObject{{QStringLiteral("ok"), false},
                                        {QStringLiteral("error"), QStringLiteral("invalid pin")}}};
                }
                return {200,
                        QJsonObject{{QStringLiteral("ok"), true},
                                    {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
            }
            return {200,
                    QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("pending"), true}}};
        }
        if (r.path == QStringLiteral("/api/pair/status")) {
            if (statusMode == QLatin1String("approved")) {
                return {200,
                        QJsonObject{{QStringLiteral("status"), QStringLiteral("approved")},
                                    {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
            }
            return {200, QJsonObject{{QStringLiteral("status"), statusMode}}};
        }
        return {200,
                QJsonObject{{QStringLiteral("connectionId"), QStringLiteral("c-pair")},
                            {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
                            {QStringLiteral("sessionSalt"), QStringLiteral("0102030405060708")},
                            {QStringLiteral("epoch"), 1},
                            {QStringLiteral("protocolVersion"), 6}}};
    };

    // 1. Start reverse pairing: PC is NOT persisted as paired yet.
    rig.wifi->requestReversePairing(rig.server);
    REQUIRE(spinFor([&] { return !rig.wifi->isPairingInFlight(pcId); }, 5000));

    CHECK(rig.wifi->trust(pcId) == dish::reducer::SatelliteTrust::NotPaired);
    CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    CHECK(rig.wifi->reversePairingServerId() == pcId);
    const QString firstPin = rig.wifi->reversePairingPin();
    REQUIRE(firstPin.size() == 4);
    const int initialRemaining = rig.wifi->reversePairingRemainingSec();
    CHECK(initialRemaining > 100);
    CHECK(initialRemaining <= 120);

    // 2. Wrong Path A PIN fires pairingFailed without canceling or disturbing Path B.
    std::vector<std::pair<QString, QString>> pairFailures;
    QObject::connect(rig.wifi.get(), &dish::net::WifiConnectionManager::pairingFailed,
                     [&pairFailures](const QString& id, const QString& reason) {
                         pairFailures.emplace_back(id, reason);
                     });
    rig.wifi->pairWithPin(rig.server, QStringLiteral("0000"));
    REQUIRE(spinFor([&] { return !pairFailures.empty(); }, 5000));
    CHECK(pairFailures.back().first == pcId);
    CHECK(pairFailures.back().second == QStringLiteral("wrongPin"));
    CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    CHECK(rig.wifi->reversePairingPin() == firstPin);
    CHECK(rig.wifi->trust(pcId) == dish::reducer::SatelliteTrust::NotPaired);

    // 3. Live 1 Hz countdown ticks down while awaiting approval.
    REQUIRE(
        spinFor([&] { return rig.wifi->reversePairingRemainingSec() < initialRemaining; }, 3500));
    CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::AwaitingApproval);
    CHECK(rig.wifi->reversePairingPin() == firstPin);

    // 4. Retrying reverse pairing ALWAYS mints a strictly distinct fresh 4-digit PIN.
    QString prevPin = firstPin;
    for (int retry = 0; retry < 3; ++retry) {
        rig.wifi->requestReversePairing(rig.server);
        REQUIRE(spinFor([&] { return !rig.wifi->isPairingInFlight(pcId); }, 5000));
        const QString nextPin = rig.wifi->reversePairingPin();
        REQUIRE(nextPin.size() == 4);
        CHECK(nextPin != prevPin);
        prevPin = nextPin;
    }

    // 5. abandonPairing() cancels reverse pairing and drops transient unpaired handle.
    rig.wifi->abandonPairing(pcId);
    CHECK(rig.wifi->reversePairingPhase() == ReversePairingPhase::Idle);
    CHECK(rig.wifi->reversePairingRemainingSec() == 0);
    CHECK(rig.wifi->reversePairingServerId().isEmpty());
    CHECK(rig.wifi->trust(pcId) == dish::reducer::SatelliteTrust::NotPaired);

    // 6. Approving Path B persists sharedKey and flips trust() to Paired.
    {
        std::lock_guard<std::mutex> lock(mu);
        statusMode = QStringLiteral("approved");
    }
    rig.wifi->requestReversePairing(rig.server);
    REQUIRE(spinFor(
        [&] { return rig.wifi->reversePairingPhase() == ReversePairingPhase::Approved; }, 8000));
    CHECK(rig.wifi->trust(pcId) == dish::reducer::SatelliteTrust::Paired);
    CHECK(rig.store->sharedKey(pcId) == dish::test::kFixtureSharedKey);

    rig.wifi->disconnect(pcId);
}

TEST_CASE("D-96 ScreenDecisions: Escape precedence, Telemetry HUD formatting, zero-chrome-at-rest, "
          "and sound Mute/Unmute",
          "[flows][screen][d96]") {
    // 1. Exact 4-level Escape precedence across all 8 boolean combinations:
    //    closeDialog -> dismissOverlay -> exitFullScreen -> summonOverlay.
    CHECK(resolvePlayEscape(true, true, true) == PlayEscapeAction::CloseDialog);
    CHECK(resolvePlayEscape(true, true, false) == PlayEscapeAction::CloseDialog);
    CHECK(resolvePlayEscape(true, false, true) == PlayEscapeAction::CloseDialog);
    CHECK(resolvePlayEscape(true, false, false) == PlayEscapeAction::CloseDialog);
    CHECK(resolvePlayEscape(false, true, true) == PlayEscapeAction::DismissOverlay);
    CHECK(resolvePlayEscape(false, true, false) == PlayEscapeAction::DismissOverlay);
    CHECK(resolvePlayEscape(false, false, true) == PlayEscapeAction::ExitFullScreen);
    CHECK(resolvePlayEscape(false, false, false) == PlayEscapeAction::SummonOverlay);

    // 2. Constants match D-96 contract (4 s overlay auto-hide, 8 s close timeout).
    CHECK(kPlayOverlayAutoHideMs == 4'000);
    CHECK(kCloseAppStillRunningTimeoutMs == 8'000);

    // 3. Zero chrome at rest: passive recentActivity alone NEVER reveals status chrome;
    //    explicit overlayOpen or abnormal status reveals chrome.
    {
        PlayPillInputs passive;
        passive.hasFirstFrame = true;
        passive.recentActivity = true;
        const auto res = derivePlayPillState(passive);
        CHECK_FALSE(res.hasStatus);
        CHECK_FALSE(res.visible);

        PlayPillInputs explicitOverlay = passive;
        explicitOverlay.overlayOpen = true;
        CHECK(derivePlayPillState(explicitOverlay).visible);

        PlayPillInputs abnormal = passive;
        abnormal.stillRunningTransient = true;
        const auto st = derivePlayPillState(abnormal);
        CHECK(st.hasStatus);
        CHECK(st.visible);
        CHECK(st.status == PlayPillStatus::StillRunning);
    }

    // 4. Sound actions include local Mute/Unmute.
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
        CHECK(playPillSoundActionFor(s, true) == PlayPillSoundAction::Unmute);
        CHECK(playPillSoundActionFor(s, false) == PlayPillSoundAction::SoundWithScreen);

        s.audioOn = PlaceOn::Other;
        s.audioRoute = AudioRoute::Device;
        CHECK(playPillSoundActionFor(s, false) == PlayPillSoundAction::SoundHere);

        s.hostSoundSupported = false;
        CHECK(playPillSoundActionFor(s, false) == PlayPillSoundAction::SoundNotSupported);
    }

    // 5. Compact 4-line tabular Telemetry HUD formatting.
    {
        TelemetryHudInput in;
        in.width = 1920;
        in.height = 1080;
        in.fps = 60;
        in.codec = "h264";
        in.captureStrategy = "virtual";
        in.latencyUs = 12'000ULL;
        in.roundTripUs = 4'000ULL;
        in.decodeUs = 2'000ULL;
        in.bitsPerSecond = 18'500'000ULL;
        in.hasLossSample = true;
        in.lossPercent = 0.5;
        in.audio = TelemetryAudioState::On;

        const TelemetryHudLines lines = formatTelemetryHud(in);
        CHECK(lines.resolutionFps == "1920x1080 \xC2\xB7 60 fps");
        CHECK(lines.codecStrategy.find("H.264") != std::string::npos);
        CHECK(lines.codecStrategy.find("Virtual") != std::string::npos);
        CHECK(lines.latency.find("12 ms") != std::string::npos);
        CHECK(lines.latency.find("RTT 4 ms") != std::string::npos);
        CHECK(lines.latency.find("dec 2 ms") != std::string::npos);
        CHECK(lines.bitrateLossAudio.find("18.5 Mbps") != std::string::npos);
        CHECK(lines.bitrateLossAudio.find("0.5% loss") != std::string::npos);
        CHECK(lines.bitrateLossAudio.find("Sound on") != std::string::npos);

        in.audio = TelemetryAudioState::Off;
        CHECK(formatTelemetryHud(in).bitrateLossAudio.find("Sound off") != std::string::npos);

        in.audio = TelemetryAudioState::NoSound;
        CHECK(formatTelemetryHud(in).bitrateLossAudio.find("No sound") != std::string::npos);
    }
}

TEST_CASE("D-96 UiPreferenceStore persists play_telemetry_hud_enabled (Off by default)",
          "[flows][screen][ui-prefs][d96]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("telemetry-pref.ini"));
    {
        dish::source::UiPreferenceStore store(
            std::make_unique<QSettings>(ini, QSettings::IniFormat));
        CHECK_FALSE(store.playTelemetryHudEnabled());

        store.setPlayTelemetryHudEnabled(true);
        CHECK(store.playTelemetryHudEnabled());
    }
    {
        dish::source::UiPreferenceStore reopened(
            std::make_unique<QSettings>(ini, QSettings::IniFormat));
        CHECK(reopened.playTelemetryHudEnabled());

        reopened.setPlayTelemetryHudEnabled(false);
        CHECK_FALSE(reopened.playTelemetryHudEnabled());
    }
    QSettings raw(ini, QSettings::IniFormat);
    CHECK_FALSE(
        raw.value(QLatin1String(dish::source::UiPreferenceStore::kKeyPlayTelemetryHudEnabled))
            .toBool());
}

TEST_CASE("D-96 ScreenSessionManager: Close app -> stillRunning -> dismiss / Force close "
          "(?force=true), Leave stream, and 2 Hz telemetry HUD state",
          "[flows][screen][d96][lifecycle]") {
    REQUIRE(sodium_init() >= 0);
    ManagerRig rig;
    REQUIRE(rig.listener.listening());
    QUdpSocket mediaSink;
    REQUIRE(mediaSink.bind(QHostAddress::LocalHost, 0));
    const int mediaPort = static_cast<int>(mediaSink.localPort());
    rig.server.name = QStringLiteral("Studio PC");

    std::mutex mu;
    QString currentApp = QStringLiteral("steam");
    QString closeState = QStringLiteral("none");
    bool steamRunning = true;
    QString videoOn = QStringLiteral("none");
    QString audioOn = QStringLiteral("none");
    QString audioRoute = QStringLiteral("picture");
    QString viewerTag;
    std::uint32_t streamId = 300U;
    std::uint32_t epoch = 1U;
    std::vector<QString> deletePaths;
    std::vector<QJsonObject> screenWrites;

    auto makeScreenState = [&]() -> QJsonObject {
        QJsonArray apps;
        apps.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("desktop")},
                                {QStringLiteral("kind"), QStringLiteral("desktop")},
                                {QStringLiteral("name"), QStringLiteral("Desktop")},
                                {QStringLiteral("running"), true}});
        QJsonObject steamObj{{QStringLiteral("id"), QStringLiteral("steam")},
                             {QStringLiteral("kind"), QStringLiteral("steamBigPicture")},
                             {QStringLiteral("name"), QStringLiteral("Steam Big Picture")},
                             {QStringLiteral("running"), steamRunning},
                             {QStringLiteral("closing"), closeState == QLatin1String("closing")},
                             {QStringLiteral("closeState"), closeState}};
        apps.append(steamObj);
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
                {QStringLiteral("salt"), QStringLiteral("c0c1c2c3c4c5c6c7c8c9cacbcccdcecf")},
                {QStringLiteral("viewerTag"), viewerTag},
                {QStringLiteral("aead"), QStringLiteral("chacha20poly1305")},
                {QStringLiteral("captureStrategy"), QStringLiteral("virtual")},
                {QStringLiteral("reportEveryFrames"), 1},
                {QStringLiteral("maxFrameBytes"), 2097152},
                {QStringLiteral("video"),
                 QJsonObject{{QStringLiteral("codec"), QStringLiteral("h264")},
                             {QStringLiteral("width"), 1920},
                             {QStringLiteral("height"), 1080},
                             {QStringLiteral("fps"), 60}}},
                {QStringLiteral("audio"),
                 QJsonObject{{QStringLiteral("codec"), QStringLiteral("opus")},
                             {QStringLiteral("channels"), 2},
                             {QStringLiteral("sampleRate"), 48000},
                             {QStringLiteral("frameUs"), 5000}}},
            };
            state.insert(QStringLiteral("stream"), stream);
        }
        return state;
    };

    rig.listener.respond = [&](const SeenRequest& r) -> PairingAnswer {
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
        if (r.method == QStringLiteral("DELETE") &&
            r.path.startsWith(QStringLiteral("/api/screen/apps/"))) {
            const bool isForce =
                r.query.queryItemValue(QStringLiteral("force")) == QLatin1String("true");
            const QString recorded =
                r.query.isEmpty() ? r.path : (r.path + QLatin1Char('?') + r.query.toString());
            deletePaths.push_back(recorded);
            ++epoch;
            if (isForce) {
                steamRunning = false;
                closeState = QStringLiteral("none");
                videoOn = QStringLiteral("none");
                audioOn = QStringLiteral("none");
            } else {
                closeState = QStringLiteral("stillRunning");
            }
            return {200, makeScreenState()};
        }
        if (r.path == QStringLiteral("/api/screen")) {
            if (r.method == QStringLiteral("POST")) {
                screenWrites.push_back(r.body);
                ++epoch;
                if (r.body.contains(QStringLiteral("app"))) {
                    currentApp = r.body.value(QStringLiteral("app")).toString();
                    steamRunning = true;
                    closeState = QStringLiteral("none");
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
                    if (a == QLatin1String("none")) {
                        audioOn = QStringLiteral("none");
                        audioRoute = QStringLiteral("none");
                    } else if (a == QLatin1String("picture")) {
                        audioRoute = QStringLiteral("picture");
                        audioOn = videoOn;
                    }
                }
            }
            return {200, makeScreenState()};
        }
        return {200,
                QJsonObject{{QStringLiteral("connectionId"), QStringLiteral("c-d96")},
                            {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
                            {QStringLiteral("sessionSalt"), dish::test::nextFixtureSessionSalt()},
                            {QStringLiteral("epoch"), 1},
                            {QStringLiteral("protocolVersion"), 6},
                            {QStringLiteral("hostFeatures"),
                             QJsonObject{{QStringLiteral("screen"),
                                          QJsonObject{{QStringLiteral("granted"), true}}}}}}};
    };

    dish::source::DishNotifications notifications;
    dish::composer::MultiStreamController mgr(rig.wifi.get(), nullptr);
    dish::qml::PlayViewModel ui(&mgr, &notifications);
    mgr.setHeadlessAudioForTest(true);

    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));
    const QString pcId = rig.server.id();
    REQUIRE(spinFor(
        [&] {
            auto* conn = rig.wifi->get(pcId);
            return conn != nullptr && conn->state() == dish::net::SessionState::Live &&
                   conn->screenGrant().granted;
        },
        8000));

    if (!mgr.videoCapabilities().supports(VideoCodecId::H264)) {
        rig.wifi->disconnect(pcId);
        return;
    }

    // 1. Open Play window -> telemetry HUD projection populates line1..line4.
    mgr.playApp(pcId, QStringLiteral("steam"));
    REQUIRE(spinFor([&] { return mgr.playSurfaceOpen(); }, 5000));
    {
        VideoFrame& dst = mgr.frameExchange()->beginWrite();
        dst.frameId = 1U;
        dst.width = 16U;
        dst.height = 16U;
        dst.yStride = 16U;
        dst.uvStride = 16U;
        dst.yPlane.assign(256U, 0x80U);
        dst.uvPlane.assign(128U, 0x80U);
        mgr.frameExchange()->publishWrite(600U, 2U);
    }
    const QVariantMap hud = ui.playTelemetryState();
    CHECK(hud.value(QStringLiteral("line1")).toString().contains(QStringLiteral("16x16")));
    CHECK_FALSE(hud.value(QStringLiteral("line2")).toString().isEmpty());
    CHECK_FALSE(hud.value(QStringLiteral("line4")).toString().isEmpty());
    CHECK(ui.playWindowState().value(QStringLiteral("pillSoundAction")).toString() ==
          QStringLiteral("mute"));

    // 2. Local Mute -> Unmute sound state transitions.
    mgr.setSoundRoute(pcId, QStringLiteral("none"));
    REQUIRE(spinFor(
        [&] {
            const QVariantMap ws = ui.playWindowState();
            return ws.value(QStringLiteral("mutedLocally")).toBool() &&
                   ws.value(QStringLiteral("pillSoundAction")).toString() ==
                       QStringLiteral("unmute");
        },
        5000));

    // 3. Graceful Close app -> DELETE /api/screen/apps/steam (no ?force=true) ->
    //    server closeState == "stillRunning" surfaces persistent still-running banner
    //    and PcDetailPage Force close button.
    mgr.closeApp(pcId, QStringLiteral("steam"));
    REQUIRE(spinFor(
        [&] { return ui.playWindowState().value(QStringLiteral("appStillRunning")).toBool(); },
        5000));
    {
        std::lock_guard<std::mutex> lock(mu);
        REQUIRE(deletePaths.size() == 1U);
        CHECK(deletePaths[0] == QStringLiteral("/api/screen/apps/steam"));
    }
    CHECK(ui.playWindowState().value(QStringLiteral("stillRunningAppName")).toString() ==
          QStringLiteral("Steam Big Picture"));
    CHECK(ui.playSurfaceStatus() == QStringLiteral("Steam Big Picture is still running."));

    const QVariantList appRows = ui.screenSectionFor(pcId).value(QStringLiteral("apps")).toList();
    bool sawForceCloseRow = false;
    for (const QVariant& item : appRows) {
        const QVariantMap row = item.toMap();
        if (row.value(QStringLiteral("appId")).toString() == QStringLiteral("steam")) {
            CHECK(row.value(QStringLiteral("stillRunning")).toBool());
            CHECK(row.value(QStringLiteral("canForceClose")).toBool());
            CHECK_FALSE(row.value(QStringLiteral("canClose")).toBool());
            sawForceCloseRow = true;
        }
    }
    CHECK(sawForceCloseRow);

    // 4. Dismissing the banner clears stillRunning without force-closing the app.
    mgr.dismissStillRunningBanner(pcId);
    CHECK_FALSE(ui.playWindowState().value(QStringLiteral("appStillRunning")).toBool());
    {
        std::lock_guard<std::mutex> lock(mu);
        CHECK(deletePaths.size() == 1U);
    }

    // 5. Force close sends DELETE /api/screen/apps/steam?force=true and stops picture.
    mgr.forceCloseApp(pcId, QStringLiteral("steam"));
    REQUIRE(spinFor([&] { return !mgr.playSurfaceOpen(); }, 5000));
    {
        std::lock_guard<std::mutex> lock(mu);
        REQUIRE(deletePaths.size() == 2U);
        CHECK(deletePaths[1] == QStringLiteral("/api/screen/apps/steam?force=true"));
    }
    CHECK_FALSE(ui.playWindowState().value(QStringLiteral("appStillRunning")).toBool());

    // 6. Re-open stream and verify Leave stream sends {"video":"none"} without closing app.
    mgr.playApp(pcId, QStringLiteral("steam"));
    REQUIRE(spinFor([&] { return mgr.playSurfaceOpen(); }, 5000));
    const std::size_t writesBeforeLeave = [&] {
        std::lock_guard<std::mutex> lock(mu);
        return screenWrites.size();
    }();
    mgr.leavePlaySurface();
    REQUIRE(spinFor(
        [&] {
            std::lock_guard<std::mutex> lock(mu);
            return !mgr.playSurfaceOpen() && screenWrites.size() > writesBeforeLeave;
        },
        5000));
    {
        std::lock_guard<std::mutex> lock(mu);
        REQUIRE_FALSE(screenWrites.empty());
        CHECK(screenWrites.back().value(QStringLiteral("video")).toString() ==
              QStringLiteral("none"));
        CHECK_FALSE(screenWrites.back().contains(QStringLiteral("app")));
    }

    rig.wifi->disconnect(pcId);
}
