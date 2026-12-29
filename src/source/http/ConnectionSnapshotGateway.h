// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The support report's thin edge to each Satellite's connection-diagnostics
// route (docs/diagnostics-bundle.md, "The hosts, from both ends"). Validates
// the JSON object format and forwards canonical UTF-8 JSON across the port.

#pragma once

#include "core/diagnostics/HostSnapshotPort.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>
#include <string>

namespace dish::source {

// The body as raw UTF-8 JSON: empty unless it is a JSON object whose `format`
// matches kConnectionSnapshotFormat.
std::optional<std::string> connectionSnapshotFromBody(const QByteArray& body);

class ConnectionSnapshotGateway : public diagnostics::HostSnapshotGateway {
  public:
    using RawReply = std::function<void(int status, bool timedOut, const QByteArray& body)>;
    using Fetch =
        std::function<void(const QString& connectionKey, int timeoutMs, const RawReply& reply)>;

    explicit ConnectionSnapshotGateway(Fetch fetch);

    void fetch(const std::string& connectionKey, Reply reply) override;

  private:
    Fetch fetch_;
};

} // namespace dish::source
