// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/UpdateViewModel.h"

#include "update/UpdateChecker.h"

#include <utility>

namespace dish::qml {

namespace {

constexpr const char* kReleasesPageUrl =
    "https://github.com/TinkerNorth/dish-linux/releases/latest";

QString updatePhaseToken(reducer::UpdatePhase phase) {
    switch (phase) {
    case reducer::UpdatePhase::Disabled:
        return QStringLiteral("disabled");
    case reducer::UpdatePhase::Idle:
        return QStringLiteral("idle");
    case reducer::UpdatePhase::Checking:
        return QStringLiteral("checking");
    case reducer::UpdatePhase::UpToDate:
        return QStringLiteral("upToDate");
    case reducer::UpdatePhase::Available:
        return QStringLiteral("available");
    case reducer::UpdatePhase::Failed:
        return QStringLiteral("failed");
    }
    return {};
}

QString updateErrorTokenFor(reducer::UpdateError error) {
    switch (error) {
    case reducer::UpdateError::None:
        return {};
    case reducer::UpdateError::Offline:
        return QStringLiteral("offline");
    case reducer::UpdateError::Http:
        return QStringLiteral("http");
    case reducer::UpdateError::ManifestInvalid:
        return QStringLiteral("manifestInvalid");
    }
    return {};
}

QString updateNoticeToken(reducer::UpdateNotice notice) {
    switch (notice) {
    case reducer::UpdateNotice::Available:
        return QStringLiteral("available");
    case reducer::UpdateNotice::Unsupported:
        return QStringLiteral("unsupported");
    }
    return {};
}

} // namespace

UpdateViewModel::UpdateViewModel(update::UpdateChecker* checker,
                                 source::UpdatePreferenceStore* prefs,
                                 std::function<bool()> runningInFlatpak,
                                 std::function<void(const QString&)> openExternalUrl,
                                 QObject* parent)
    : QObject(parent), checker_(checker), prefs_(prefs),
      runningInFlatpak_(std::move(runningInFlatpak)), openExternalUrl_(std::move(openExternalUrl)) {
    if (checker_ != nullptr) {
        updateSub_ = checker_->status().subscribe(
            [this](const reducer::UpdateStatus& status) {
                const bool prefsMoved = status.checksEnabled != status_.checksEnabled;
                status_ = status;
                Q_EMIT updateChanged();
                if (prefsMoved) { Q_EMIT updatePrefsChanged(); }
            },
            true);
        QObject::connect(checker_, &update::UpdateChecker::notice, this,
                         [this](reducer::UpdateNotice notice, const QString& version) {
                             if (inFlatpak()) { return; }
                             Q_EMIT updateNotice(updateNoticeToken(notice), version);
                         });
    }
    if (prefs_ != nullptr) {
        prefsSub_ = prefs_->state().subscribe(
            [this](const source::UpdatePreferences&) { Q_EMIT updatePrefsChanged(); }, false);
    }
}

bool UpdateViewModel::inFlatpak() const { return runningInFlatpak_ && runningInFlatpak_(); }

QString UpdateViewModel::updatePhase() const {
    if (inFlatpak()) { return QStringLiteral("disabled"); }
    return updatePhaseToken(status_.phase);
}

QString UpdateViewModel::updateVersion() const {
    return QString::fromStdString(status_.availableVersion);
}

QString UpdateViewModel::updateErrorToken() const {
    if (status_.phase != reducer::UpdatePhase::Failed) { return {}; }
    return updateErrorTokenFor(status_.error);
}

QString UpdateViewModel::updateNotesUrl() const { return QString::fromStdString(status_.notesUrl); }

QDateTime UpdateViewModel::updateLastCheck() const {
    return checker_ != nullptr ? checker_->lastCheck() : QDateTime();
}

bool UpdateViewModel::updateChecksEnabled() const {
    if (inFlatpak()) { return false; }
    return status_.checksEnabled;
}

void UpdateViewModel::setUpdateChecksEnabled(bool enabled) {
    if (inFlatpak() || prefs_ == nullptr) { return; }
    prefs_->setChecksEnabled(enabled);
}

void UpdateViewModel::checkForUpdatesNow() {
    if (inFlatpak() || checker_ == nullptr) { return; }
    checker_->checkNow();
}

void UpdateViewModel::skipUpdate() {
    if (checker_ != nullptr) { checker_->skipAvailableVersion(); }
}

void UpdateViewModel::openReleaseNotes() {
    if (!openExternalUrl_) { return; }
    const QString url = status_.notesUrl.empty() ? QString::fromLatin1(kReleasesPageUrl)
                                                 : QString::fromStdString(status_.notesUrl);
    openExternalUrl_(url);
}

} // namespace dish::qml
