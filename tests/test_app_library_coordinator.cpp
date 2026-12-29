// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/AppLibraryCoordinator.h"
#include "fakes/FakeOfflineAppLibraryRepository.h"
#include "fakes/FakeScreenControlTransport.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace dish::composer;
using namespace dish::test;

namespace {

dish::models::ScreenAppDto makeApp(const QString& id, const QString& name, const QString& kind,
                                   bool running = false) {
    dish::models::ScreenAppDto dto;
    dto.id = id;
    dto.name = name;
    dto.kind = kind;
    dto.running = running;
    return dto;
}

} // namespace

TEST_CASE(
    "AppLibraryCoordinator loads offline cache, saves 200 updates, and sorts deterministically",
    "[composer][library]") {
    FakeScreenControlTransport transport;
    FakeOfflineAppLibraryRepository repo;
    repo.seed(
        QStringLiteral("pc-1"),
        {
            makeApp(QStringLiteral("z-game"), QStringLiteral("Zelda"), QStringLiteral("game")),
            makeApp(QStringLiteral("desktop"), QStringLiteral("Desktop"),
                    QStringLiteral("desktop")),
        });

    AppLibraryCoordinator lib(&transport, nullptr, &repo);

    // Offline cache serves apps immediately with zero disk I/O.
    const auto offline = lib.sortedAppsFor(QStringLiteral("pc-1"), nullptr, {}, std::nullopt,
                                           std::nullopt, QString(), QString(),
                                           [](const QString&, const QString&) { return false; });
    REQUIRE(offline.size() == 2U);
    CHECK(offline[0].isDesktop);
    CHECK(offline[1].appId == QStringLiteral("z-game"));

    // Live library refresh sends ETag and persists 200 payload to repo.
    lib.refreshAppLibrary(QStringLiteral("pc-1"), QStringLiteral("en"));
    REQUIRE(transport.libraryFetches.size() == 1U);
    CHECK(lib.isAppLibraryScanning(QStringLiteral("pc-1")));

    dish::models::ScreenLibraryResponse resp;
    resp.httpStatus = 200;
    resp.reachable = true;
    resp.etag = QStringLiteral("\"v2\"");
    resp.apps = {
        makeApp(QStringLiteral("b-game"), QStringLiteral("Balatro"), QStringLiteral("game"), true),
        makeApp(QStringLiteral("a-game"), QStringLiteral("Celeste"), QStringLiteral("game"), false),
        makeApp(QStringLiteral("desktop"), QStringLiteral("Desktop"), QStringLiteral("desktop")),
    };
    CHECK(FakeScreenControlTransport::deliverGuarded(transport.libraryFetches[0], resp));
    CHECK_FALSE(lib.isAppLibraryScanning(QStringLiteral("pc-1")));
    CHECK(repo.saveCalls() == 1);

    // Second refresh sends cached ETag; 304 Not Modified does not rewrite repo.
    lib.refreshAppLibrary(QStringLiteral("pc-1"), QStringLiteral("en"));
    REQUIRE(transport.libraryFetches.size() == 2U);
    CHECK(transport.libraryFetches[1].etag == QStringLiteral("\"v2\""));
    dish::models::ScreenLibraryResponse notMod;
    notMod.httpStatus = 304;
    notMod.reachable = true;
    notMod.notModified = true;
    CHECK(FakeScreenControlTransport::deliverGuarded(transport.libraryFetches[1], notMod));
    CHECK(repo.saveCalls() == 1);

    // Migration & purge forward cleanly to repository.
    lib.migrateConnectionId(QStringLiteral("pc-1"), QStringLiteral("pc-2"));
    lib.purgeConnection(QStringLiteral("pc-2"));
    CHECK(repo.purgeCalls() == 1);
}

TEST_CASE("AppLibraryCoordinator suppresses in-flight library reply after destruction (H2)",
          "[composer][library][lifecycle]") {
    FakeScreenControlTransport transport;
    FakeOfflineAppLibraryRepository repo;
    auto lib = std::make_unique<AppLibraryCoordinator>(&transport, nullptr, &repo);
    lib->refreshAppLibrary(QStringLiteral("pc-1"), QStringLiteral("en"));
    REQUIRE(transport.libraryFetches.size() == 1U);
    lib.reset();

    dish::models::ScreenLibraryResponse resp;
    resp.httpStatus = 200;
    resp.reachable = true;
    CHECK_FALSE(FakeScreenControlTransport::deliverGuarded(transport.libraryFetches[0], resp));
}
