// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What becomes of a packet a test sends, by its address alone. HermeticNetwork.cpp holds every call
// that names an address to it.

#pragma once

#include <cstdint>

struct sockaddr;

namespace dish::test {

enum class Reach : std::uint8_t {
    OwnListener,  // loopback on a port this process bound or Linux's ephemeral range: goes through
    NeverAnswers, // a documentation address (RFC 5737): swallowed without leaving this PC
    OffLimits,    // any other address or service port: ends the run
};

// Null on a connected socket, whose connect was already judged.
Reach reachOf(const sockaddr* to) noexcept;

} // namespace dish::test
