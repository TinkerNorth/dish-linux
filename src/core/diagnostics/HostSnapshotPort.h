// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure port types for fetching per-host connection-diagnostics snapshots so
// source/http/ConnectionSnapshotGateway depends downward on core/ rather than
// upward on composer/HostSnapshotCollector.

#pragma once

#include "core/diagnostics/HostSnapshot.h"
#include "core/diagnostics/Json.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace dish::diagnostics {

// The route's answer as the gateway read it: `snapshot` only when the body was
// a JSON object of the connection-diagnostics format, already converted.
struct SnapshotFetchReply {
    int status = 0;
    bool timedOut = false;
    std::optional<Json> snapshot;
};

struct HostSnapshotOutcome {
    SnapshotError error = SnapshotError::Offline;
    // The host's own document, present only when `error` is None.
    std::optional<Json> snapshot;
};

// By the link's key (the connection's id in the app, never anything the bundle writes).
using HostSnapshots = std::map<std::string, HostSnapshotOutcome>;

class HostSnapshotGateway {
  public:
    using Reply = std::function<void(SnapshotFetchReply)>;
    virtual ~HostSnapshotGateway() = default;
    // Answers exactly once, from the event loop; within kSnapshotTimeoutMs or as a timeout.
    virtual void fetch(const std::string& connectionKey, Reply reply) = 0;

  protected:
    HostSnapshotGateway() = default;
    HostSnapshotGateway(const HostSnapshotGateway&) = default;
    HostSnapshotGateway& operator=(const HostSnapshotGateway&) = default;
};

inline HostSnapshotOutcome snapshotOutcomeOf(SnapshotFetchReply reply) {
    const SnapshotReply seen{reply.status, reply.timedOut, reply.snapshot.has_value()};
    HostSnapshotOutcome outcome;
    outcome.error = snapshotErrorOf(seen);
    if (outcome.error == SnapshotError::None) { outcome.snapshot = std::move(reply.snapshot); }
    return outcome;
}

} // namespace dish::diagnostics
