// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free domain types and display-mode selection for GameStream /
// Moonlight HTTP XML responses. XML parsing lives in
// source/moonlight/MoonlightXmlParser.{h,cpp} (dish_io, QXmlStreamReader).

#pragma once

#include "core/moonlight/MoonlightProtocol.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::moonxml {

// The application-level result every reply carries on its root element,
// independent of the HTTP status the transport reported.
struct Status {
    int code = 200;
    std::string message;
    bool resume = false;

    bool ok() const { return code >= 200 && code <= 299; }

    bool appAlreadyRunning() const {
        if (ok()) { return false; }
        constexpr std::string_view kNeedle = "already running";
        if (message.size() < kNeedle.size()) { return false; }
        const auto lower = [](char c) {
            return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        };
        for (std::size_t i = 0; i + kNeedle.size() <= message.size(); ++i) {
            std::size_t j = 0;
            while (j < kNeedle.size() && lower(message[i + j]) == kNeedle[j]) { ++j; }
            if (j == kNeedle.size()) { return true; }
        }
        return false;
    }
};

// One <SupportedDisplayMode><DisplayMode> row from /serverinfo.
struct DisplayMode {
    int width = 0;
    int height = 0;
    int refreshRate = 0;
};

// GET /serverinfo.
struct ServerInfo {
    std::string hostname;
    std::string uuid;
    std::string appVersion;
    std::string state; // e.g. SUNSHINE_SERVER_FREE / _BUSY
    int httpsPort = 0;
    int externalPort = 0;
    int pairStatus = 0;
    int currentGame = 0;
    std::string mac;
    std::uint32_t serverCodecModeSupport = 0U;
    std::uint32_t permission = 0U;
    bool supportsOtpPair = false;
    bool supportsVirtualDisplay = false;
    bool supportsDoubleRefresh = false;
    moonproto::HostVendor vendor = moonproto::HostVendor::Unknown;
    std::vector<DisplayMode> displayModes;

    bool busy() const { return state.find("_SERVER_BUSY") != std::string::npos; }

    bool isApolloViewOnly() const noexcept {
        return vendor == moonproto::HostVendor::Apollo && permission != 0U &&
               (permission & 0x00FF0000U) == 0U;
    }
};

// The advertised mode closest to the host's own display: largest area, then
// highest refresh rate at that size.
inline std::optional<DisplayMode> preferredDisplayMode(const std::vector<DisplayMode>& modes) {
    std::optional<DisplayMode> best;
    for (const auto& mode : modes) {
        if (mode.width <= 0 || mode.height <= 0) { continue; }
        if (!best) {
            best = mode;
            continue;
        }
        const long area = static_cast<long>(mode.width) * mode.height;
        const long bestArea = static_cast<long>(best->width) * best->height;
        if (area > bestArea || (area == bestArea && mode.refreshRate > best->refreshRate)) {
            best = mode;
        }
    }
    return best;
}

// GET /applist rows.
struct AppEntry {
    std::string title;
    std::string id;
    bool hdrSupported = false;
};

// GET /launch and /resume.
struct LaunchResult {
    std::string rtspHost;
    int rtspPort = 0;
    bool launched = false;
};

} // namespace dish::moonxml
