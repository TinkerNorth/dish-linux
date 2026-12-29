// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared mDNS (RFC 6762 / RFC 1035) PTR query builder and response parser for
// Satellite (`_satellite._udp.local.`) and Moonlight/Punktfunk
// (`_nvstream._tcp.local.`, `_punktfunk._udp.local.`). Walks AN + NS + AR
// sections and correlates PTR -> SRV -> A and TXT records by owner name.

#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::net {

struct MdnsServiceRecord {
    std::string instance;
    std::string ip;
    int srvPort = 0;
    bool haveSrv = false;
    bool haveTxt = false;
    QHash<QString, QByteArray> txt;
};

// Builds an mDNS PTR query (QU unicast-response bit set) for `<service>.<proto>.local.`.
std::vector<std::uint8_t> buildMdnsPtrQuery(std::string_view service, std::string_view proto);

// Bytes consumed at `off`, following 0xC0 compression pointers (a pointer counts as 2),
// or 0 on malformed/looping input.
std::size_t skipDnsName(const std::uint8_t* p, std::size_t len, std::size_t off);

// Dot-separated DNS name with no trailing dot. False on malformed/looping input.
bool readDnsName(const std::uint8_t* p, std::size_t len, std::size_t off, std::string& out);

// Walks AN + NS + AR and correlates PTR -> SRV -> A + TXT by owner name.
std::optional<MdnsServiceRecord> parseMdnsServicePacket(const std::uint8_t* p, std::size_t len);

} // namespace dish::net
