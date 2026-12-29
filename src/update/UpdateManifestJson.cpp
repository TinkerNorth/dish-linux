// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "update/UpdateManifestJson.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QUrl>

#include <string>

namespace dish::update {

namespace {

// releaseNotesUrl is advisory: a bad value is DROPPED, not fatal, because the
// notes link must never be able to take the whole update check down.
std::string sanitizedNotesUrl(const QJsonObject& root) {
    const QJsonValue value = root.value(QLatin1String("releaseNotesUrl"));
    if (!value.isString()) { return {}; }
    const QString text = value.toString();
    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") ||
        url.host() != QLatin1String("github.com")) {
        return {};
    }
    return text.toStdString();
}

} // namespace

std::variant<UpdateManifest, ManifestError> parseUpdateManifestJson(const QByteArray& body) {
    if (body.size() > kManifestMaxBytes) { return ManifestError::Oversize; }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return ManifestError::BadJson;
    }
    const QJsonObject root = doc.object();

    const QJsonValue schema = root.value(QLatin1String("schema"));
    if (!schema.isDouble() || schema.toInt(-1) != 1) { return ManifestError::UnsupportedSchema; }

    UpdateManifest m;
    m.schema = 1;
    m.product = root.value(QLatin1String("product")).toString().toStdString();
    m.channel = root.value(QLatin1String("channel")).toString().toStdString();
    m.version = root.value(QLatin1String("version")).toString().toStdString();
    m.minimumSupportedVersion =
        root.value(QLatin1String("minimumSupportedVersion")).toString().toStdString();
    // Display only; carried verbatim, never ordered on.
    m.publishedAt = root.value(QLatin1String("publishedAt")).toString().toStdString();
    m.releaseNotesUrl = sanitizedNotesUrl(root);

    return validateManifest(std::move(m));
}

} // namespace dish::update
