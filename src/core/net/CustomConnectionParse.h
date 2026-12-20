// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure custom-connection host[:port] + transport parser shared by the unified
// Custom connection dialog and AppViewModel (D-68, D-83.4).

#pragma once

#include "core/net/IpLiterals.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

namespace dish::net {

enum class CustomTransport : std::uint8_t { Auto, Satellite, Moonlight };

enum class CustomAddressError : std::uint8_t {
    None,
    Empty,
    InvalidScheme,
    InvalidAddress,
    MalformedBrackets,
    InvalidPort,
    BareIpv6,
    SatelliteIpv6,
};

struct ParsedCustomConnection {
    bool ok = false;
    CustomTransport transport = CustomTransport::Satellite;
    std::string host;
    int port = 0;
    CustomAddressError error = CustomAddressError::None;

    bool operator==(const ParsedCustomConnection& o) const = default;
};

inline std::string trimAscii(const std::string& raw) {
    std::size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start])) != 0) {
        ++start;
    }
    std::size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1])) != 0) { --end; }
    return raw.substr(start, end - start);
}

inline bool hasWhitespaceOrControl(const std::string& text) {
    for (const char c : text) {
        const auto uc = static_cast<unsigned char>(c);
        if (std::isspace(uc) != 0 || uc < 0x20U || uc == 0x7FU) { return true; }
    }
    return false;
}

inline bool hasUriDelimiter(const std::string& text) {
    for (const char c : text) {
        if (c == '/' || c == '\\' || c == '?' || c == '#' || c == '@') { return true; }
    }
    return false;
}

inline bool parseTcpPort(const std::string& text, int& outPort) {
    if (text.empty() || text.size() > 5) { return false; }
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') { return false; }
        value = value * 10 + (c - '0');
    }
    if (value < 1 || value > 65535) { return false; }
    outPort = value;
    return true;
}

// Validates an optional port field (e.g. Satellite UDP streaming port): empty or
// whitespace-only yields `defaultPort`, otherwise must be an integer in 1..65535.
inline bool parseOptionalPort(const std::string& rawText, int defaultPort, int& outPort) {
    const std::string trimmed = trimAscii(rawText);
    if (trimmed.empty()) {
        if (defaultPort < 1 || defaultPort > 65535) { return false; }
        outPort = defaultPort;
        return true;
    }
    return parseTcpPort(trimmed, outPort);
}

inline ParsedCustomConnection
parseCustomConnection(const std::string& rawAddress,
                      CustomTransport requested = CustomTransport::Auto) {
    const std::string trimmed = trimAscii(rawAddress);
    if (trimmed.empty()) {
        return ParsedCustomConnection{false, requested, {}, 0, CustomAddressError::Empty};
    }

    // Reject URI schemes (e.g. "https://192.168.1.50:9443") immediately so the
    // scheme colon is never misclassified as an IPv6 literal or an invalid port.
    if (trimmed.find("://") != std::string::npos) {
        return ParsedCustomConnection{false, requested, {}, 0, CustomAddressError::InvalidScheme};
    }

    if (hasWhitespaceOrControl(trimmed) || hasUriDelimiter(trimmed)) {
        return ParsedCustomConnection{false, requested, {}, 0, CustomAddressError::InvalidAddress};
    }

    std::string host = trimmed;
    int port = 0;
    const auto colonCount = std::count(trimmed.begin(), trimmed.end(), ':');

    if (trimmed.front() == '[') {
        const auto closeBracket = trimmed.find(']');
        if (closeBracket == std::string::npos || closeBracket <= 1) {
            return ParsedCustomConnection{
                false, requested, {}, 0, CustomAddressError::MalformedBrackets};
        }
        host = trimAscii(trimmed.substr(1, closeBracket - 1));
        if (host.empty() || host.find('[') != std::string::npos ||
            host.find(']') != std::string::npos || !isIpv6Address(host)) {
            return ParsedCustomConnection{
                false, requested, {}, 0, CustomAddressError::MalformedBrackets};
        }
        if (closeBracket + 1 < trimmed.size()) {
            if (trimmed[closeBracket + 1] != ':') {
                return ParsedCustomConnection{
                    false, requested, {}, 0, CustomAddressError::MalformedBrackets};
            }
            if (!parseTcpPort(trimmed.substr(closeBracket + 2), port)) {
                return ParsedCustomConnection{
                    false, requested, {}, 0, CustomAddressError::InvalidPort};
            }
        }
    } else if (trimmed.find('[') != std::string::npos || trimmed.find(']') != std::string::npos) {
        return ParsedCustomConnection{
            false, requested, {}, 0, CustomAddressError::MalformedBrackets};
    } else if (colonCount == 1) {
        const auto colon = trimmed.find(':');
        host = trimAscii(trimmed.substr(0, colon));
        if (host.empty()) {
            return ParsedCustomConnection{
                false, requested, {}, 0, CustomAddressError::MalformedBrackets};
        }
        if (!parseTcpPort(trimmed.substr(colon + 1), port)) {
            return ParsedCustomConnection{false, requested, {}, 0, CustomAddressError::InvalidPort};
        }
    } else if (colonCount > 1) {
        return ParsedCustomConnection{false, requested, {}, 0, CustomAddressError::BareIpv6};
    }

    const bool ipv6 = isIpv6Address(host);
    if (requested == CustomTransport::Satellite) {
        if (ipv6) {
            return ParsedCustomConnection{
                false, CustomTransport::Satellite, {}, 0, CustomAddressError::SatelliteIpv6};
        }
        return ParsedCustomConnection{true, CustomTransport::Satellite, host, port,
                                      CustomAddressError::None};
    }

    if (requested == CustomTransport::Moonlight) {
        return ParsedCustomConnection{true, CustomTransport::Moonlight, host, port,
                                      CustomAddressError::None};
    }

    // Auto transport detection: standard Moonlight ports or IPv6 go to Moonlight;
    // everything else defaults to Satellite.
    if (port == 47989 || port == 47984 || ipv6) {
        return ParsedCustomConnection{true, CustomTransport::Moonlight, host, port,
                                      CustomAddressError::None};
    }
    return ParsedCustomConnection{true, CustomTransport::Satellite, host, port,
                                  CustomAddressError::None};
}

} // namespace dish::net
