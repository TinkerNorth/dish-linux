// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tests for Protocol 6 screen decisions (every row of play-states.md A1..A34,
// M1 sparse POST writes, sound endings, viewer steps), ScreenModels DTO
// parsing, RememberedScreenGrantRepository persistence/migration, and
// SatelliteClient Protocol 6 heartbeat screenEpoch + 0x0018 SCREEN_STATE.

#include "Models/Models.h"
#include "Models/ScreenModels.h"
#include "Network/SatelliteClient.h"
#include "core/Bits.h"
#include "core/model/Protocol.h"
#include "core/screen/ScreenDecisions.h"
#include "core/wire/SessionCrypto.h"
#include "repository/ConnectionStore.h"

#include <catch2/catch_test_macros.hpp>

#include <sodium.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <memory>

using namespace dish::screen;
using namespace dish::models;

namespace {

ScreenSnapshot grantedReady() {
    ScreenSnapshot s;
    s.connection = PcConnectionIssue::Connected;
    s.screenGrantAsked = true;
    s.screenGranted = true;
    s.capabilitiesKnown = true;
    s.hostScreenPresent = true;
    s.hostScreenSupported = true;
    s.hostSoundKnown = true;
    s.hostSoundSupported = true;
    s.hasState = true;
    return s;
}

} // namespace

