// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Unified host/IP literal classifier and custom-connection address[:port] parser
// backed by POSIX inet_pton (strict octal-free) and QUrl::StrictMode.

#pragma once

#include <QString>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

enum class ResolvedAddressVerdict : std::uint8_t {
    AcceptedPrivateIpv4,
    RefusedNonLocalIpv4,
    RefusedIpv6Only,
    Unresolved
};

struct ResolvedHostPolicyResult {
    ResolvedAddressVerdict verdict = ResolvedAddressVerdict::Unresolved;
    std::string resolvedIpv4;

    bool operator==(const ResolvedHostPolicyResult& o) const = default;
};

// True iff `host` is a strict dotted-decimal IPv4 literal (rejects octal leading zeros).
bool isIpv4Literal(const std::string& host);

// True iff `host` is a private / RFC 6598 CGNAT (Tailscale 100.64.0.0/10) / loopback /
// link-local / unique-local IPv4 or IPv6 literal. Strips matching "[...]" brackets first.
bool isPrivateHostLiteral(const std::string& host);

// True iff `host` is a private/local IP literal, `.local` mDNS name, or bare LAN label.
bool isPrivateOrLocalHost(const QString& host);

// True iff `host` names an IPv6 address in any form (colon presence).
bool isIpv6Address(const std::string& host);

// Post-resolution LAN validation for Satellite hostnames (e.g. `den-pc.local`).
ResolvedHostPolicyResult
selectResolvedSatelliteIpv4(const std::vector<std::string>& resolvedAddresses);

// Strict port parser: accepts decimal integers in [1, 65535] with no extra characters.
std::optional<int> parseStrictPort(std::string_view sv) noexcept;

// Validates an optional port field (empty/whitespace -> defaultPort; else 1..65535).
bool parseOptionalPort(const std::string& rawText, int defaultPort, int& outPort);

// Parses user-entered host[:port] / [ipv6][:port] for Satellite or Moonlight.
ParsedCustomConnection parseCustomConnection(const std::string& rawAddress,
                                             CustomTransport requested = CustomTransport::Auto);

} // namespace dish::net
