// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/http/ConnectionSnapshotGateway.h"

#include "core/diagnostics/HostSnapshot.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <utility>

namespace dish::source {

std::optional<std::string> connectionSnapshotFromBody(const QByteArray& body) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) { return std::nullopt; }
    const QString format = document.object().value(QStringLiteral("format")).toString();
    const QString expected =
        QString::fromLatin1(diagnostics::kConnectionSnapshotFormat.data(),
                            static_cast<qsizetype>(diagnostics::kConnectionSnapshotFormat.size()));
    if (format != expected) { return std::nullopt; }
    return document.toJson(QJsonDocument::Compact).toStdString();
}

ConnectionSnapshotGateway::ConnectionSnapshotGateway(Fetch fetch) : fetch_(std::move(fetch)) {}

void ConnectionSnapshotGateway::fetch(const std::string& connectionKey, Reply reply) {
    fetch_(QString::fromStdString(connectionKey), diagnostics::kSnapshotTimeoutMs,
           [reply = std::move(reply)](int status, bool timedOut, const QByteArray& body) {
               reply(diagnostics::SnapshotFetchReply{status, timedOut,
                                                     connectionSnapshotFromBody(body)});
           });
}

} // namespace dish::source
