// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/reducer/SatelliteLinkState.h"

#include <catch2/catch_test_macros.hpp>

using dish::reducer::satelliteLinkState;
using dish::reducer::SatelliteTrust;
using dish::reducer::SessionPresence;
using dish::reducer::UiLinkState;

TEST_CASE("satelliteLinkState: live, linking and faltering presence win over trust and discovery",
          "[linkstate]") {
    for (const SatelliteTrust trust :
         {SatelliteTrust::NotPaired, SatelliteTrust::Paired, SatelliteTrust::Refused}) {
        for (const bool seen : {false, true}) {
            CHECK(satelliteLinkState(SessionPresence::Live, trust, seen) == UiLinkState::Connected);
            CHECK(satelliteLinkState(SessionPresence::Linking, trust, seen) ==
                  UiLinkState::Connecting);
            CHECK(satelliteLinkState(SessionPresence::Faltering, trust, seen) ==
                  UiLinkState::Unstable);
        }
    }
}

TEST_CASE("satelliteLinkState: only a refused satellite is Stale (Needs pairing)", "[linkstate]") {
    CHECK(satelliteLinkState(SessionPresence::Idle, SatelliteTrust::Refused, false) ==
          UiLinkState::Stale);
    CHECK(satelliteLinkState(SessionPresence::Idle, SatelliteTrust::Refused, true) ==
          UiLinkState::Stale);
}

TEST_CASE("satelliteLinkState: idle paired satellite is Ready when seen and Saved when absent",
          "[linkstate]") {
    CHECK(satelliteLinkState(SessionPresence::Idle, SatelliteTrust::Paired, true) ==
          UiLinkState::Ready);
    CHECK(satelliteLinkState(SessionPresence::Idle, SatelliteTrust::Paired, false) ==
          UiLinkState::Saved);
}

TEST_CASE("satelliteLinkState: idle unpaired satellite is Found when seen and Saved when absent",
          "[linkstate]") {
    CHECK(satelliteLinkState(SessionPresence::Idle, SatelliteTrust::NotPaired, true) ==
          UiLinkState::Found);
    CHECK(satelliteLinkState(SessionPresence::Idle, SatelliteTrust::NotPaired, false) ==
          UiLinkState::Saved);
}
