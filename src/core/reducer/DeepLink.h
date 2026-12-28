// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Strict allowlist parser for dish:// deep links (N-12), desktop quicklist
// actions, and launch CLI arguments. Pure and Qt-free.
//
// Zero-auto-mutation security law: deep links may only navigate to read-only
// destinations, trigger a read-only LAN discovery rescan, or open the Custom
// connection dialog prefilled for explicit user review. A URI can never pair,
// bind, unbind, forget, connect, or flip a setting.

#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

    bool operator==(const DeepLink& o) const {
        return target == o.target && id == o.id && address == o.address &&
               transport == o.transport && name == o.name && pin == o.pin && udpPort == o.udpPort;
    }
    bool operator!=(const DeepLink& o) const { return !(*this == o); }
};

struct LaunchOptions {
    bool startInBackground = false;
    bool handheldMode = false;
    std::string rawUri;
    std::optional<DeepLink> deepLink;

    bool operator==(const LaunchOptions& o) const {
        return startInBackground == o.startInBackground && handheldMode == o.handheldMode &&
               rawUri == o.rawUri && deepLink == o.deepLink;
    }
    bool operator!=(const LaunchOptions& o) const { return !(*this == o); }
};

namespace detail {

inline char asciiLower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') { return static_cast<char>(c - 'A' + 'a'); }
    return c;
}

inline std::string toAsciiLower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char c : sv) { out.push_back(asciiLower(c)); }
    return out;
}

inline bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) { return false; }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (asciiLower(text[i]) != asciiLower(prefix[i])) { return false; }
    }
    return true;
}

inline bool hasControlChar(std::string_view sv) noexcept {
    for (const char c : sv) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20u || u == 0x7Fu) { return true; }
    }
    return false;
}

inline std::optional<std::uint8_t> hexNibble(char c) noexcept {
    if (c >= '0' && c <= '9') { return static_cast<std::uint8_t>(c - '0'); }
    if (c >= 'a' && c <= 'f') { return static_cast<std::uint8_t>(c - 'a' + 10); }
    if (c >= 'A' && c <= 'F') { return static_cast<std::uint8_t>(c - 'A' + 10); }
    return std::nullopt;
}

inline std::optional<std::string> percentDecode(std::string_view input, bool plusAsSpace) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        const char c = input[i];
        if (c == '+') {
            out.push_back(plusAsSpace ? ' ' : '+');
            ++i;
            continue;
        }
        if (c == '%') {
            if (i + 2 >= input.size()) { return std::nullopt; }
            const auto hi = hexNibble(input[i + 1]);
            const auto lo = hexNibble(input[i + 2]);
            if (!hi.has_value() || !lo.has_value()) { return std::nullopt; }
            const auto byte = static_cast<std::uint8_t>((static_cast<unsigned int>(*hi) << 4u) |
                                                        static_cast<unsigned int>(*lo));
            if (byte < 0x20u || byte == 0x7Fu) { return std::nullopt; }
            out.push_back(static_cast<char>(byte));
            i += 3;
            continue;
        }
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20u || u == 0x7Fu) { return std::nullopt; }
        out.push_back(c);
        ++i;
    }
    return out;
}

inline bool isSafeObjectId(std::string_view id) noexcept {
    if (id.empty() || id.size() > kMaxDeepLinkIdLength) { return false; }
    if (id == "." || id == "..") { return false; }
    for (const char c : id) {
        if (c == '/' || c == '\\') { return false; }
    }
    return !hasControlChar(id);
}

inline std::string_view trimTrailingSlashes(std::string_view sv) noexcept {
    while (!sv.empty() && sv.back() == '/') { sv.remove_suffix(1); }
    return sv;
}

inline std::optional<int> parseStrictPort(std::string_view sv) noexcept {
    if (sv.empty() || sv.size() > 5U) { return std::nullopt; }
    int value = 0;
    for (const char c : sv) {
        if (c < '0' || c > '9') { return std::nullopt; }
        value = value * 10 + (c - '0');
    }
    if (value < 1 || value > 65535) { return std::nullopt; }
    return value;
}

inline bool isStrictPinDigits(std::string_view sv) noexcept {
    if (sv.size() < 4U || sv.size() > 8U) { return false; }
    for (const char c : sv) {
        if (c < '0' || c > '9') { return false; }
    }
    return true;
}

inline std::optional<std::string> extractQuerySlotId(std::string_view query) {
    std::size_t pos = 0;
    while (pos < query.size()) {
        const std::size_t amp = query.find('&', pos);
        const std::string_view pair =
            amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
        pos = amp == std::string_view::npos ? query.size() : amp + 1;
        if (pair.empty()) { continue; }
        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) { continue; }
        if (toAsciiLower(pair.substr(0, eq)) == "slot") {
            const auto decoded = percentDecode(pair.substr(eq + 1), /*plusAsSpace=*/false);
            if (decoded.has_value() && isSafeObjectId(*decoded)) { return decoded; }
        }
    }
    return std::nullopt;
}

} // namespace detail

