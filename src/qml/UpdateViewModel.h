// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for auto-update checks, exposed at `App.updates`.
// Zero AppModel* dependency: constructed directly from UpdateChecker and
// UpdatePreferenceStore.

#pragma once

#include "architecture/Observable.h"
#include "core/reducer/UpdateMachine.h"
#include "source/store/UpdatePreferenceStore.h"

#include <QDateTime>
#include <QObject>
#include <QString>

#include <functional>

namespace dish::update {
class UpdateChecker;
} // namespace dish::update

namespace dish::qml {

class UpdateViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString updatePhase READ updatePhase NOTIFY updateChanged)
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    Q_PROPERTY(QString updateErrorToken READ updateErrorToken NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotesUrl READ updateNotesUrl NOTIFY updateChanged)
    Q_PROPERTY(bool updateRequired READ updateRequired NOTIFY updateChanged)
    Q_PROPERTY(QDateTime updateLastCheck READ updateLastCheck NOTIFY updateChanged)
    Q_PROPERTY(bool updateChecksEnabled READ updateChecksEnabled WRITE setUpdateChecksEnabled NOTIFY
                   updatePrefsChanged)

  public:
    UpdateViewModel(update::UpdateChecker* checker, source::UpdatePreferenceStore* prefs,
                    std::function<bool()> runningInFlatpak,
                    std::function<void(const QString&)> openExternalUrl, QObject* parent = nullptr);
    ~UpdateViewModel() override = default;

    UpdateViewModel(const UpdateViewModel&) = delete;
    UpdateViewModel& operator=(const UpdateViewModel&) = delete;

    QString updatePhase() const;
    QString updateVersion() const;
    QString updateErrorToken() const;
    QString updateNotesUrl() const;
    bool updateRequired() const noexcept { return status_.required; }
    QDateTime updateLastCheck() const;
    bool updateChecksEnabled() const;

    Q_INVOKABLE void setUpdateChecksEnabled(bool enabled);
    Q_INVOKABLE void checkForUpdatesNow();
    Q_INVOKABLE void skipUpdate();
    Q_INVOKABLE void openReleaseNotes();

  Q_SIGNALS:
    void updateChanged();
    void updatePrefsChanged();
    void updateNotice(const QString& token, const QString& version);

  private:
    bool inFlatpak() const;

    update::UpdateChecker* checker_ = nullptr;
    source::UpdatePreferenceStore* prefs_ = nullptr;
    std::function<bool()> runningInFlatpak_;
    std::function<void(const QString&)> openExternalUrl_;
    reducer::UpdateStatus status_{};
    arch::Observable<reducer::UpdateStatus>::Subscription updateSub_;
    arch::Observable<source::UpdatePreferences>::Subscription prefsSub_;
};

} // namespace dish::qml
