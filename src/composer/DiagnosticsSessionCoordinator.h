// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns support-report preparation (HostSnapshotCollector with QPointer H2
// guard + power/thermal sampling) and diagnostics bundle file emission /
// desktop handoff.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "composer/HostSnapshotCollector.h"
#include "core/diagnostics/DeviceFacts.h"
#include "core/diagnostics/DiagnosticsBundle.h"
#include "source/system/DiagnosticsHandoff.h"

#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dish::composer {

class DiagnosticsSessionCoordinator : public QObject {
    Q_OBJECT

  public:
    struct SystemProbes {
        std::function<diagnostics::PowerFacts()> readPower;
        std::function<std::optional<diagnostics::ThermalState>()> readThermal;
        std::function<QString(const QString& fileName, const QByteArray& bytes)> saveBundleFile;
    };

    DiagnosticsSessionCoordinator(diagnostics::HostSnapshotGateway& gateway,
                                  source::DiagnosticsHandoff* handoff = nullptr,
                                  SystemProbes probes = {}, QObject* parent = nullptr);
    ~DiagnosticsSessionCoordinator() override = default;

    DiagnosticsSessionCoordinator(const DiagnosticsSessionCoordinator&) = delete;
    DiagnosticsSessionCoordinator& operator=(const DiagnosticsSessionCoordinator&) = delete;

    void prepareReport(const std::vector<std::string>& liveConnectionIds);
    bool reportReady() const noexcept { return reportReady_; }
    const HostSnapshots& hostSnapshots() const noexcept { return hostSnapshots_; }
    const diagnostics::PowerFacts& powerFacts() const noexcept { return power_; }
    const std::optional<diagnostics::ThermalState>& thermalState() const noexcept {
        return thermal_;
    }

    QString writeBundle(const BundleFacts& facts) const;
    QString saveDiagnostics(const BundleFacts& facts) const;
    bool sendReport(const BundleFacts& facts, const QString& categoryWords, const QString& text,
                    const QString& summary, const QString& machineModel) const;

  Q_SIGNALS:
    void reportReadyChanged();

  private:
    void onHostSnapshots(int generation, HostSnapshots snapshots);

    HostSnapshotCollector collector_;
    source::DiagnosticsHandoff* handoff_ = nullptr;
    SystemProbes probes_;
    HostSnapshots hostSnapshots_;
    diagnostics::PowerFacts power_;
    std::optional<diagnostics::ThermalState> thermal_;
    bool reportReady_ = false;
    int reportGeneration_ = 0;
};

} // namespace dish::composer
