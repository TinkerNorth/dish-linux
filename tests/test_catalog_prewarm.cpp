// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The once-per-Live-stretch warm rule (android CatalogPrewarmer): a satellite
// is warmed on its Live edge, never re-warmed while the link stays Live, and
// re-armed by a drop so the next reconnect warms again. Pure Qt-free test.

#include "core/reducer/CatalogPrewarm.h"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

using dish::reducer::catalogPrewarmTargets;

TEST_CASE("prewarm: a link entering Live is warmed exactly once", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    const auto first = catalogPrewarmTargets({{"sat-a", true}}, warmed);
    REQUIRE(first.size() == 1);
    CHECK(first[0] == "sat-a");

    // The steady state is free: the same live link never re-warms.
    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).empty());
    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).empty());
}

TEST_CASE("prewarm: a non-live link is never warmed", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    CHECK(catalogPrewarmTargets({{"sat-a", false}}, warmed).empty());
    CHECK(warmed.empty());
}

TEST_CASE("prewarm: a drop re-arms so the next Live warms again", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    REQUIRE(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);

    // Link drops (still known, no longer Live) -> re-armed, nothing to warm.
    CHECK(catalogPrewarmTargets({{"sat-a", false}}, warmed).empty());
    // Reconnect -> a fresh warm.
    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);
}

TEST_CASE("prewarm: a link that vanishes entirely also re-arms", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    REQUIRE(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);
    CHECK(catalogPrewarmTargets({}, warmed).empty());
    CHECK(catalogPrewarmTargets({{"sat-a", true}}, warmed).size() == 1);
}

TEST_CASE("prewarm: links are independent", "[catalog][prewarm]") {
    std::set<std::string> warmed;
    const auto both = catalogPrewarmTargets({{"sat-a", true}, {"sat-b", true}}, warmed);
    CHECK(both.size() == 2);

    // One drops; the other must not re-warm on the next pass.
    CHECK(catalogPrewarmTargets({{"sat-a", false}, {"sat-b", true}}, warmed).empty());
    // Only the dropped one warms on its reconnect.
    const auto again = catalogPrewarmTargets({{"sat-a", true}, {"sat-b", true}}, warmed);
    REQUIRE(again.size() == 1);
    CHECK(again[0] == "sat-a");
}