TEST_CASE("ScreenDecisions: status priority ladder covers play-states A1..A34",
          "[screen][decisions]") {
    // A1/A2: Ready
    {
        const ScreenSnapshot s = grantedReady();
        const PlayStatus st = playStatusFor(s);
        CHECK(st.kind == PlayStatusKind::Ready);
        CHECK(st.mark == PlayStatusMark::Ring);
        CHECK(st.markTone == PlayStatusTone::Primary);
        CHECK(st.tilesEnabled);
    }

    // A14: Stopped responding disables tiles and overrides active TV picture (A25)
    {
        ScreenSnapshot s = grantedReady();
        s.connection = PcConnectionIssue::Faltering;
        s.videoOn = PlaceOn::Cast;
        s.videoCastName = "Living room TV";
        const PlayStatus st = playStatusFor(s);
        CHECK(st.kind == PlayStatusKind::StoppedResponding);
        CHECK(st.mark == PlayStatusMark::Triangle);
        CHECK(st.textTone == PlayStatusTone::Warning);
        CHECK_FALSE(st.tilesEnabled);
        const PlayCardActions acts = playCardActionsFor(s);
        CHECK(acts.showStop);
        CHECK_FALSE(acts.stopEnabled);
        CHECK(acts.showSoundHere);
        CHECK_FALSE(acts.soundHereEnabled);
    }

    // A9 / A26 / A33: Not connected & Connecting keep tiles live; pending start shows Starting...
    {
        ScreenSnapshot s = grantedReady();
        s.connection = PcConnectionIssue::NotConnected;
        CHECK(playStatusFor(s).kind == PlayStatusKind::NotConnected);
        CHECK(playStatusFor(s).tilesEnabled);
        s.hasPendingStart = true;
        CHECK(playStatusFor(s).kind == PlayStatusKind::Starting);
        CHECK(playStatusFor(s).tilesEnabled);

        s.connection = PcConnectionIssue::Connecting;
        s.hasPendingStart = false;
        CHECK(playStatusFor(s).kind == PlayStatusKind::Connecting);
        CHECK(playStatusFor(s).tilesEnabled);
        s.hasPendingStart = true;
        CHECK(playStatusFor(s).kind == PlayStatusKind::Starting);
    }

    // A22..A24: Screen refusals disable tiles
    {
        ScreenSnapshot s = grantedReady();
        s.screenGranted = false;
        s.screenDenyReason = "disabledByHost";
        CHECK(playStatusFor(s).kind == PlayStatusKind::ScreenOffOnPc);
        CHECK_FALSE(playStatusFor(s).tilesEnabled);

        s.screenDenyReason = "notSupported";
        CHECK(playStatusFor(s).kind == PlayStatusKind::ScreenNotSupported);
        CHECK_FALSE(playStatusFor(s).tilesEnabled);

        s.screenDenyReason = "backendUnavailable";
        CHECK(playStatusFor(s).kind == PlayStatusKind::ScreenNotAvailable);
        CHECK_FALSE(playStatusFor(s).tilesEnabled);
    }

    // A34: Desktop ShowingHere + Stop alone when sound is with picture; adds Sound here when off
    {
        ScreenSnapshot s = grantedReady();
        s.videoOn = PlaceOn::Self;
        s.audioOn = PlaceOn::Self;
        s.audioRoute = AudioRoute::Picture;
        s.hasStream = true;
        s.streamBelongsToThisViewer = true;
        const PlayStatus st = playStatusFor(s, /*isDesktop=*/true);
        CHECK(st.kind == PlayStatusKind::ShowingHere);
        CHECK(st.mark == PlayStatusMark::Dot);
        CHECK(st.markTone == PlayStatusTone::Success);
        const PlayCardActions acts = playCardActionsFor(s, /*isDesktop=*/true);
        CHECK(acts.showStop);
        CHECK(acts.stopEnabled);
        CHECK_FALSE(acts.showSoundHere);

        // Now sound muted everywhere while picture shows here -> Sound here appears struck through
        s.audioOn = PlaceOn::None;
        s.audioRoute = AudioRoute::Off;
        const PlayCardActions mutedActs = playCardActionsFor(s, /*isDesktop=*/true);
        CHECK(mutedActs.showStop);
        CHECK(mutedActs.showSoundHere);
        CHECK(mutedActs.soundOffEverywhere);
    }

    // A5 / A7 / A29 / A32: On another device / On TV + sound states
    {
        ScreenSnapshot s = grantedReady();
        s.videoOn = PlaceOn::Cast;
        s.videoCastName = "Living room TV";
        s.audioRoute = AudioRoute::Off;
        // Ending never hides where the picture is!
        s.hasEnded = true;
        s.endedWhat = EndedWhat::Picture;
        s.endedReason = "takenOver";
        const PlayStatus st = playStatusFor(s);
        CHECK(st.kind == PlayStatusKind::OnCastTv);
        CHECK(st.castName == "Living room TV");
        const PlayCardActions acts = playCardActionsFor(s);
        CHECK(acts.showStop);
        CHECK(acts.showSoundHere);
        CHECK(acts.soundOffEverywhere);

        // A29: PC cannot give sound -> Sound here disabled
        s.hostSoundSupported = false;
        const PlayCardActions noSound = playCardActionsFor(s);
        CHECK(noSound.showSoundHere);
        CHECK_FALSE(noSound.soundHereEnabled);
        CHECK(noSound.soundNotSupported);
    }

    // A8, A10, A11, A12, A13: Picture endings; sound endings never appear on card
    {
        ScreenSnapshot s = grantedReady();
        s.hasEnded = true;
        s.endedWhat = EndedWhat::Picture;

        s.endedReason = "appExited";
        CHECK(playStatusFor(s).kind == PlayStatusKind::AppClosed);
        s.endedReason = "launchFailed";
        CHECK(playStatusFor(s).kind == PlayStatusKind::CouldNotStart);
        s.endedReason = "encoderFailed";
        CHECK(playStatusFor(s).kind == PlayStatusKind::CouldNotShow);
        s.endedReason = "viewerLost";
        CHECK(playStatusFor(s).kind == PlayStatusKind::StreamConnectionLost);
        s.endedReason = "stopped";
        CHECK(playStatusFor(s).kind == PlayStatusKind::Stopped);
        s.endedReason = "takenOver";
        CHECK(playStatusFor(s).kind == PlayStatusKind::Ready);

        // Sound ending never turns into a card status.
        s.endedWhat = EndedWhat::Sound;
        s.endedReason = "encoderFailed";
        CHECK(playStatusFor(s).kind == PlayStatusKind::Ready);
        CHECK(soundEndNoticeFor(s.endedReason) == SoundEndNotice::CouldNotPlay);
        CHECK(soundEndNoticeFor("takenOver") == SoundEndNotice::TakenOver);
        CHECK(soundEndNoticeFor("viewerLost") == SoundEndNotice::ConnectionLost);
        CHECK(soundEndNoticeFor("stopped") == SoundEndNotice::Stopped);
    }

    // A17: Ready, sound here alone
    {
        ScreenSnapshot s = grantedReady();
        s.videoOn = PlaceOn::None;
        s.audioOn = PlaceOn::Self;
        s.audioRoute = AudioRoute::Device;
        CHECK(playStatusFor(s).kind == PlayStatusKind::Ready);
        const PlayCardActions acts = playCardActionsFor(s);
        CHECK_FALSE(acts.showStop);
        CHECK(acts.showSoundHere);
        CHECK(acts.soundHereActive);
    }
}

