// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayTelemetryModel.h"

#include "qml/PlayViewMaps.h"

namespace dish::qml {

PlayTelemetryModel::PlayTelemetryModel(composer::MultiStreamController* controller, QObject* parent)
    : QObject(parent), controller_(controller) {
    if (controller_ != nullptr) {
        QObject::connect(controller_, &composer::MultiStreamController::statsChanged, this,
                         &PlayTelemetryModel::refresh);
        QObject::connect(controller_, &composer::MultiStreamController::stateChanged, this,
                         &PlayTelemetryModel::refresh);
    }
}

void PlayTelemetryModel::refresh() {
    if (controller_ == nullptr) { return; }
    const auto view = controller_->activePlayView();
    applySnapshot(projectPlayTelemetryState(view), formatPlaySurfaceStats(controller_));
}

void PlayTelemetryModel::applySnapshot(const QVariantMap& map, const QString& figures) {
    const QString l1 = map.value(QStringLiteral("line1")).toString();
    const QString l2 = map.value(QStringLiteral("line2")).toString();
    const QString l3 = map.value(QStringLiteral("line3")).toString();
    const QString l4 = map.value(QStringLiteral("line4")).toString();
    const bool hdr = map.value(QStringLiteral("hdrActive")).toBool();
    const bool playing = map.value(QStringLiteral("soundPlaying")).toBool();
    const QString backend = map.value(QStringLiteral("soundBackend")).toString();
    const int channels = map.value(QStringLiteral("soundChannels")).toInt();
    const int bitrate = map.value(QStringLiteral("soundBitrateKbps")).toInt();
    const QString chain = map.value(QStringLiteral("audioChain")).toString();

    if (map == state_ && figures == pictureFigures_) { return; }
    state_ = map;
    line1_ = l1;
    line2_ = l2;
    line3_ = l3;
    line4_ = l4;
    hdrActive_ = hdr;
    soundPlaying_ = playing;
    soundBackend_ = backend;
    soundChannels_ = channels;
    soundBitrateKbps_ = bitrate;
    audioChain_ = chain;
    pictureFigures_ = figures;
    Q_EMIT telemetryChanged();
}

void PlayTelemetryModel::reset() { applySnapshot({}, {}); }

} // namespace dish::qml
