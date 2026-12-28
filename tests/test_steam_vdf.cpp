// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SteamShortcutVdf lossless unknown-field round-trip preserving Steam /
// SteamOS metadata (LastPlayTime, ShortcutPath, DevkitGameID,
// DevkitOverrideAppID, FlatpakAppID, nested maps).

#include <catch2/catch_test_macros.hpp>

#include "core/steam/SteamShortcutVdf.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {

void appendCString(std::vector<std::uint8_t>& out, const std::string& s) {
    for (const char c : s) { out.push_back(static_cast<std::uint8_t>(c)); }
    out.push_back(0x00U);
}

void appendInt32(std::vector<std::uint8_t>& out, const std::string& key, std::uint32_t value) {
    out.push_back(0x02U);
    appendCString(out, key);
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
}

void appendString(std::vector<std::uint8_t>& out, const std::string& key, const std::string& val) {
    out.push_back(0x01U);
    appendCString(out, key);
    appendCString(out, val);
}

} // namespace

TEST_CASE("SteamShortcutVdf preserves unknown Steam metadata fields losslessly on round-trip",
          "[steam][vdf]") {
    using namespace dish::steam;

    // Build a realistic Steam shortcuts.vdf with several third-party/SteamOS fields.
    std::vector<std::uint8_t> raw;
    raw.push_back(0x00U);
    appendCString(raw, "shortcuts");
    raw.push_back(0x00U);
    appendCString(raw, "0");
    appendInt32(raw, "appid", 0x91234567U);
    appendString(raw, "AppName", "Heroic Game");
    appendString(raw, "Exe", "\"/usr/bin/flatpak\"");
    appendString(raw, "StartDir", "\"/usr/bin\"");
    appendString(raw, "ShortcutPath", "/home/deck/shortcuts/heroic.desktop");
    appendInt32(raw, "LastPlayTime", 1740123456U);
    appendString(raw, "DevkitGameID", "dev-42");
    appendInt32(raw, "DevkitOverrideAppID", 777U);
    appendString(raw, "FlatpakAppID", "com.heroicgameslauncher.hgl");
    raw.push_back(0x00U);
    appendCString(raw, "tags");
    appendString(raw, "0", "Favorites");
    raw.push_back(0x08U); // end tags
    raw.push_back(0x08U); // end entry 0
    raw.push_back(0x08U); // end shortcuts
    raw.push_back(0x08U); // end root

    const auto parsed = parseShortcutsVdf(raw.data(), raw.size());
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 1U);
    CHECK((*parsed)[0].appName == "Heroic Game");
    REQUIRE((*parsed)[0].extraFields.size() == 5U);

    // Upsert Dish alongside existing shortcut and re-serialize.
    auto entries = *parsed;
    ShortcutEntry dishEntry{};
    dishEntry.appName = "Dish";
    dishEntry.exe = "\"/usr/bin/dish\"";
    dishEntry.startDir = "\"/usr/bin\"";
    dishEntry.appId = computeShortcutAppId(dishEntry.exe, dishEntry.appName);
    CHECK(upsertDishShortcut(entries, dishEntry));

    const auto reserialized = serializeShortcutsVdf(entries);
    const auto reparsed = parseShortcutsVdf(reserialized.data(), reserialized.size());
    REQUIRE(reparsed.has_value());
    REQUIRE(reparsed->size() == 2U);

    const auto& preserved = (*reparsed)[0];
    REQUIRE(preserved.extraFields.size() == 5U);
    CHECK(preserved.extraFields[0].key == "ShortcutPath");
    CHECK(preserved.extraFields[1].key == "LastPlayTime");
    CHECK(preserved.extraFields[2].key == "DevkitGameID");
    CHECK(preserved.extraFields[3].key == "DevkitOverrideAppID");
    CHECK(preserved.extraFields[4].key == "FlatpakAppID");
    CHECK(preserved.extraFields == (*parsed)[0].extraFields);
}
