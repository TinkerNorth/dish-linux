// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/steam/SteamShortcutVdf.h"

#include "core/Bits.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace dish::steam {

namespace {

constexpr std::uint8_t kVdfMap = 0x00U;
constexpr std::uint8_t kVdfString = 0x01U;
constexpr std::uint8_t kVdfInt32 = 0x02U;
constexpr std::uint8_t kVdfEnd = 0x08U;

std::uint32_t crc32Update(std::uint32_t crc, const std::uint8_t* data, std::size_t len) noexcept {
    crc = ~crc;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const auto mask = static_cast<std::uint32_t>(-(static_cast<std::int32_t>(crc & 1U)));
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) { return false; }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool readCString(const std::uint8_t* data, std::size_t len, std::size_t& pos, std::string& out) {
    const std::size_t start = pos;
    while (pos < len && data[pos] != 0U) { ++pos; }
    if (pos >= len) { return false; }
    out.assign(reinterpret_cast<const char*>(data + start), pos - start);
    ++pos; // consume NUL
    return true;
}

bool skipMap(const std::uint8_t* data, std::size_t len, std::size_t& pos, int depth) {
    if (depth > 16) { return false; }
    while (pos < len) {
        const std::uint8_t type = data[pos++];
        if (type == kVdfEnd) { return true; }
        std::string key;
        if (!readCString(data, len, pos, key)) { return false; }
        if (type == kVdfMap) {
            if (!skipMap(data, len, pos, depth + 1)) { return false; }
        } else if (type == kVdfString) {
            std::string val;
            if (!readCString(data, len, pos, val)) { return false; }
        } else if (type == kVdfInt32) {
            if (pos + 4U > len) { return false; }
            pos += 4U;
        } else {
            return false;
        }
    }
    return false;
}

void writeCString(std::vector<std::uint8_t>& out, std::string_view s) {
    out.insert(out.end(), s.begin(), s.end());
    out.push_back(0U);
}

void writeStringField(std::vector<std::uint8_t>& out, std::string_view key, std::string_view val) {
    out.push_back(kVdfString);
    writeCString(out, key);
    writeCString(out, val);
}

void writeIntField(std::vector<std::uint8_t>& out, std::string_view key, std::uint32_t val) {
    out.push_back(kVdfInt32);
    writeCString(out, key);
    std::uint8_t buf[4]{};
    bits::storeLe32(buf, val);
    out.insert(out.end(), buf, buf + 4);
}

} // namespace

std::uint32_t computeShortcutAppId(std::string_view exe, std::string_view appName) noexcept {
    std::uint32_t crc = 0U;
    crc = crc32Update(crc, reinterpret_cast<const std::uint8_t*>(exe.data()), exe.size());
    crc = crc32Update(crc, reinterpret_cast<const std::uint8_t*>(appName.data()), appName.size());
    return crc | 0x80000000U;
}

std::optional<std::vector<ShortcutEntry>> parseShortcutsVdf(const std::uint8_t* data,
                                                            std::size_t len) {
    std::vector<ShortcutEntry> out;
    if (data == nullptr || len == 0U) { return out; }

    std::size_t pos = 0U;
    if (data[pos++] != kVdfMap) { return std::nullopt; }
    std::string rootName;
    if (!readCString(data, len, pos, rootName) || !iequals(rootName, "shortcuts")) {
        return std::nullopt;
    }

    while (pos < len) {
        const std::uint8_t type = data[pos++];
        if (type == kVdfEnd) { break; }
        if (type != kVdfMap) { return std::nullopt; }
        std::string idxKey;
        if (!readCString(data, len, pos, idxKey)) { return std::nullopt; }

        ShortcutEntry entry;
        while (pos < len) {
            const std::uint8_t ftype = data[pos++];
            if (ftype == kVdfEnd) { break; }
            std::string fkey;
            if (!readCString(data, len, pos, fkey)) { return std::nullopt; }
            if (ftype == kVdfString) {
                const std::size_t valStart = pos;
                std::string fval;
                if (!readCString(data, len, pos, fval)) { return std::nullopt; }
                if (iequals(fkey, "AppName")) {
                    entry.appName = std::move(fval);
                } else if (iequals(fkey, "Exe")) {
                    entry.exe = std::move(fval);
                } else if (iequals(fkey, "StartDir")) {
                    entry.startDir = std::move(fval);
                } else if (iequals(fkey, "icon")) {
                    entry.icon = std::move(fval);
                } else if (iequals(fkey, "LaunchOptions")) {
                    entry.launchOptions = std::move(fval);
                } else {
                    RawVdfField extra;
                    extra.type = VdfFieldType::String;
                    extra.key = std::move(fkey);
                    extra.rawPayload.assign(data + valStart, data + pos);
                    entry.extraFields.push_back(std::move(extra));
                }
            } else if (ftype == kVdfInt32) {
                if (pos + 4U > len) { return std::nullopt; }
                const std::size_t valStart = pos;
                const std::uint32_t ival = bits::loadLe32(data + pos);
                pos += 4U;
                if (iequals(fkey, "appid")) {
                    entry.appId = ival;
                } else if (iequals(fkey, "IsHidden")) {
                    entry.isHidden = ival != 0U;
                } else if (iequals(fkey, "AllowDesktopConfig")) {
                    entry.allowDesktopConfig = ival != 0U;
                } else if (iequals(fkey, "AllowOverlay")) {
                    entry.allowOverlay = ival != 0U;
                } else if (iequals(fkey, "OpenVR")) {
                    entry.openVr = ival != 0U;
                } else if (iequals(fkey, "Devkit")) {
                    entry.devkit = ival != 0U;
                } else {
                    RawVdfField extra;
                    extra.type = VdfFieldType::Int32;
                    extra.key = std::move(fkey);
                    extra.rawPayload.assign(data + valStart, data + pos);
                    entry.extraFields.push_back(std::move(extra));
                }
            } else if (ftype == kVdfMap) {
                if (iequals(fkey, "tags")) {
                    while (pos < len) {
                        const std::uint8_t ttype = data[pos++];
                        if (ttype == kVdfEnd) { break; }
                        std::string tkey;
                        if (!readCString(data, len, pos, tkey)) { return std::nullopt; }
                        if (ttype == kVdfString) {
                            std::string tval;
                            if (!readCString(data, len, pos, tval)) { return std::nullopt; }
                            entry.tags.push_back(std::move(tval));
                        } else if (ttype == kVdfInt32) {
                            if (pos + 4U > len) { return std::nullopt; }
                            pos += 4U;
                        } else if (ttype == kVdfMap) {
                            if (!skipMap(data, len, pos, 1)) { return std::nullopt; }
                        } else {
                            return std::nullopt;
                        }
                    }
                } else {
                    const std::size_t mapStart = pos;
                    if (!skipMap(data, len, pos, 1)) { return std::nullopt; }
                    RawVdfField extra;
                    extra.type = VdfFieldType::SubMap;
                    extra.key = std::move(fkey);
                    extra.rawPayload.assign(data + mapStart, data + pos);
                    entry.extraFields.push_back(std::move(extra));
                }
            } else {
                return std::nullopt;
            }
        }
        if (entry.appId == 0U && !entry.exe.empty()) {
            entry.appId = computeShortcutAppId(entry.exe, entry.appName);
        }
        out.push_back(std::move(entry));
    }

    return out;
}

