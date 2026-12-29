// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/HostAddressParser.h"

#include <QByteArray>
#include <QUrl>

#include <arpa/inet.h>
#include <netinet/in.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <system_error>

namespace dish::net {

namespace {

std::string_view trimAscii(std::string_view raw) noexcept {
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())) != 0) {
        raw.remove_prefix(1);
    }
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())) != 0) {
        raw.remove_suffix(1);
    }
    return raw;
}

bool hasWhitespaceOrControl(std::string_view text) noexcept {
    for (const char c : text) {
        const auto uc = static_cast<unsigned char>(c);
        if (std::isspace(uc) != 0 || uc < 0x20U || uc == 0x7FU) { return true; }
    }
    return false;
}

bool hasUriDelimiter(std::string_view text) noexcept {
    for (const char c : text) {
        if (c == '/' || c == '\\' || c == '?' || c == '#' || c == '@') { return true; }
    }
    return false;
}

// Rejects multi-digit IPv4 octets starting with '0' (e.g. "010.8.8.8", "100.064.0.1"),
// which POSIX inet_aton / WHATWG URL parsers may interpret as octal.
bool hasLeadingZeroOctet(std::string_view dottedQuad) noexcept {
    for (std::size_t i = 0; i < dottedQuad.size(); ++i) {
        if ((i == 0U || dottedQuad[i - 1U] == '.') && dottedQuad[i] == '0' &&
            i + 1U < dottedQuad.size() && dottedQuad[i + 1U] >= '0' && dottedQuad[i + 1U] <= '9') {
            return true;
        }
    }
    return false;
}

std::optional<std::array<std::uint8_t, 4>> parseIpv4Bytes(std::string_view host) {
    if (host.empty() || host.find('\0') != std::string_view::npos || hasLeadingZeroOctet(host)) {
        return std::nullopt;
    }
    in_addr addr{};
    const std::string nullTerminated(host);
    if (::inet_pton(AF_INET, nullTerminated.c_str(), &addr) != 1) { return std::nullopt; }
    std::array<std::uint8_t, 4> bytes{};
    std::memcpy(bytes.data(), &addr.s_addr, bytes.size());
    return bytes;
}

std::optional<std::array<std::uint8_t, 16>> parseIpv6Bytes(std::string_view host) {
    if (host.empty() || host.find('\0') != std::string_view::npos ||
        host.find('%') != std::string_view::npos) {
        return std::nullopt;
    }
    if (host.find('.') != std::string_view::npos) {
        const std::size_t lastColon = host.rfind(':');
        if (lastColon == std::string_view::npos ||
            hasLeadingZeroOctet(host.substr(lastColon + 1U))) {
            return std::nullopt;
        }
    }
    in6_addr addr{};
    const std::string nullTerminated(host);
    if (::inet_pton(AF_INET6, nullTerminated.c_str(), &addr) != 1) { return std::nullopt; }
    std::array<std::uint8_t, 16> bytes{};
    std::memcpy(bytes.data(), addr.s6_addr, bytes.size());
    return bytes;
}

bool isPrivateIpv4(const std::array<std::uint8_t, 4>& b) noexcept {
    if (b[0] == 10U) { return true; }                                 // 10.0.0.0/8
    if (b[0] == 100U && b[1] >= 64U && b[1] <= 127U) { return true; } // 100.64.0.0/10 (RFC 6598)
    if (b[0] == 172U && b[1] >= 16U && b[1] <= 31U) { return true; }  // 172.16.0.0/12
    if (b[0] == 192U && b[1] == 168U) { return true; }                // 192.168.0.0/16
    if (b[0] == 169U && b[1] == 254U) { return true; }                // 169.254.0.0/16
    if (b[0] == 127U) { return true; }                                // 127.0.0.0/8
    return false;
}

bool isPrivateIpv6(const std::array<std::uint8_t, 16>& b) noexcept {
    const bool loopback =
        std::all_of(b.begin(), b.begin() + 15, [](std::uint8_t byte) { return byte == 0U; }) &&
        b[15] == 1U;
    if (loopback) { return true; }
    if ((b[0] & 0xFEU) == 0xFCU) { return true; }                  // fc00::/7 unique-local
    if (b[0] == 0xFEU && (b[1] & 0xC0U) == 0x80U) { return true; } // fe80::/10 link-local
    return false;
}

ParsedCustomConnection failCustom(CustomTransport requested, CustomAddressError error) {
    return {false, requested, {}, 0, error};
}

} // namespace

bool isIpv4Literal(const std::string& host) { return parseIpv4Bytes(host).has_value(); }

bool isPrivateHostLiteral(const std::string& host) {
    std::string_view h(host);
    if (h.size() >= 2U && h.front() == '[' && h.back() == ']') { h = h.substr(1U, h.size() - 2U); }
    if (const auto v4 = parseIpv4Bytes(h)) { return isPrivateIpv4(*v4); }
    if (const auto v6 = parseIpv6Bytes(h)) { return isPrivateIpv6(*v6); }
    return false;
}

bool isPrivateOrLocalHost(const QString& host) {
    const QString trimmed = host.trimmed();
    if (trimmed.endsWith(QLatin1String(".local"), Qt::CaseInsensitive)) { return true; }
    if (!trimmed.isEmpty() && !trimmed.contains(QLatin1Char('.')) &&
        !trimmed.contains(QLatin1Char(':'))) {
        return true;
    }
    return isPrivateHostLiteral(trimmed.toStdString());
}