TEST_CASE("ScreenDecisions: M1 sparse POST writes match every row of 'From an act to the wire'",
          "[screen][decisions][m1]") {
    // 1. Tile while picture is nowhere -> app + video:"self" + viewer
    {
        const ScreenSnapshot s = grantedReady();
        const SparseScreenWrite w = screenWriteFor(PlayAct::TapTileOrPlayApp, s, "playnite");
        CHECK(w.app == std::optional<std::string>("playnite"));
        CHECK(w.video == std::optional<std::string>("self"));
        CHECK_FALSE(w.audio.has_value());
        CHECK(w.needsViewer);
    }
    // 2. Tile while picture is on a TV -> ONLY app (sparse!)
    {
        ScreenSnapshot s = grantedReady();
        s.videoOn = PlaceOn::Cast;
        const SparseScreenWrite w = screenWriteFor(PlayAct::TapTileOrPlayApp, s, "playnite");
        CHECK(w.app == std::optional<std::string>("playnite"));
        CHECK_FALSE(w.video.has_value());
        CHECK_FALSE(w.audio.has_value());
        CHECK_FALSE(w.needsViewer);
    }
    // 3. Tile bringing picture here while route read none -> adds audio:"picture"
    {
        ScreenSnapshot s = grantedReady();
        s.audioRoute = AudioRoute::Off;
        const SparseScreenWrite w = screenWriteFor(PlayAct::TapTileOrPlayApp, s, "desktop");
        CHECK(w.app == std::optional<std::string>("desktop"));
        CHECK(w.video == std::optional<std::string>("self"));
        CHECK(w.audio == std::optional<std::string>("picture"));
    }
    // 4. Show here with no current app -> app:"desktop", video:"self"
    {
        const ScreenSnapshot s = grantedReady();
        const SparseScreenWrite w = screenWriteFor(PlayAct::ShowHere, s);
        CHECK(w.app == std::optional<std::string>("desktop"));
        CHECK(w.video == std::optional<std::string>("self"));
        CHECK(w.needsViewer);
    }
    // 5. Show on TV when app already current -> ONLY video:"cast:8f3a"
    {
        ScreenSnapshot s = grantedReady();
        s.hasCurrentApp = true;
        s.currentAppId = "steamBigPicture";
        const SparseScreenWrite w = screenWriteFor(PlayAct::ShowOnCast, s, "cast:8f3a");
        CHECK_FALSE(w.app.has_value());
        CHECK(w.video == std::optional<std::string>("cast:8f3a"));
        CHECK_FALSE(w.audio.has_value());
    }
    // 6. Stop / Leave play surface -> ONLY video:"none"
    {
        const ScreenSnapshot s = grantedReady();
        const SparseScreenWrite w = screenWriteFor(PlayAct::StopPicture, s);
        CHECK_FALSE(w.app.has_value());
        CHECK(w.video == std::optional<std::string>("none"));
        CHECK_FALSE(w.audio.has_value());
    }
    // 7. System stopped sound (unplug / MPRIS pause) -> ONLY audio:"none" (never "picture"!)
    {
        const ScreenSnapshot s = grantedReady();
        const SparseScreenWrite w = screenWriteFor(PlayAct::SystemStoppedSound, s);
        CHECK_FALSE(w.app.has_value());
        CHECK_FALSE(w.video.has_value());
        CHECK(w.audio == std::optional<std::string>("none"));
    }
    // 8. Sound here off -> ONLY audio:"picture"
    {
        const ScreenSnapshot s = grantedReady();
        const SparseScreenWrite w = screenWriteFor(PlayAct::SoundHereOff, s);
        CHECK(w.audio == std::optional<std::string>("picture"));
        CHECK_FALSE(w.video.has_value());
    }
    // 9. Foreign viewer release -> releases only what claims self
    {
        ScreenSnapshot s = grantedReady();
        s.videoOn = PlaceOn::Other;
        s.audioOn = PlaceOn::Self;
        s.hasStream = true;
        s.streamBelongsToThisViewer = false;
        CHECK(viewerStepFor(s, 0U) == ViewerStep::ReleaseForeignViewer);
        const SparseScreenWrite w = screenWriteFor(PlayAct::ReleaseForeignViewer, s);
        CHECK_FALSE(w.video.has_value());
        CHECK(w.audio == std::optional<std::string>("none"));
    }
}

TEST_CASE("ScreenDecisions: All apps overflow propagates running and selected marks (A15)",
          "[screen][decisions]") {
    std::vector<PlayAppRowItem> apps{
        {"desktop", "desktop", "Desktop", false, false, false, false},
        {"steamBigPicture", "steamBigPicture", "Steam Big Picture", false, false, false, false},
        {"playnite", "playnite", "Playnite", false, false, false, false},
        {"custom1", "custom", "RetroArch", true, false, true, false},
    };
    const auto row = buildPlayAppRow(apps, 3);
    REQUIRE(row.size() == 3);
    CHECK(row[0].id == "desktop");
    CHECK(row[1].id == "steamBigPicture");
    CHECK(row[2].isAllApps);
    CHECK(row[2].running);
    CHECK(row[2].selected);
}