inline std::optional<DeepLink> parseDesktopAction(std::string_view actionName) {
    const std::string lower = detail::toAsciiLower(actionName);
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

inline std::optional<DeepLink> parseDeepLink(std::string_view rawUri) {
    if (rawUri.empty() || rawUri.size() > kMaxDeepLinkLength) { return std::nullopt; }
    if (detail::hasControlChar(rawUri)) { return std::nullopt; }
    if (!detail::startsWithIgnoreCase(rawUri, "dish://")) { return std::nullopt; }

    std::string_view rest = rawUri.substr(7);
    // Strip optional fragment.
    if (const std::size_t hashPos = rest.find('#'); hashPos != std::string_view::npos) {
        rest = rest.substr(0, hashPos);
    }

    std::string_view query;
    if (const std::size_t qPos = rest.find('?'); qPos != std::string_view::npos) {
        query = rest.substr(qPos + 1);
        rest = rest.substr(0, qPos);
    }

    // Split into host (first segment) and optional remainder path.
    std::string_view host;
    std::string_view path;
    if (const std::size_t slashPos = rest.find('/'); slashPos != std::string_view::npos) {
        host = rest.substr(0, slashPos);
        path = rest.substr(slashPos + 1);
    } else {
        host = rest;
    }

    // Reject authority userinfo or port syntax (e.g. dish://user@host or dish://home:80).
    if (host.find('@') != std::string_view::npos || host.find(':') != std::string_view::npos) {
        return std::nullopt;
    }

    const std::string route = detail::toAsciiLower(host);
    const std::string_view cleanPath = detail::trimTrailingSlashes(path);

    if (route.empty() || route == "home") {
        if (!cleanPath.empty()) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::Home, {}, {}, "auto", {}, {}, 0};
    }
    if (route == "bindings") {
        if (cleanPath.empty()) {
            if (const auto slot = detail::extractQuerySlotId(query); slot.has_value()) {
                return DeepLink{DeepLinkTarget::BindingDetail, *slot, {}, "auto", {}, {}, 0};
            }
            return DeepLink{DeepLinkTarget::Home, {}, {}, "auto", {}, {}, 0};
        }
        if (cleanPath.find('/') != std::string_view::npos) { return std::nullopt; }
        const auto decoded = detail::percentDecode(cleanPath, /*plusAsSpace=*/false);
        if (!decoded.has_value() || !detail::isSafeObjectId(*decoded)) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::BindingDetail, *decoded, {}, "auto", {}, {}, 0};
    }
    if (route == "controllers") {
        if (cleanPath.empty()) {
            if (const auto slot = detail::extractQuerySlotId(query); slot.has_value()) {
                return DeepLink{DeepLinkTarget::ControllerDetail, *slot, {}, "auto", {}, {}, 0};
            }
            return DeepLink{DeepLinkTarget::Controllers, {}, {}, "auto", {}, {}, 0};
        }
        if (cleanPath.find('/') != std::string_view::npos) { return std::nullopt; }
        const auto decoded = detail::percentDecode(cleanPath, /*plusAsSpace=*/false);
        if (!decoded.has_value() || !detail::isSafeObjectId(*decoded)) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::ControllerDetail, *decoded, {}, "auto", {}, {}, 0};
    }
    if (route == "connections") {
        if (cleanPath.empty()) {
            return DeepLink{DeepLinkTarget::Connections, {}, {}, "auto", {}, {}, 0};
        }
        if (cleanPath.find('/') != std::string_view::npos) { return std::nullopt; }
        const auto decoded = detail::percentDecode(cleanPath, /*plusAsSpace=*/false);
        if (!decoded.has_value() || !detail::isSafeObjectId(*decoded)) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::PcDetail, *decoded, {}, "auto", {}, {}, 0};
    }
    if (route == "settings") {
        if (!cleanPath.empty()) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::Settings, {}, {}, "auto", {}, {}, 0};
    }
    if (route == "diagnostics") {
        if (!cleanPath.empty()) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::Diagnostics, {}, {}, "auto", {}, {}, 0};
    }
    if (route == "setup") {
        if (!cleanPath.empty()) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::Setup, {}, {}, "auto", {}, {}, 0};
    }
    if (route == "scan") {
        if (!cleanPath.empty()) { return std::nullopt; }
        return DeepLink{DeepLinkTarget::Scan, {}, {}, "auto", {}, {}, 0};
    }
    if (route == "binding" || route == "controller" || route == "pc") {
        if (cleanPath.empty() || cleanPath.find('/') != std::string_view::npos) {
            return std::nullopt;
        }
        const auto decoded = detail::percentDecode(cleanPath, /*plusAsSpace=*/false);
        if (!decoded.has_value() || !detail::isSafeObjectId(*decoded)) { return std::nullopt; }
        const DeepLinkTarget target = route == "binding"      ? DeepLinkTarget::BindingDetail
                                      : route == "controller" ? DeepLinkTarget::ControllerDetail
                                                              : DeepLinkTarget::PcDetail;
        return DeepLink{target, *decoded, {}, "auto", {}, {}, 0};
    }
    if (route == "pair-relay") {
        if (!cleanPath.empty()) { return std::nullopt; }
        DeepLink link;
        link.target = DeepLinkTarget::PairRelay;
        link.transport = "satellite";
        std::size_t pos = 0;
        while (pos < query.size()) {
            const std::size_t amp = query.find('&', pos);
            const std::string_view pair =
                amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
            pos = amp == std::string_view::npos ? query.size() : amp + 1;
            if (pair.empty()) { continue; }
            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) { continue; }
            const std::string key = detail::toAsciiLower(pair.substr(0, eq));
            const auto val = detail::percentDecode(pair.substr(eq + 1), /*plusAsSpace=*/true);
            if (!val.has_value() || val->size() > 255U) { return std::nullopt; }
            if (key == "v") {
                if (*val != "1") { return std::nullopt; }
            } else if (key == "host" || key == "address") {
                if (val->size() <= kMaxDeepLinkAddressLength) { link.address = *val; }
            } else if (key == "name" || key == "pc") {
                if (val->size() <= kMaxDeepLinkNameLength) { link.name = *val; }
            } else if (key == "pin" || key == "code") {
                if (!detail::isStrictPinDigits(*val)) { return std::nullopt; }
                link.pin = *val;
            } else if (key == "protocol" || key == "transport") {
                const std::string p = detail::toAsciiLower(*val);
                if (p == "satellite" || p == "moonlight") {
                    link.transport = p;
                } else {
                    return std::nullopt;
                }
            }
        }
        if (link.pin.empty() || (link.address.empty() && link.name.empty())) {
            return std::nullopt;
        }
        return link;
    }
    if (route == "custom-connection") {
        if (!cleanPath.empty()) { return std::nullopt; }
        DeepLink link;
        link.target = DeepLinkTarget::CustomConnection;
        link.transport = "auto";
        std::string hostParam;
        std::string portParam;
        std::size_t pos = 0;
        while (pos < query.size()) {
            const std::size_t amp = query.find('&', pos);
            const std::string_view pair =
                amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
            pos = amp == std::string_view::npos ? query.size() : amp + 1;
            if (pair.empty()) { continue; }
            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) { continue; }
            const std::string key = detail::toAsciiLower(pair.substr(0, eq));
            const auto val = detail::percentDecode(pair.substr(eq + 1), /*plusAsSpace=*/true);
            if (!val.has_value()) { return std::nullopt; }
            if (key == "address") {
                if (val->size() <= kMaxDeepLinkAddressLength) { link.address = *val; }
            } else if (key == "host") {
                if (val->size() <= kMaxDeepLinkAddressLength) { hostParam = *val; }
            } else if (key == "port") {
                if (detail::parseStrictPort(*val).has_value()) { portParam = *val; }
            } else if (key == "udp" || key == "udpport") {
                if (const auto p = detail::parseStrictPort(*val); p.has_value()) {
                    link.udpPort = *p;
                }
            } else if (key == "transport" || key == "protocol") {
                const std::string t = detail::toAsciiLower(*val);
                if (t == "auto" || t == "satellite" || t == "moonlight") { link.transport = t; }
            } else if (key == "name") {
                if (val->size() <= kMaxDeepLinkNameLength) { link.name = *val; }
            }
        }
        if (link.address.empty() && !hostParam.empty()) { link.address = hostParam; }
        if (!link.address.empty() && !portParam.empty()) {
            const std::size_t firstColon = link.address.find(':');
            const std::size_t lastColon = link.address.rfind(':');
            const bool isBareIpv6 = firstColon != std::string::npos && firstColon != lastColon &&
                                    link.address.front() != '[';
            if (isBareIpv6) {
                const std::string combined = "[" + link.address + "]:" + portParam;
                if (combined.size() <= kMaxDeepLinkAddressLength) { link.address = combined; }
            } else {
                const bool lacksPort =
                    firstColon == std::string::npos || link.address.back() == ']';
                if (lacksPort) {
                    const std::string combined = link.address + ":" + portParam;
                    if (combined.size() <= kMaxDeepLinkAddressLength) { link.address = combined; }
                }
            }
        }
        return link;
    }

    return std::nullopt;
}

inline LaunchOptions parseLaunchArgs(const std::vector<std::string>& args) {
    LaunchOptions out;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--background") {
            out.startInBackground = true;
            continue;
        }
        if (arg == "--handheld" || arg == "--gamescope") {
            out.handheldMode = true;
            continue;
        }
        if (out.rawUri.empty() && detail::startsWithIgnoreCase(arg, "dish://")) {
            out.rawUri = arg;
            out.deepLink = parseDeepLink(arg);
        }
    }
    return out;
}

} // namespace dish::reducer