bool isIpv6Address(const std::string& host) { return host.find(':') != std::string::npos; }

ResolvedHostPolicyResult
selectResolvedSatelliteIpv4(const std::vector<std::string>& resolvedAddresses) {
    bool sawIpv6 = false;
    bool sawPublicIpv4 = false;
    std::string firstPrivateIpv4;

    for (const auto& addr : resolvedAddresses) {
        if (isIpv6Address(addr)) {
            sawIpv6 = true;
            continue;
        }
        const auto v4 = parseIpv4Bytes(addr);
        if (!v4.has_value()) { continue; }
        if (isPrivateIpv4(*v4)) {
            if (firstPrivateIpv4.empty()) { firstPrivateIpv4 = addr; }
        } else {
            sawPublicIpv4 = true;
        }
    }

    if (sawPublicIpv4) { return {ResolvedAddressVerdict::RefusedNonLocalIpv4, {}}; }
    if (!firstPrivateIpv4.empty()) {
        return {ResolvedAddressVerdict::AcceptedPrivateIpv4, firstPrivateIpv4};
    }
    if (sawIpv6) { return {ResolvedAddressVerdict::RefusedIpv6Only, {}}; }
    return {ResolvedAddressVerdict::Unresolved, {}};
}

std::optional<int> parseStrictPort(std::string_view sv) noexcept {
    if (sv.empty() || sv.size() > 5U) { return std::nullopt; }
    int value = 0;
    const auto [end, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (ec != std::errc{} || end != sv.data() + sv.size() || value < 1 || value > 65535) {
        return std::nullopt;
    }
    return value;
}

bool parseOptionalPort(const std::string& rawText, int defaultPort, int& outPort) {
    const std::string_view trimmed = trimAscii(rawText);
    if (trimmed.empty()) {
        if (defaultPort < 1 || defaultPort > 65535) { return false; }
        outPort = defaultPort;
        return true;
    }
    const auto port = parseStrictPort(trimmed);
    if (!port.has_value()) { return false; }
    outPort = *port;
    return true;
}

ParsedCustomConnection parseCustomConnection(const std::string& rawAddress,
                                             CustomTransport requested) {
    const std::string_view trimmed = trimAscii(rawAddress);
    if (trimmed.empty()) { return failCustom(requested, CustomAddressError::Empty); }
    if (trimmed.find("://") != std::string_view::npos) {
        return failCustom(requested, CustomAddressError::InvalidScheme);
    }
    if (hasWhitespaceOrControl(trimmed) || hasUriDelimiter(trimmed)) {
        return failCustom(requested, CustomAddressError::InvalidAddress);
    }

    const bool hasBracket =
        trimmed.find('[') != std::string_view::npos || trimmed.find(']') != std::string_view::npos;
    if (hasBracket) {
        const std::size_t close = trimmed.find(']');
        if (trimmed.front() != '[' || close == std::string_view::npos || close <= 1U) {
            return failCustom(requested, CustomAddressError::MalformedBrackets);
        }
        const std::string_view inner = trimmed.substr(1U, close - 1U);
        if (inner.find('[') != std::string_view::npos ||
            inner.find(']') != std::string_view::npos ||
            inner.find(':') == std::string_view::npos) {
            return failCustom(requested, CustomAddressError::MalformedBrackets);
        }
        if (close + 1U < trimmed.size()) {
            if (trimmed[close + 1U] != ':') {
                return failCustom(requested, CustomAddressError::MalformedBrackets);
            }
            if (!parseStrictPort(trimmed.substr(close + 2U)).has_value()) {
                return failCustom(requested, CustomAddressError::InvalidPort);
            }
        }
        if (!parseIpv6Bytes(inner).has_value()) {
            return failCustom(requested, CustomAddressError::InvalidAddress);
        }
    } else {
        const auto colonCount = std::count(trimmed.begin(), trimmed.end(), ':');
        if (colonCount > 1) { return failCustom(requested, CustomAddressError::BareIpv6); }
        if (colonCount == 1) {
            const std::size_t colon = trimmed.find(':');
            if (colon == 0U) {
                return failCustom(requested, CustomAddressError::MalformedBrackets);
            }
            if (!parseStrictPort(trimmed.substr(colon + 1U)).has_value()) {
                return failCustom(requested, CustomAddressError::InvalidPort);
            }
        }
    }

    const QUrl url =
        QUrl::fromEncoded(QByteArrayLiteral("http://") +
                              QByteArray(trimmed.data(), static_cast<qsizetype>(trimmed.size())),
                          QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty()) {
        return failCustom(requested, CustomAddressError::InvalidAddress);
    }

    const std::string host = url.host().toStdString();
    const int port = url.port(0);
    const bool ipv6 = isIpv6Address(host);

    if (requested == CustomTransport::Satellite) {
        if (ipv6) {
            return failCustom(CustomTransport::Satellite, CustomAddressError::SatelliteIpv6);
        }
        return {true, CustomTransport::Satellite, host, port, CustomAddressError::None};
    }
    if (requested == CustomTransport::Moonlight) {
        return {true, CustomTransport::Moonlight, host, port, CustomAddressError::None};
    }
    const CustomTransport chosen = (port == 47989 || port == 47984 || ipv6)
                                       ? CustomTransport::Moonlight
                                       : CustomTransport::Satellite;
    return {true, chosen, host, port, CustomAddressError::None};
}

} // namespace dish::net
