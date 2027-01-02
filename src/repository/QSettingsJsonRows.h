// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSettings>
#include <QString>

#include <cstdint>

namespace dish::repository {

// Tri-state result for loading a JSON-encoded QSettings value (X-15): distinguishes a genuinely
// absent/empty key from a corrupt or unreadable blob so callers can keep startup safe on read
// while refusing to overwrite corrupt user data on write.
enum class JsonLoadStatus : std::uint8_t {
    Ok,
    Missing,
    Corrupt,
};

struct JsonArrayLoad {
    JsonLoadStatus status = JsonLoadStatus::Missing;
    QJsonArray array;

    bool isCorrupt() const noexcept { return status == JsonLoadStatus::Corrupt; }
};

struct JsonObjectLoad {
    JsonLoadStatus status = JsonLoadStatus::Missing;
    QJsonObject object;

    bool isCorrupt() const noexcept { return status == JsonLoadStatus::Corrupt; }
};

// Loads a JSON array (or {"entries":[...]} wrapper) stored under `key` with full status.
JsonArrayLoad loadJsonArray(const QSettings& settings, const QString& key);

// Loads a JSON object stored under `key` with full status.
JsonObjectLoad loadJsonObject(const QSettings& settings, const QString& key);

// Convenience read-only helper: returns the parsed array or empty when missing/corrupt.
QJsonArray readJsonArray(const QSettings& settings, const QString& key);

// Writes `rows` as compact JSON under `key` (optionally wrapped in {"entries":[...]}).
void writeJsonArray(QSettings& settings, const QString& key, const QJsonArray& rows,
                    bool wrapEntries = false);

} // namespace dish::repository
