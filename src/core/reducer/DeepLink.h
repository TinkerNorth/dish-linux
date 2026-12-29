// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free data types and desktop quicklist allowlist for dish:// deep links (N-12).
// URI & CLI parsing lives in source/net/DeepLinkCodec.{h,cpp} (backed by QUrl / QUrlQuery /
// QCommandLineParser).

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dish::reducer {

inline constexpr std::size_t kMaxDeepLinkLength = 512;
inline constexpr std::size_t kMaxDeepLinkIdLength = 128;
inline constexpr std::size_t kMaxDeepLinkAddressLength = 256;
inline constexpr std::size_t kMaxDeepLinkNameLength = 128;

enum class DeepLinkTarget : std::uint8_t {
    Home,
    BindingDetail,
    Controllers,
    ControllerDetail,
    Connections,
    PcDetail,
    Settings,
    Diagnostics,
    Setup,
    Scan,
    CustomConnection,
    PairRelay,
};

struct DeepLink {
    DeepLinkTarget target = DeepLinkTarget::Home;
    std::string id;
    std::string address;
    std::string transport = "auto";
    std::string name;
    std::string pin;
    int udpPort = 0;

    bool operator==(const DeepLink& o) const = default;
};

struct LaunchOptions {
    bool startInBackground = false;
    bool handheldMode = false;
    std::string rawUri;
    std::optional<DeepLink> deepLink;

    bool operator==(const LaunchOptions& o) const = default;
};

inline std::optional<DeepLink> parseDesktopAction(std::string_view actionName) {
    std::string lower;
    lower.reserve(actionName.size());
    for (const char c : actionName) {
        lower.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    if (lower == "connections") {
        return DeepLink{DeepLinkTarget::Connections, {}, {}, "auto", {}, {}, 0};
    }
    if (lower == "controllers") {
        return DeepLink{DeepLinkTarget::Controllers, {}, {}, "auto", {}, {}, 0};
    }
    if (lower == "settings") {
        return DeepLink{DeepLinkTarget::Settings, {}, {}, "auto", {}, {}, 0};
    }
    if (lower == "scan") { return DeepLink{DeepLinkTarget::Scan, {}, {}, "auto", {}, {}, 0}; }
    return std::nullopt;
}

} // namespace dish::reducer
