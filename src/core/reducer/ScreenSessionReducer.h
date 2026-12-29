// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Protocol 6/7/8 screen-session helpers: join display target fallback
// ladder and audio-route token normalization between Protocol v8 and legacy v6.
// Zero Qt!

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace dish::reducer {

struct JoinStreamCandidate {
    std::string streamId;
    std::string displayId;
};

struct JoinSessionCandidate {
    std::string displayId;
    bool joinable = false;
    bool isOwn = false;
};

struct JoinDisplayCandidate {
    std::string id;
    int attachCount = 0;
    bool primary = false;
};

// 5-tier Protocol v8 Join target display selector (MS-LIN-04):
//   1. Explicit streamId in active streams
//   2. Explicit displayId in sessions or displays
//   3. First joinable other-viewer session
//   4. First display currently in use (attachCount > 0)
//   5. Primary display fallback
[[nodiscard]] inline std::string
selectJoinTargetDisplayId(std::string_view streamOrDisplayId,
                          const std::vector<JoinStreamCandidate>& streams,
                          const std::vector<JoinSessionCandidate>& sessions,
                          const std::vector<JoinDisplayCandidate>& displays) {
    if (!streamOrDisplayId.empty()) {
        for (const auto& st : streams) {
            if (st.streamId == streamOrDisplayId && !st.displayId.empty()) { return st.displayId; }
        }
        for (const auto& s : sessions) {
            if (s.displayId == streamOrDisplayId) { return s.displayId; }
        }
        for (const auto& d : displays) {
            if (d.id == streamOrDisplayId) { return d.id; }
        }
    }
    for (const auto& s : sessions) {
        if (s.joinable && !s.isOwn && !s.displayId.empty()) { return s.displayId; }
    }
    for (const auto& d : displays) {
        if (d.attachCount > 0 && !d.id.empty()) { return d.id; }
    }
    for (const auto& d : displays) {
        if (d.primary && !d.id.empty()) { return d.id; }
    }
    return {};
}

[[nodiscard]] inline std::string
selectTakeOverTargetDisplayId(std::string_view streamId,
                              const std::vector<JoinStreamCandidate>& streams,
                              const std::vector<JoinSessionCandidate>& sessions) {
    if (!streamId.empty()) {
        for (const auto& st : streams) {
            if (st.streamId == streamId && !st.displayId.empty()) { return st.displayId; }
        }
    }
    for (const auto& s : sessions) {
        if (!s.isOwn && !s.displayId.empty()) { return s.displayId; }
    }
    return {};
}

[[nodiscard]] inline std::string_view normalizeAudioRouteV8(std::string_view route) noexcept {
    if (route == "picture") { return "with_stream"; }
    if (route == "self") { return "device_only"; }
    if (route == "none") { return "off"; }
    return route;
}

[[nodiscard]] inline bool isValidAudioRouteV8(std::string_view v8Route) noexcept {
    return v8Route == "with_stream" || v8Route == "device_only" || v8Route == "pc_only" ||
           v8Route == "both" || v8Route == "off";
}

[[nodiscard]] inline std::string_view legacyAudioRouteForV8(std::string_view v8Route,
                                                            std::string_view fallback) noexcept {
    if (v8Route == "with_stream" || v8Route == "both") { return "picture"; }
    if (v8Route == "device_only") { return "self"; }
    if (v8Route == "off" || v8Route == "pc_only") { return "none"; }
    return fallback;
}

} // namespace dish::reducer
