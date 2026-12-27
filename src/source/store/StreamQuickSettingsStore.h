// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Persists the 6-control Stream Quick Settings (D-101) cleanly in QSettings
// with Auto defaults everywhere.

#pragma once

#include "architecture/StateSource.h"
#include "core/screen/StreamQuickSettings.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QString>

#include <memory>

namespace dish::source {

class StreamQuickSettingsStore : public arch::StateSource<dish::screen::StreamQuickSettings> {
  public:
    static constexpr const char* kSettingsKey = "stream_quick_settings_v1";

    StreamQuickSettingsStore() : StreamQuickSettingsStore(std::make_unique<QSettings>()) {}

    explicit StreamQuickSettingsStore(std::unique_ptr<QSettings> settings)
        : arch::StateSource<dish::screen::StreamQuickSettings>(readInitial(*settings)),
          settings_(std::move(settings)) {}

    dish::screen::StreamQuickSettings current() const { return state().value(); }

    void update(dish::screen::StreamQuickSettings next) {
        next.clamp();
        if (next == state().value()) { return; }
        QJsonObject obj;
        obj.insert(QStringLiteral("maxWidth"), next.maxWidth);
        obj.insert(QStringLiteral("maxHeight"), next.maxHeight);
        obj.insert(QStringLiteral("maxFps"), next.maxFps);
        obj.insert(QStringLiteral("maxBitrateKbps"), next.maxBitrateKbps);
        obj.insert(QStringLiteral("hdr"),
                   QString::fromLatin1(dish::screen::hdrPreferenceWireToken(next.hdr).data()));
        obj.insert(QStringLiteral("pacing"),
                   QString::fromLatin1(dish::screen::pacingModeWireToken(next.pacing).data()));
        obj.insert(QStringLiteral("codec"),
                   QString::fromLatin1(dish::screen::codecPreferenceWireToken(next.codec).data()));
        obj.insert(QStringLiteral("audioChannels"), next.audioChannels);
        settings_->setValue(QLatin1String(kSettingsKey),
                            QJsonDocument(obj).toJson(QJsonDocument::Compact));
        settings_->sync();
        setState(next);
    }

    void resetToAuto() { update(dish::screen::StreamQuickSettings{}); }

  private:
    static dish::screen::StreamQuickSettings readInitial(QSettings& settings) {
        dish::screen::StreamQuickSettings s;
        const QByteArray raw = settings.value(QLatin1String(kSettingsKey)).toByteArray();
        if (raw.isEmpty()) { return s; }
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (!doc.isObject()) { return s; }
        const QJsonObject obj = doc.object();
        s.maxWidth = obj.value(QLatin1String("maxWidth")).toInt(0);
        s.maxHeight = obj.value(QLatin1String("maxHeight")).toInt(0);
        s.maxFps = obj.value(QLatin1String("maxFps")).toInt(0);
        s.maxBitrateKbps = obj.value(QLatin1String("maxBitrateKbps")).toInt(0);
        s.hdr = dish::screen::parseHdrPreference(
            obj.value(QLatin1String("hdr")).toString().toStdString());
        s.pacing = dish::screen::parsePacingMode(
            obj.value(QLatin1String("pacing")).toString().toStdString());
        s.codec = dish::screen::parseCodecPreference(
            obj.value(QLatin1String("codec")).toString().toStdString());
        s.audioChannels = obj.value(QLatin1String("audioChannels")).toInt(0);
        s.clamp();
        return s;
    }

    std::unique_ptr<QSettings> settings_;
};

} // namespace dish::source
