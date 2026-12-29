// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Isolated 2 Hz telemetry leaf exposed at `App.play.telemetry`.
// Updating telemetry emits ONLY PlayTelemetryModel::telemetryChanged() — never
// PlayViewModel::screenStateChanged() or AppViewModel::stateChanged().

#pragma once

#include "composer/MultiStreamController.h"

#include <QObject>
#include <QString>
#include <QVariantMap>

namespace dish::qml {

class PlayTelemetryModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantMap state READ state NOTIFY telemetryChanged)
    Q_PROPERTY(QString line1 READ line1 NOTIFY telemetryChanged)
    Q_PROPERTY(QString line2 READ line2 NOTIFY telemetryChanged)
    Q_PROPERTY(QString line3 READ line3 NOTIFY telemetryChanged)
    Q_PROPERTY(QString line4 READ line4 NOTIFY telemetryChanged)
    Q_PROPERTY(bool hdrActive READ hdrActive NOTIFY telemetryChanged)
    Q_PROPERTY(bool soundPlaying READ soundPlaying NOTIFY telemetryChanged)
    Q_PROPERTY(QString soundBackend READ soundBackend NOTIFY telemetryChanged)
    Q_PROPERTY(int soundChannels READ soundChannels NOTIFY telemetryChanged)
    Q_PROPERTY(int soundBitrateKbps READ soundBitrateKbps NOTIFY telemetryChanged)
    Q_PROPERTY(QString audioChain READ audioChain NOTIFY telemetryChanged)
    Q_PROPERTY(QString pictureFigures READ pictureFigures NOTIFY telemetryChanged)

  public:
    explicit PlayTelemetryModel(composer::MultiStreamController* controller = nullptr,
                                QObject* parent = nullptr);
    ~PlayTelemetryModel() override = default;

    PlayTelemetryModel(const PlayTelemetryModel&) = delete;
    PlayTelemetryModel& operator=(const PlayTelemetryModel&) = delete;

    QVariantMap state() const { return state_; }
    QString line1() const { return line1_; }
    QString line2() const { return line2_; }
    QString line3() const { return line3_; }
    QString line4() const { return line4_; }
    bool hdrActive() const noexcept { return hdrActive_; }
    bool soundPlaying() const noexcept { return soundPlaying_; }
    QString soundBackend() const { return soundBackend_; }
    int soundChannels() const noexcept { return soundChannels_; }
    int soundBitrateKbps() const noexcept { return soundBitrateKbps_; }
    QString audioChain() const { return audioChain_; }
    QString pictureFigures() const { return pictureFigures_; }

    void refresh();
    void applySnapshot(const QVariantMap& map, const QString& figures = QString());
    void reset();

  Q_SIGNALS:
    void telemetryChanged();

  private:
    composer::MultiStreamController* controller_ = nullptr;
    QVariantMap state_;
    QString line1_;
    QString line2_;
    QString line3_;
    QString line4_;
    bool hdrActive_ = false;
    bool soundPlaying_ = false;
    QString soundBackend_;
    int soundChannels_ = 0;
    int soundBitrateKbps_ = 0;
    QString audioChain_;
    QString pictureFigures_;
};

} // namespace dish::qml
