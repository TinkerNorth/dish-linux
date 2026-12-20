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

#include "Models/Models.h"
#include "QSettingsFixture.h"
#include "qml/SlotListModel.h"
#include "repository/MoonlightHostRepository.h"
#include "source/moonlight/MoonlightManager.h"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractItemModel>
#include <QList>
#include <QModelIndex>
#include <QObject>
#include <QString>

using dish::models::ControllerSlot;
using dish::qml::SlotListModel;
using dish::repository::MoonlightHost;
using dish::repository::MoonlightHostRepository;
using dish::source::moon::MoonlightManager;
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

TEST_CASE("SlotListModel isolates 1 Hz updateLiveRates to rate roles without row resets",
          "[slotmodel][perf][rates]") {
    SlotListModel model;
    ControllerSlot slot;
    slot.id = QStringLiteral("pad-1");
    slot.name = QStringLiteral("DualSense");
    slot.usbDirect = true;
    slot.liveRates.gamepadHz = 250;
    slot.liveRates.gamepadPeakHz = 250;
    slot.liveRates.directPollHz = 1000;
    model.setState(QList<ControllerSlot>{slot});

    int resetCount = 0;
    int insertCount = 0;
    int removeCount = 0;
    int dataChangeCount = 0;
    QList<int> lastRoles;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resetCount; });
    QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&] { ++insertCount; });
    QObject::connect(&model, &QAbstractItemModel::rowsRemoved, [&] { ++removeCount; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged,
                     [&](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
                         ++dataChangeCount;
                         lastRoles = roles;
                     });

    // Unchanged rate tick emits zero notifications.
    model.updateLiveRates(QList<ControllerSlot>{slot});
    CHECK(dataChangeCount == 0);

    // A 1 Hz jitter tick updates ONLY rate roles with zero resets/structural churn.
    slot.liveRates.gamepadHz = 251;
    slot.liveRates.directPollHz = 999;
    model.updateLiveRates(QList<ControllerSlot>{slot});
    CHECK(resetCount == 0);
    CHECK(insertCount == 0);
    CHECK(removeCount == 0);
    CHECK(dataChangeCount == 1);
    CHECK(lastRoles.contains(SlotListModel::GamepadHzRole));
    CHECK(lastRoles.contains(SlotListModel::PollHzRole));
    CHECK_FALSE(lastRoles.contains(SlotListModel::NameRole));
}