TEST_CASE("ScreenModels: parses Protocol 6 GET /api/screen, CapabilitiesDto, and sparse POST body",
          "[screen][models]") {
    const QByteArray sample = R"({
        "epoch": 41,
        "apps": [
            {"id": "desktop", "kind": "desktop", "name": "Desktop", "running": true},
            {"id": "steamBigPicture", "kind": "steamBigPicture", "name": "Steam Big Picture", "running": true, "closing": true}
        ],
        "app": {"id": "steamBigPicture", "state": "running"},
        "video": {"on": "cast", "target": "cast:8f3a", "name": "Living room TV", "sentBy": "self"},
        "audio": {"on": "self", "route": "device"},
        "stream": {
            "id": 2915131307,
            "port": 9880,
            "salt": "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
            "viewerTag": "1e79070dc43a730d",
            "aead": "aes256gcm",
            "video": {"codec": "hevc", "width": 1920, "height": 1080, "fps": 60},
            "audio": {"codec": "opus", "channels": 2, "sampleRate": 48000, "frameUs": 5000},
            "reportEveryFrames": 1,
            "maxFrameBytes": 4194304
        },
        "ended": {"reason": "futureReason", "what": "sound", "app": "playnite", "epoch": 40}
    })";
    const QJsonObject obj = QJsonDocument::fromJson(sample).object();
    const ScreenStateDto st = ScreenStateDto::fromJson(obj);
    CHECK(st.epoch == 41U);
    REQUIRE(st.apps.size() == 2);
    CHECK(st.apps[1].closing);
    REQUIRE(st.app.has_value());
    CHECK(st.app->id == QStringLiteral("steamBigPicture"));
    CHECK(st.video.on == QStringLiteral("cast"));
    CHECK(st.video.target == QStringLiteral("cast:8f3a"));
    CHECK(st.video.name == QStringLiteral("Living room TV"));
    CHECK(st.video.sentBy == QStringLiteral("self"));
    CHECK(st.audio.on == QStringLiteral("self"));
    CHECK(st.audio.route == QStringLiteral("device"));
    REQUIRE(st.stream.has_value());
    CHECK(st.stream->id == 2915131307U);
    CHECK(st.stream->port == 9880);
    REQUIRE(st.stream->video.has_value());
    CHECK(st.stream->video->codec == QStringLiteral("hevc"));
    REQUIRE(st.ended.has_value());
    CHECK(st.ended->reason == QStringLiteral("stopped")); // unknown reason -> "stopped"
    CHECK(st.ended->what == QStringLiteral("sound"));

    // Sparse POST omits unset keys.
    ScreenWriteRequest req;
    req.audio = QStringLiteral("none");
    const QJsonObject writeObj = req.toJson();
    CHECK(writeObj.keys().size() == 1);
    CHECK(writeObj.value(QStringLiteral("audio")).toString() == QStringLiteral("none"));

    // Capabilities host.screen and host.sound.
    const QJsonObject capObj = QJsonDocument::fromJson(R"({
        "protocolVersion": 6,
        "host": {
            "screen": {"supported": true, "available": false},
            "sound": {"supported": true, "available": true}
        }
    })")
                                   .object();
    const CapabilitiesDto caps = CapabilitiesDto::fromJson(capObj);
    CHECK(caps.hasHostScreen);
    CHECK(caps.hostScreen.supported);
    CHECK(caps.hostScreen.available == std::optional<bool>(false));
    CHECK(caps.hasHostSound);
    CHECK(caps.hostSound.supported);
    CHECK(caps.hostSound.available == std::optional<bool>(true));
}

TEST_CASE("RememberedScreenGrantRepository persists, migrates, and forgets via ConnectionStore",
          "[screen][repository]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto settings = std::make_shared<QSettings>(dir.filePath(QStringLiteral("store.ini")),
                                                QSettings::IniFormat);
    dish::repository::ConnectionStore store(settings);

    DiscoveredServer s;
    s.name = QStringLiteral("Den PC");
    s.ip = QStringLiteral("192.168.1.50");
    store.rememberSatellite(s);
    const QString oldId = s.id();
    store.screenGrants().put(oldId, RememberedScreenGrant{oldId, true, std::nullopt});

    const auto got = store.screenGrants().get(oldId);
    REQUIRE(got.has_value());
    CHECK(got->granted);

    // Migrates on address/hostname upgrade.
    DiscoveredServer upgraded = s;
    upgraded.hostname = QStringLiteral("den.local");
    store.upgradeLegacyIpRow(oldId, upgraded);
    CHECK_FALSE(store.screenGrants().get(oldId).has_value());
    const auto migrated = store.screenGrants().get(upgraded.id());
    REQUIRE(migrated.has_value());
    CHECK(migrated->granted);

    // Cleared on forget.
    store.forgetSatellite(upgraded.id());
    CHECK_FALSE(store.screenGrants().get(upgraded.id()).has_value());
}

