// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The updater's version grammar. Pure Qt-free C++20 test.

#include "core/update/UpdateVersion.h"

#include <catch2/catch_test_macros.hpp>

#include <string_view>

using dish::update::compareVersions;
using dish::update::isStrictlyNewer;
using dish::update::isValidVersion;
using dish::update::UpdateVersion;

TEST_CASE("update version: the strict triple parses", "[update][version]") {
    REQUIRE(UpdateVersion::parse("0.0.0").has_value());
    CHECK(*UpdateVersion::parse("0.1.0") == UpdateVersion{0, 1, 0});
    CHECK(*UpdateVersion::parse("1.2.3") == UpdateVersion{1, 2, 3});
    CHECK(*UpdateVersion::parse("10.20.30") == UpdateVersion{10, 20, 30});
    CHECK(*UpdateVersion::parse("01.02.03") == UpdateVersion{1, 2, 3});
    CHECK(*UpdateVersion::parse("2147483647.0.0") == UpdateVersion{2147483647, 0, 0});
    CHECK(isValidVersion("0.2.0"));
}

TEST_CASE("update version: anything the permalink never carries is rejected", "[update][version]") {
    for (const char* text : {"",
                             "1",
                             "1.2",
                             "1.2.3.4",
                             "1.2.",
                             ".2.3",
                             "1..3",
                             "v1.2.3",
                             "V1.2.3",
                             "1.2.3-rc1",
                             "1.2.3-alpha.1",
                             "1.2.3+build7",
                             " 1.2.3",
                             "1.2.3 ",
                             "1.2. 3",
                             "+1.2.3",
                             "-1.2.3",
                             "1.2.x",
                             "latest",
                             "0x1.0.0",
                             "2147483648.0.0",
                             "99999999999.0.0"}) {
        INFO("version: " << text);
        CHECK_FALSE(UpdateVersion::parse(text).has_value());
        CHECK_FALSE(isValidVersion(text));
    }
    // Non-ASCII UTF-8 fullwidth digits must be rejected.
    CHECK_FALSE(isValidVersion("\xEF\xBC\x91.\xEF\xBC\x92.\xEF\xBC\x93"));
}

TEST_CASE("update version: ordering is by triple, not by text", "[update][version]") {
    CHECK(UpdateVersion{0, 9, 0} < UpdateVersion{0, 10, 0}); // the lexicographic trap
    CHECK(UpdateVersion{1, 0, 0} > UpdateVersion{0, 99, 99});
    CHECK(UpdateVersion{1, 2, 3} == UpdateVersion{1, 2, 3});
    CHECK(UpdateVersion{1, 2, 3} != UpdateVersion{1, 3, 2});
    CHECK(UpdateVersion{1, 2, 3} <= UpdateVersion{1, 2, 3});
    CHECK(UpdateVersion{1, 2, 3} >= UpdateVersion{1, 2, 3});
    CHECK_FALSE(UpdateVersion{1, 2, 3} < UpdateVersion{1, 2, 3});
    CHECK_FALSE(UpdateVersion{1, 2, 3} > UpdateVersion{1, 2, 3});
    CHECK(UpdateVersion{2, 0, 0} > UpdateVersion{1, 99, 99});
    CHECK(UpdateVersion{1, 3, 0} > UpdateVersion{1, 2, 99});
    CHECK(UpdateVersion{1, 2, 4} > UpdateVersion{1, 2, 3});
}

TEST_CASE("update version: compareVersions is strcmp-shaped and total on valid input",
          "[update][version]") {
    CHECK(compareVersions("0.2.0", "0.2.0") == 0);
    CHECK(*compareVersions("0.2.1", "0.2.0") > 0);
    CHECK(*compareVersions("0.2.0", "0.2.1") < 0);
    CHECK(*compareVersions("0.10.0", "0.9.0") > 0);
    CHECK(compareVersions("01.2.3", "1.2.3") == 0);
    CHECK_FALSE(compareVersions("0.2", "0.2.0").has_value());
    CHECK_FALSE(compareVersions("0.2.0", "v0.2.0").has_value());
    CHECK_FALSE(compareVersions("", "").has_value());
}

TEST_CASE("update version: isStrictlyNewer is the stage-and-apply gate", "[update][version]") {
    CHECK(isStrictlyNewer("0.2.0", "0.1.0"));
    CHECK(isStrictlyNewer("0.10.0", "0.9.9"));
    CHECK(isStrictlyNewer("1.0.0", "0.99.99"));
    CHECK_FALSE(isStrictlyNewer("0.2.0", "0.2.0"));
    CHECK_FALSE(isStrictlyNewer("0.1.0", "0.2.0"));
    CHECK_FALSE(isStrictlyNewer("garbage", "0.1.0"));
    CHECK_FALSE(isStrictlyNewer("99.0.0-rc1", "0.1.0"));
    CHECK_FALSE(isStrictlyNewer("0.2.0", "garbage"));
    CHECK_FALSE(isStrictlyNewer("", ""));
}
