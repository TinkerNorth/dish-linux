// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The binding pages seed their Rumble switch from isEnabled() (App.rumbleEnabledFor
// forwards to it), so what these read back is what the user sees when a page
// reopens.

#include "repository/SlotToggleRepository.h"
#include "source/store/SlotToggleStore.h"

#include "QSettingsFixture.h"

#include <catch2/catch_test_macros.hpp>

using dish::repository::SlotToggleRepository;
using dish::source::RumbleEnabledStore;
using dish::test::makeSharedSettings;

namespace {

const QString kRumbleKey = QStringLiteral("rumble_preferences");

} // namespace

TEST_CASE("a slot the user never switched rumbles", "[rumble-store]") {
    SlotToggleRepository repo(kRumbleKey, makeSharedSettings());
    const RumbleEnabledStore store(&repo);
    CHECK(store.isEnabled("never-switched"));
    CHECK(RumbleEnabledStore::kDefaultEnabled);
}

TEST_CASE("switching rumble off persists it and republishes the state", "[rumble-store]") {
    SlotToggleRepository repo(kRumbleKey, makeSharedSettings());
    RumbleEnabledStore store(&repo);

    store.setEnabled("9", false);

    REQUIRE(repo.get("9").has_value());
    CHECK_FALSE(repo.get("9")->enabled);
    CHECK_FALSE(store.state().value().at("9"));
    CHECK_FALSE(store.isEnabled("9"));
}

TEST_CASE("each slot's rumble switch survives a restart of the store", "[rumble-store]") {
    const auto settings = makeSharedSettings();
    {
        SlotToggleRepository repo(kRumbleKey, settings);
        RumbleEnabledStore store(&repo);
        store.setEnabled("9", false);
        store.setEnabled("sdl:1", false);
        store.setEnabled("sdl:1", true);
    }
    SlotToggleRepository repo(kRumbleKey, settings);
    const RumbleEnabledStore restarted(&repo);
    CHECK_FALSE(restarted.isEnabled("9"));
    CHECK(restarted.isEnabled("sdl:1"));
    CHECK(restarted.isEnabled("never-switched"));
}

TEST_CASE("a forgotten slot rumbles again, and stays forgotten across a restart",
          "[rumble-store]") {
    const auto settings = makeSharedSettings();
    {
        SlotToggleRepository repo(kRumbleKey, settings);
        RumbleEnabledStore store(&repo);
        store.setEnabled("9", false);

        store.forget("9");

        CHECK(store.isEnabled("9"));
        CHECK(store.state().value().count("9") == 0);
    }
    SlotToggleRepository repo(kRumbleKey, settings);
    const RumbleEnabledStore restarted(&repo);
    CHECK(restarted.isEnabled("9"));
}
