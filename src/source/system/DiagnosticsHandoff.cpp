// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/DiagnosticsHandoff.h"

#include "core/diagnostics/MailHandoff.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>

#include <string>
#include <utility>

namespace dish::source {

namespace {

// xdg-email returns once the mail client has the message, except where it runs the client in the
// foreground (Thunderbird when none is running), which then holds a compose window: past this,
// the mail is the client's.
constexpr int kXdgEmailGraceMs = 10'000;

QString qtText(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QStringList xdgEmailArgumentsOf(const DiagnosticsMail& mail) {
    QStringList out;
    for (const std::string& argument : diagnostics::xdgEmailArguments(
             mail.attachmentPath.toStdString(), mail.subject.toStdString(), mail.body.toStdString(),
             mail.to.toStdString())) {
        out.append(QString::fromStdString(argument));
    }
    return out;
}

} // namespace

QString diagnosticsFolder() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) { return {}; }
    return base + QStringLiteral("/diagnostics");
}

QString isoUtc(std::int64_t epochMs) {
    const std::int64_t secs = epochMs >= 0 ? (epochMs / 1000) : ((epochMs - 999) / 1000);
    return QLocale::c().toString(QDateTime::fromSecsSinceEpoch(secs, QTimeZone::utc()),
                                 QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'"));
}

QString diagnosticsBundleFileName(const QDateTime& local) {
    return QStringLiteral("dish-diagnostics-") + qtText(diagnostics::kAppName) + QLatin1Char('-') +
           QLocale::c().toString(local, QStringLiteral("yyyyMMdd-HHmmss")) +
           QStringLiteral(".json");
}

QUrl buildMailtoUrl(const QString& to, const QString& subject, const QString& body,
                    qsizetype maxLength) {
    QUrl url;
    url.setScheme(QStringLiteral("mailto"));
    url.setPath(to);

    const QByteArray encodedSubject = QUrl::toPercentEncoding(subject);
    const auto withBody = [&](const QString& slice) {
        QUrl candidate = url;
        const QByteArray encodedBody = QUrl::toPercentEncoding(slice);
        candidate.setQuery(
            QString::fromLatin1("subject=" + encodedSubject + "&body=" + encodedBody),
            QUrl::StrictMode);
        return candidate;
    };

    const QUrl emptyBody = withBody(QString());
    if (emptyBody.toEncoded(QUrl::FullyEncoded).size() >= maxLength) {
        url.setQuery(QString::fromLatin1("subject=" + encodedSubject), QUrl::StrictMode);
        return url;
    }

    qsizetype lo = 0;
    qsizetype hi = body.size();
    while (lo < hi) {
        qsizetype mid = lo + ((hi - lo + 1) / 2);
        if (mid < body.size() && body.at(mid).isLowSurrogate()) {
            mid = (mid - 1 > lo) ? (mid - 1) : (mid + 1);
            if (mid > hi) { break; }
        }
        if (withBody(body.left(mid)).toEncoded(QUrl::FullyEncoded).size() <= maxLength) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return withBody(body.left(lo));
}

QString saveDiagnosticsFile(const QString& folder, const QString& fileName,
                            const QByteArray& bundle) {
    if (folder.isEmpty() || !QDir().mkpath(folder)) { return {}; }
    // Not const: it is returned, and a const local cannot be moved out.
    QString path = folder + QLatin1Char('/') + fileName;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) { return {}; }
    const bool wrote = file.write(bundle) == bundle.size();
    if (!wrote || !file.commit()) { return {}; }
    return path;
}

void revealFolderOf(const QString& filePath, const UrlOpener& open) {
    open(QUrl::fromLocalFile(QFileInfo(filePath).absolutePath()));
}

namespace {

void openWithDesktopServices(const QUrl& url) { QDesktopServices::openUrl(url); }

} // namespace

DiagnosticsHandoff::DiagnosticsHandoff(QObject* parent)
    : DiagnosticsHandoff(qtText(diagnostics::kXdgEmail), &openWithDesktopServices, parent) {}

DiagnosticsHandoff::DiagnosticsHandoff(QString xdgEmail, UrlOpener open, QObject* parent)
    : QObject(parent), xdgEmail_(std::move(xdgEmail)), open_(std::move(open)),
      grace_(new QTimer(this)) {
    grace_->setSingleShot(true);
    grace_->setInterval(kXdgEmailGraceMs);
    QObject::connect(grace_, &QTimer::timeout, this, &DiagnosticsHandoff::onGraceExpired);
}

// A process still running here is a mail client xdg-email ran in the foreground. QProcess ends
// the xdg-email shell, never the client it started, which outlives the app as its own process.
DiagnosticsHandoff::~DiagnosticsHandoff() = default;

void DiagnosticsHandoff::reveal(const QString& filePath) const { revealFolderOf(filePath, open_); }

bool DiagnosticsHandoff::send(const DiagnosticsMail& mail) {
    if (busy_) { return false; }
    const QString program = QStandardPaths::findExecutable(xdgEmail_);
    switch (diagnostics::firstMailStep(!program.isEmpty())) {
    case diagnostics::MailStep::RunXdgEmail:
        break;
    case diagnostics::MailStep::RevealFolder:
    case diagnostics::MailStep::OpenMailtoAndRevealFolder:
        openMailtoAndReveal(mail);
        emit handedOff(false, QFileInfo(mail.attachmentPath).fileName());
        return true;
    }
    busy_ = true;
    pending_ = mail;
    auto* const process = new QProcess(this);
    process_ = process;
    QObject::connect(process, &QProcess::finished, this, &DiagnosticsHandoff::onFinished);
    QObject::connect(process, &QProcess::finished, process, &QObject::deleteLater);
    QObject::connect(process, &QProcess::errorOccurred, this, &DiagnosticsHandoff::onErrorOccurred);
    process->start(program, xdgEmailArgumentsOf(mail));
    grace_->start();
    return true;
}

void DiagnosticsHandoff::onFinished(int exitCode, QProcess::ExitStatus status) {
    if (!busy_ || sender() != process_) { return; }
    // A crash has no exit code of its own; it is a failure like any code but 0.
    constexpr int kCrashedCode = -1;
    const bool exited = status == QProcess::NormalExit;
    const int code = exited ? exitCode : kCrashedCode;
    const diagnostics::MailStep step =
        diagnostics::nextStepAfterXdgEmail(diagnostics::XdgEmailEnd::Exited, code);
    conclude(step == diagnostics::MailStep::RevealFolder);
}

// Only a process that never started ends here without a finished() to follow.
void DiagnosticsHandoff::onErrorOccurred(QProcess::ProcessError error) {
    if (!busy_ || sender() != process_ || error != QProcess::FailedToStart) { return; }
    const diagnostics::MailStep step =
        diagnostics::nextStepAfterXdgEmail(diagnostics::XdgEmailEnd::FailedToStart, 0);
    conclude(step == diagnostics::MailStep::RevealFolder);
}

void DiagnosticsHandoff::onGraceExpired() {
    if (!busy_) { return; }
    const diagnostics::MailStep step =
        diagnostics::nextStepAfterXdgEmail(diagnostics::XdgEmailEnd::StillRunning, 0);
    conclude(step == diagnostics::MailStep::RevealFolder);
}

void DiagnosticsHandoff::conclude(bool viaMailClient) {
    busy_ = false;
    grace_->stop();
    if (viaMailClient) {
        revealFolderOf(pending_.attachmentPath, open_);
    } else {
        openMailtoAndReveal(pending_);
    }
    emit handedOff(viaMailClient, QFileInfo(pending_.attachmentPath).fileName());
}

void DiagnosticsHandoff::openMailtoAndReveal(const DiagnosticsMail& mail) {
    open_(buildMailtoUrl(mail.to, mail.subject, mail.body,
                         static_cast<qsizetype>(diagnostics::kMailtoMaxLength)));
    revealFolderOf(mail.attachmentPath, open_);
}

} // namespace dish::source
