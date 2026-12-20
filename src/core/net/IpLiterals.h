// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Private-IP-literal classification, from the string alone with no DNS. Both
// discovery and the connect guard vet addresses through this, so a hostile beacon
// cannot point a dish at an arbitrary internet host.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dish::net {

// True iff `host` is a valid dotted-decimal IPv4 literal.
bool isIpv4Literal(const std::string& host);

// True iff `host` is a private/RFC 6598 CGNAT (Tailscale)/loopback/link-local/
// unique-local IPv4 or IPv6 literal. Surrounding "[...]" brackets (IPv6
// URL-authority form) are stripped first. Returns false for hostnames,
// malformed literals, and public addresses.
bool isPrivateHostLiteral(const std::string& host);

// True iff `host` names an IPv6 address in any form: bare, bracketed, with a zone,
// or malformed. The colon decides it, since no IPv4 literal or host name has one.
bool isIpv6Address(const std::string& host);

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

// Post-resolution LAN validation for Satellite hostnames (e.g. `den-pc.local`).
// Dual-stack results carrying link-local IPv6 beside a private IPv4 pick the
// private IPv4; any public IPv4 in the answer refuses the host so split DNS
// cannot leak pairing proofs outside the LAN.
ResolvedHostPolicyResult
selectResolvedSatelliteIpv4(const std::vector<std::string>& resolvedAddresses);

} // namespace dish::net
