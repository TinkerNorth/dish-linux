// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free Steam binary `shortcuts.vdf` reader/writer, deterministic
// Steam gridId CRC32 calculator, and Steam Input gamepad template generator
// for 1-click "Add Dish to Steam Gaming Mode" (D-100).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::steam {

enum class VdfFieldType : std::uint8_t {
    SubMap = 0x00U,
    String = 0x01U,
    Int32 = 0x02U,
};

// Raw unknown binary VDF field captured during parsing so third-party / Steam
// metadata (LastPlayTime, ShortcutPath, DevkitGameID, DevkitOverrideAppID,
// FlatpakAppID, nested maps) survives shortcuts.vdf round-trip losslessly.
struct RawVdfField {
    VdfFieldType type = VdfFieldType::String;
    std::string key;
    std::vector<std::uint8_t> rawPayload; // exact bytes after key NUL (including terminator)

    bool operator==(const RawVdfField&) const = default;
};

struct ShortcutEntry {
    std::uint32_t appId = 0U;
    std::string appName;
    std::string exe;
    std::string startDir;
    std::string icon;
    std::string launchOptions;
    bool isHidden = false;
    bool allowDesktopConfig = true;
    bool allowOverlay = true;
    bool openVr = false;
    bool devkit = false;
    std::vector<std::string> tags;
    std::vector<RawVdfField> extraFields;
};

// Computes Steam's canonical 32-bit shortcut AppID / gridId:
//   crc32(exe + appName) | 0x80000000
// Steam grid filenames use this unsigned 32-bit decimal integer (e.g.
// `<gridId>p.png`, `<gridId>_hero.png`, `<gridId>_logo.png`).
std::uint32_t computeShortcutAppId(std::string_view exe, std::string_view appName) noexcept;

// Parses a binary Steam `shortcuts.vdf` buffer into entries. Returns nullopt if
// the binary stream is malformed. Empty input returns an empty vector.
std::optional<std::vector<ShortcutEntry>> parseShortcutsVdf(const std::uint8_t* data,
                                                            std::size_t len);

// Serializes `entries` into Steam's canonical binary `shortcuts.vdf` format.
std::vector<std::uint8_t> serializeShortcutsVdf(const std::vector<ShortcutEntry>& entries);

// Upserts `entry` into `entries` (matching existing Dish shortcut by appId or
// case-insensitive appName == "Dish"). Returns true if added, false if updated.
bool upsertDishShortcut(std::vector<ShortcutEntry>& entries, const ShortcutEntry& entry);

// Generates a clean Steam Input Gamepad-with-Back-Grip-Buttons VDF template
// mapping L4/R4/L5/R5 and dual trackpads cleanly for Dish on Steam Deck.
std::string buildSteamInputTemplateVdf();

} // namespace dish::steam
