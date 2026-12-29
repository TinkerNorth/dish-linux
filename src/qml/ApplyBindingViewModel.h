// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for the Apply Binding transaction & rollback FSM,
// exposed at `App.apply`. Wraps composer::ApplyBindingCoordinator directly.

#pragma once

#include "composer/ApplyBindingCoordinator.h"

#include <QObject>
#include <QString>

namespace dish::qml {

class ApplyBindingViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool applyInFlight READ applyInFlight NOTIFY applyChanged)
    Q_PROPERTY(QString applyConnectionState READ applyConnectionState NOTIFY applyChanged)
    Q_PROPERTY(QString applyDestinationState READ applyDestinationState NOTIFY applyChanged)
    Q_PROPERTY(int applyElapsedMs READ applyElapsedMs NOTIFY applyChanged)
    Q_PROPERTY(bool applyCancellable READ applyCancellable NOTIFY applyChanged)

  public:
    explicit ApplyBindingViewModel(composer::ApplyBindingCoordinator* coordinator,
                                   QObject* parent = nullptr);
    ~ApplyBindingViewModel() override = default;

    ApplyBindingViewModel(const ApplyBindingViewModel&) = delete;
    ApplyBindingViewModel& operator=(const ApplyBindingViewModel&) = delete;

    bool applyInFlight() const;
    QString applyConnectionState() const;
    QString applyDestinationState() const;
    int applyElapsedMs() const;
    bool applyCancellable() const;

    Q_INVOKABLE void applyBinding(const QString& slotId, const QString& connectionId, int type,
                                  const QString& desiredPath, bool motionOn, bool rumbleOn,
                                  int touchpadMode, bool micOn, bool speakerOn);
    Q_INVOKABLE void cancelApply();

  Q_SIGNALS:
    void applyChanged();
    void applyFinished(bool ok, const QString& reasonToken, bool directFellBack);

  private:
    composer::ApplyBindingCoordinator* coordinator_ = nullptr;
};

} // namespace dish::qml