TEST_CASE(
    "SatelliteClient Protocol 6: 0x0018 SCREEN_STATE parsing and 4-byte heartbeat screenEpoch",
    "[screen][udp][protocol6]") {
    REQUIRE(sodium_init() >= 0);

    // 1. parseScreenStateMessage requires exact 4 bytes BE.
    const std::array<std::uint8_t, 4> epBytes{0x01, 0x02, 0x03, 0x04};
    const auto parsed =
        dish::net::SatelliteClient::parseScreenStateMessage(epBytes.data(), epBytes.size());
    REQUIRE(parsed.has_value());
    CHECK(parsed->screenEpoch == 0x01020304U);
    CHECK_FALSE(dish::net::SatelliteClient::parseScreenStateMessage(epBytes.data(), 3).has_value());
    CHECK_FALSE(dish::net::SatelliteClient::parseScreenStateMessage(epBytes.data(), 5).has_value());

    // 2. Loopback UDP check: HEARTBEAT carries 4-byte screenEpoch when v6 + granted,
    //    0 bytes when v5 or ungranted.
    const int srv = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    REQUIRE(srv >= 0);
    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bindAddr.sin_port = 0;
    REQUIRE(::bind(srv, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr)) == 0);
    socklen_t alen = sizeof(bindAddr);
    REQUIRE(::getsockname(srv, reinterpret_cast<sockaddr*>(&bindAddr), &alen) == 0);
    const int srvPort = ntohs(bindAddr.sin_port);
    timeval rtv{};
    rtv.tv_sec = 1;
    ::setsockopt(srv, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));

    const std::array<std::uint8_t, 4> token{0x10, 0x20, 0x30, 0x40};
    std::array<std::uint8_t, 32> key{};
    key.fill(0x5AU);

    auto recvOneHeartbeat = [&]() -> std::vector<std::uint8_t> {
        std::array<std::uint8_t, 256> pkt{};
        sockaddr_in from{};
        socklen_t fl = sizeof(from);
        const ssize_t n =
            ::recvfrom(srv, pkt.data(), pkt.size(), 0, reinterpret_cast<sockaddr*>(&from), &fl);
        REQUIRE(n > 24);
        const std::uint32_t ctr = dish::bits::loadBe32(pkt.data() + 4);
        const std::uint32_t tok = dish::bits::loadBe32(pkt.data());
        std::array<std::uint8_t, 256> plain{};
        unsigned long long plainLen = 0;
        REQUIRE(dish::wire::decryptPacket(key.data(), dish::wire::kDirClientToServer, ctr, tok,
                                          pkt.data() + 8, static_cast<std::size_t>(n) - 8U,
                                          plain.data(), &plainLen));
        REQUIRE(plainLen >= 4U);
        CHECK(dish::bits::loadBe16(plain.data()) == dish::proto::kMsgHeartbeat);
        const std::uint16_t payloadLen = dish::bits::loadBe16(plain.data() + 2);
        REQUIRE(plainLen == static_cast<unsigned long long>(payloadLen) + 4U);
        return {plain.begin() + 4, plain.begin() + 4 + payloadLen};
    };

    // Case A: protocol 6 + screen grant active -> 4-byte BE screenEpoch.
    {
        dish::net::SatelliteClient client;
        REQUIRE(client.openSocket("127.0.0.1", srvPort));
        client.setConnectionParams(token, key, dish::proto::kProtocolVersionScreen);
        client.setScreenEpoch(true, 0x00000029U);
        client.startHeartbeat();
        const auto payload = recvOneHeartbeat();
        client.stopHeartbeat();
        REQUIRE(payload.size() == 4U);
        CHECK(dish::bits::loadBe32(payload.data()) == 0x00000029U);
    }

    // Case B: protocol 5 even if setScreenEpoch(true, ...) -> 0-byte payload.
    {
        dish::net::SatelliteClient client;
        REQUIRE(client.openSocket("127.0.0.1", srvPort));
        client.setConnectionParams(token, key, 5);
        client.setScreenEpoch(true, 42U);
        client.startHeartbeat();
        const auto payload = recvOneHeartbeat();
        client.stopHeartbeat();
        CHECK(payload.empty());
    }

    ::close(srv);
}
