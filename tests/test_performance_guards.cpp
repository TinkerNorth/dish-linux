// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Deterministic guards for the P0/P1 performance fixes:
// - MoonlightManager::probe() and refreshApps() never synchronously recurse back
//   into themselves when a connected observer reacts to probeFinished / appsChanged,
//   and repeated unpaired refreshApps() calls stay silent after the first transition.
// - AppViewModel routes 1 Hz slotRatesChanged() through SlotListModel::updateLiveRates
//   without emitting coarse stateChanged() or deadzonesChanged(), and suppresses
//   redundant deadzonesChanged() emissions when stateChanged() carries unchanged devices.

#include "AppModel.h"
#include "FakeWakeInhibitor.h"
#include "QSettingsFixture.h"
#include "qml/AppViewModel.h"
#include "repository/MoonlightHostRepository.h"
#include "source/moonlight/MoonlightManager.h"

#include <catch2/catch_test_macros.hpp>

#include <QObject>
#include <QString>

#include <memory>

using dish::AppModel;
using dish::qml::AppViewModel;
using dish::repository::MoonlightHost;
using dish::repository::MoonlightHostRepository;
using dish::source::moon::MoonlightManager;
using dish::test::FakeWakeInhibitor;
using dish::test::makeSharedSettings;

TEST_CASE("MoonlightManager::probe ignores synchronous re-entry from probeFinished",
          "[moonlight][perf][reentrancy]") {
    const auto settings = makeSharedSettings();
    MoonlightManager manager(settings);

    const QString missingUuid = QStringLiteral("missing-host-uuid");
    int probeFinishedCount = 0;
    QObject::connect(&manager, &MoonlightManager::probeFinished, [&](const QString& uuid) {
        ++probeFinishedCount;
        // Simulate a reactive UI observer re-triggering probe() synchronously.
        if (probeFinishedCount < 5) { manager.probe(uuid); }
    });

    manager.probe(missingUuid);
    CHECK(probeFinishedCount == 1);
}

TEST_CASE("MoonlightManager::refreshApps guards re-entry and dedupes unpaired repeats",
          "[moonlight][perf][reentrancy]") {
    const auto settings = makeSharedSettings();
    const QString hostUuid = QStringLiteral("unpaired-host-uuid");
    {
        MoonlightHostRepository repo(settings);
        MoonlightHost host;
        host.uuid = hostUuid;
        host.name = QStringLiteral("Unpaired Host");
        host.address = QStringLiteral("192.0.2.10");
        repo.upsert(host);
    }

    MoonlightManager manager(settings);
    int appsChangedCount = 0;
    QObject::connect(&manager, &MoonlightManager::appsChanged, [&](const QString& uuid) {
        ++appsChangedCount;
        // Simulate a reactive UI observer re-triggering refreshApps() synchronously.
        if (appsChangedCount < 5) { manager.refreshApps(uuid); }
    });

    // First refresh records the unpaired refusal once and blocks synchronous recursion.
    manager.refreshApps(hostUuid);
    CHECK(appsChangedCount == 1);

    // Subsequent refreshes against the same still-unpaired host stay silent.
    manager.refreshApps(hostUuid);
    manager.refreshApps(hostUuid);
    CHECK(appsChangedCount == 1);
}

TEST_CASE("AppViewModel isolates 1 Hz slotRatesChanged from stateChanged and deadzonesChanged",
          "[appvm][perf][rates]") {
    AppModel model(std::make_unique<FakeWakeInhibitor>());
    AppViewModel vm(&model);

    int slotRatesCount = 0;
    int stateCount = 0;
    int deadzonesCount = 0;
    QObject::connect(&vm, &AppViewModel::slotRatesChanged, [&] { ++slotRatesCount; });
    QObject::connect(&vm, &AppViewModel::stateChanged, [&] { ++stateCount; });
    QObject::connect(&vm, &AppViewModel::deadzonesChanged, [&] { ++deadzonesCount; });

    // A 1 Hz input-rate tick must fan out ONLY on slotRatesChanged.
    emit model.slotRatesChanged();
    CHECK(slotRatesCount == 1);
    CHECK(stateCount == 0);
    CHECK(deadzonesCount == 0);

    // A coarse stateChanged with unchanged deadzone devices must not churn deadzonesChanged.
    emit model.stateChanged();
    CHECK(slotRatesCount == 1);
    CHECK(stateCount == 1);
    CHECK(deadzonesCount == 0);
}
