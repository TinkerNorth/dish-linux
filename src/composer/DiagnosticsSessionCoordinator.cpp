// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/DiagnosticsSessionCoordinator.h"

#include "core/diagnostics/MailHandoff.h"
#include "core/diagnostics/ReportForm.h"
#include "source/system/PowerStatus.h"

#include <QDateTime>
#include <QPointer>

#include <utility>

namespace dish::composer {

DiagnosticsSessionCoordinator::DiagnosticsSessionCoordinator(
    diagnostics::HostSnapshotGateway& gateway, source::DiagnosticsHandoff* handoff,
    SystemProbes probes, QObject* parent)
    : QObject(parent), collector_(gateway), handoff_(handoff), probes_(std::move(probes)) {
    if (!probes_.readPower) {
        probes_.readPower = [] { return source::readPowerFacts(); };
    }
    if (!probes_.readThermal) {
        probes_.readThermal = [] { return source::readThermalState(); };
    }
    if (!probes_.saveBundleFile) {
        probes_.saveBundleFile = [](const QString& name, const QByteArray& bytes) {
            return source::saveDiagnosticsFile(source::diagnosticsFolder(), name, bytes);
        };
    }
}

void DiagnosticsSessionCoordinator::prepareReport(
    const std::vector<std::string>& liveConnectionIds) {
    const int generation = ++reportGeneration_;
    power_ = probes_.readPower ? probes_.readPower() : diagnostics::PowerFacts{};
    thermal_ = probes_.readThermal ? probes_.readThermal() : std::nullopt;
    if (reportReady_) {
        reportReady_ = false;
        Q_EMIT reportReadyChanged();
    }
    collector_.collect(liveConnectionIds, [self = QPointer<DiagnosticsSessionCoordinator>(this),
                                           generation](HostSnapshots snapshots) {
        if (auto* const s = self.data()) { s->onHostSnapshots(generation, std::move(snapshots)); }
    });
}

void DiagnosticsSessionCoordinator::onHostSnapshots(int generation, HostSnapshots snapshots) {
    if (generation != reportGeneration_) { return; }
    hostSnapshots_ = std::move(snapshots);
    reportReady_ = true;
    Q_EMIT reportReadyChanged();
}

QString DiagnosticsSessionCoordinator::writeBundle(const BundleFacts& facts) const {
    const std::string bundle = buildDiagnosticsBundle(facts);
    const QDateTime now = QDateTime::currentDateTime();
    const diagnostics::CivilTime local{now.date().year(), now.date().month(),  now.date().day(),
                                       now.time().hour(), now.time().minute(), now.time().second()};
    const QString name = QString::fromStdString(diagnostics::bundleFileName(local));
    return probes_.saveBundleFile ? probes_.saveBundleFile(name, QByteArray::fromStdString(bundle))
                                  : QString();
}

QString DiagnosticsSessionCoordinator::saveDiagnostics(const BundleFacts& facts) const {
    const QString path = writeBundle(facts);
    if (!path.isEmpty() && handoff_ != nullptr) { handoff_->reveal(path); }
    return path;
}

bool DiagnosticsSessionCoordinator::sendReport(const BundleFacts& facts,
                                               const QString& categoryWords, const QString& text,
                                               const QString& summary,
                                               const QString& machineModel) const {
    const QString path = writeBundle(facts);
    if (path.isEmpty() || handoff_ == nullptr) { return false; }
    source::DiagnosticsMail mail;
    mail.to = QString::fromLatin1(diagnostics::kSupportAddress.data(),
                                  static_cast<qsizetype>(diagnostics::kSupportAddress.size()));
    mail.subject = QString::fromStdString(diagnostics::reportSubject(
        categoryWords.toStdString(), DISH_VERSION, machineModel.toStdString()));
    mail.body = QString::fromStdString(
        diagnostics::reportMailBody(text.toStdString(), summary.toStdString()));
    mail.attachmentPath = path;
    return handoff_->send(mail);
}

} // namespace dish::composer