std::vector<std::uint8_t> serializeShortcutsVdf(const std::vector<ShortcutEntry>& entries) {
    std::vector<std::uint8_t> out;
    out.reserve(64U + (entries.size() * 256U));
    out.push_back(kVdfMap);
    writeCString(out, "shortcuts");

    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        const auto hasExtra = [&](std::string_view key) {
            return std::any_of(e.extraFields.begin(), e.extraFields.end(),
                               [&](const RawVdfField& f) { return iequals(f.key, key); });
        };
        const std::uint32_t appId =
            e.appId != 0U ? e.appId : computeShortcutAppId(e.exe, e.appName);
        out.push_back(kVdfMap);
        writeCString(out, std::to_string(i));
        writeIntField(out, "appid", appId);
        writeStringField(out, "AppName", e.appName);
        writeStringField(out, "Exe", e.exe);
        writeStringField(out, "StartDir", e.startDir);
        writeStringField(out, "icon", e.icon);
        if (!hasExtra("ShortcutPath")) { writeStringField(out, "ShortcutPath", ""); }
        writeStringField(out, "LaunchOptions", e.launchOptions);
        writeIntField(out, "IsHidden", e.isHidden ? 1U : 0U);
        writeIntField(out, "AllowDesktopConfig", e.allowDesktopConfig ? 1U : 0U);
        writeIntField(out, "AllowOverlay", e.allowOverlay ? 1U : 0U);
        writeIntField(out, "OpenVR", e.openVr ? 1U : 0U);
        writeIntField(out, "Devkit", e.devkit ? 1U : 0U);
        if (!hasExtra("DevkitGameID")) { writeStringField(out, "DevkitGameID", ""); }
        if (!hasExtra("DevkitOverrideAppID")) { writeIntField(out, "DevkitOverrideAppID", 0U); }
        if (!hasExtra("LastPlayTime")) { writeIntField(out, "LastPlayTime", 0U); }
        for (const auto& extra : e.extraFields) {
            out.push_back(static_cast<std::uint8_t>(extra.type));
            writeCString(out, extra.key);
            out.insert(out.end(), extra.rawPayload.begin(), extra.rawPayload.end());
        }
        out.push_back(kVdfMap);
        writeCString(out, "tags");
        for (std::size_t t = 0; t < e.tags.size(); ++t) {
            writeStringField(out, std::to_string(t), e.tags[t]);
        }
        out.push_back(kVdfEnd);
        out.push_back(kVdfEnd);
    }

    out.push_back(kVdfEnd);
    out.push_back(kVdfEnd);
    return out;
}

bool upsertDishShortcut(std::vector<ShortcutEntry>& entries, const ShortcutEntry& entry) {
    ShortcutEntry normalized = entry;
    if (normalized.appId == 0U) {
        normalized.appId = computeShortcutAppId(normalized.exe, normalized.appName);
    }
    for (auto& existing : entries) {
        if (existing.appId == normalized.appId || iequals(existing.appName, normalized.appName)) {
            if (normalized.extraFields.empty() && !existing.extraFields.empty()) {
                normalized.extraFields = std::move(existing.extraFields);
            }
            existing = std::move(normalized);
            return false;
        }
    }
    entries.push_back(std::move(normalized));
    return true;
}

std::string buildSteamInputTemplateVdf() {
    return R"("controller_mappings"
{
	"version"		"3"
	"revision"		"1"
	"title"		"Dish Gamepad + Back Paddles"
	"description"		"Standard gamepad layout with Steam Deck back paddles and dual trackpads forwarded directly to Dish."
	"creator"		"Dish"
	"controller_type"		"controller_neptune"
	"preset"
	{
		"id"		"0"
		"name"		"Default"
		"group_source_bindings"
		{
			"0"		"button_diamond active"
			"1"		"dpad active"
			"2"		"joystick active"
			"3"		"right_joystick active"
			"4"		"left_trigger active"
			"5"		"right_trigger active"
		}
	}
}
)";
}

} // namespace dish::steam
