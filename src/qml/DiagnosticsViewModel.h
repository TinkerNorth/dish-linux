// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for live telemetry footer, input inspector,
// stick bench, feedback bench, controller DB, controller capture, and support
// report / diagnostics bundle generation, exposed at `App.diagnostics`.

#pragma once

#include "Models/Models.h"
#include "architecture/Observable.h"
#include "composer/CaptureModeCoordinator.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionsComposer.h"
#include "composer/DiagnosticsSessionCoordinator.h"
#include "core/controllerdb/AttachedRecords.h"
#include "core/controllerdb/ControllerCatalog.h"
#include "core/diagnostics/WriteVerdict.h"
#include "core/input/StickHealth.h"
#include "core/reducer/BenchItems.h"
#include "core/reducer/DiagnosticsLog.h"
#include "qml/DiagnosticsBundleMapper.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/store/ControllerDbPreferenceStore.h"
#include "source/store/PadTestOutcomeStore.h"
#include "source/system/MachineIdentity.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <vector>

class QTimer;

namespace dish {
class SlotRouter;
} // namespace dish

namespace dish::composer {
class FeedbackBenchCoordinator;
} // namespace dish::composer

namespace dish::input {
class GamepadInputProcessor;
} // namespace dish::input

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source {
class DiagnosticsHandoff;
} // namespace dish::source

namespace dish::source::moon {
class MoonlightManager;
} // namespace dish::source::moon

namespace dish::qml {

class DiagnosticsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(int eventsPerSec READ eventsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(int sendsPerSec READ sendsPerSec NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong totalSent READ totalSent NOTIFY telemetryChanged)
    Q_PROPERTY(bool telemetryActive READ telemetryActive WRITE setTelemetryActive NOTIFY
                   telemetryActiveChanged)
    Q_PROPERTY(bool controllerDbChecksEnabled READ controllerDbChecksEnabled WRITE
                   setControllerDbChecksEnabled NOTIFY controllerDbChanged)
    Q_PROPERTY(QVariantMap controllerDb READ controllerDb NOTIFY controllerDbChanged)
    Q_PROPERTY(QString machineModel READ machineModel CONSTANT)
    Q_PROPERTY(QString osVersion READ osVersion CONSTANT)
    Q_PROPERTY(bool reportReady READ reportReady NOTIFY reportReadyChanged)
    Q_PROPERTY(QVariantMap controllerCapture READ controllerCapture NOTIFY controllerCaptureChanged)
    Q_PROPERTY(QVariantMap inputSnapshot READ inputSnapshot NOTIFY inputSnapshotChanged)
    Q_PROPERTY(QVariantMap stickTest READ stickTest NOTIFY stickTestChanged)

  public:
    struct Deps {
        QString appVersion;
        source::MachineIdentity machine;
        input::GamepadInputProcessor* processor = nullptr;
        const SlotRouter* router = nullptr;
        const net::WifiConnectionManager* wifi = nullptr;
        const source::moon::MoonlightManager* moonlight = nullptr;
        composer::FeedbackBenchCoordinator* bench = nullptr;
        composer::CaptureModeCoordinator* capture = nullptr;
        composer::DiagnosticsSessionCoordinator* session = nullptr;
        source::DiagnosticsHandoff* handoff = nullptr;
        source::ControllerDbPreferenceStore* controllerDbPrefs = nullptr;
        source::PadTestOutcomeStore* padOutcomes = nullptr;
        const arch::Observable<std::vector<reducer::DiagnosticsEvent>>* diagnosticsLog = nullptr;
        const arch::Observable<source::controllerdb::ControllerDbStatus>* controllerDbStatus =
            nullptr;

        std::function<std::vector<composer::ConnectionRow>()> connectionRows;
        std::function<QList<models::ControllerSlot>()> allSlots;
        std::function<QString(const QString&)> effectiveSlotId;
        std::function<QString(const QString&)> resolveCurrentSlotId;
        std::function<const models::ControllerSlot*(const QString&)> slotById;
        std::function<QString(const QString&)> moonlightBoundHostFor;
        std::function<int(const QString&, const QString&)> moonlightBindingType;
        std::function<int(const QString&, const QString&)> currentTypeForConnection;
        std::function<QList<composer::PickableType>(const QString&)> pickableTypesForConnection;
        std::function<QString(const QString&)> touchpadModeFor;
        std::function<bool(const QString&)> motionEnabledFor;
        std::function<bool(const QString&)> rumbleEnabledFor;
        std::function<bool(const QString&)> micEnabledFor;
        std::function<bool(const QString&)> speakerEnabledFor;
        std::function<QVariantList(const QString&, int, const QString&, const QString&,
                                   const QString&, bool, bool, int, bool, bool)>
            capabilityForCandidate;
        std::function<std::optional<controllerdb::AttachedIdentity>(const QString&)>
            attachedIdentity;
        std::function<controllerdb::CatalogPtr()> controllerCatalog;
        std::function<std::optional<diagnostics::WriteVerdict>(const QString&)> lastDirectWrite;
        std::function<void()> checkControllerDbNow;
        std::function<void(bool)> setInspectionActive;
        std::function<bool(const QString&, reducer::BenchItem)> benchOffers;
        std::function<void()> onOwnershipChanged;
        std::function<bool()> shouldRunTelemetryTimer;
        std::function<DiagnosticsBundleInputs()> gatherBundleInputs;
    };

    explicit DiagnosticsViewModel(Deps deps, QObject* parent = nullptr);
    ~DiagnosticsViewModel() override = default;

    DiagnosticsViewModel(const DiagnosticsViewModel&) = delete;
    DiagnosticsViewModel& operator=(const DiagnosticsViewModel&) = delete;

    int eventsPerSec() const noexcept { return eventsPerSec_; }
    int sendsPerSec() const noexcept { return sendsPerSec_; }
    qulonglong totalSent() const noexcept { return totalSent_; }
    bool telemetryActive() const noexcept { return telemetryActive_; }
    bool controllerDbChecksEnabled() const;
    QVariantMap controllerDb() const;
    QString machineModel() const { return deps_.machine.model; }
    QString osVersion() const { return deps_.machine.os; }
    bool reportReady() const;
    QVariantMap controllerCapture() const;
    QVariantMap inputSnapshot() const { return inputSnapshot_; }
    QVariantMap stickTest() const { return stickTest_; }
    bool isInspecting() const noexcept { return !inspectedSlotId_.isEmpty(); }

    void updateTelemetryTimer();
    void notifyDiagnosticsHostsChanged() { Q_EMIT diagnosticsHostsChanged(); }

    Q_INVOKABLE void setTelemetryActive(bool active);
    Q_INVOKABLE QVariantList diagnosticsHosts() const;
    Q_INVOKABLE QVariantMap diagnosticsHost(const QString& connectionId) const;
    Q_INVOKABLE QVariantMap bindingDiagnostics(const QString& slotId) const;
    Q_INVOKABLE QVariantList diagnosticsLog() const;
    Q_INVOKABLE void startInputInspection(const QString& slotId);
    Q_INVOKABLE void stopInputInspection();
    Q_INVOKABLE void startStickTest(const QString& kind);
    Q_INVOKABLE QStringList benchItems(const QString& slotId) const;
    Q_INVOKABLE void startBenchTest(const QString& slotId, const QString& test);
    Q_INVOKABLE void stopBenchTest(const QString& slotId);
    Q_INVOKABLE void answerBenchTest(const QString& slotId, bool worked);
    Q_INVOKABLE QVariantMap benchState(const QString& slotId) const;
    Q_INVOKABLE void setControllerDbChecksEnabled(bool enabled);
    Q_INVOKABLE void checkControllerDbNow();
    Q_INVOKABLE QVariantMap controllerRecordFacts(const QString& slotId) const;
    Q_INVOKABLE QVariantMap lastTestOutcome(const QString& slotId) const;
    Q_INVOKABLE QVariantList diagnosticsControllers() const;
    Q_INVOKABLE QString saveDiagnostics();
    Q_INVOKABLE void prepareReport();
    Q_INVOKABLE QString reportPreview(const QString& category, const QString& text,
                                      const QString& slotId) const;
    Q_INVOKABLE bool sendReport(const QString& category, const QString& categoryWords,
                                const QString& text, const QString& slotId, const QString& summary);
    Q_INVOKABLE bool captureController(const QString& slotId);

  Q_SIGNALS:
    void telemetryChanged();
    void telemetryActiveChanged();
    void diagnosticsLogChanged();
    void diagnosticsHostsChanged();
    void inputSnapshotChanged();
    void stickTestChanged();
    void controllerDbChanged();
    void testOutcomesChanged();
    void benchChanged();
    void diagnosticsMailHandedOff(bool viaMailClient, const QString& fileName);
    void reportReadyChanged();
    void controllerCaptureChanged();

  private:
    void onTelemetryTick();
    void onInspectionTick();
    void dropStickTest();
    void publishInputSnapshot(const QVariantMap& snapshot);
    void publishStickTest(std::int64_t nowMs);
    QString effectiveId(const QString& slotId) const;
    QVariantMap satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    QVariantMap moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                            const QString& hostId) const;
    composer::BundleFacts buildFacts(std::optional<composer::BundleReport> report,
                                     const QString& reportSlotId = QString()) const;

    Deps deps_;
    QTimer* telemetryTimer_ = nullptr;
    QTimer* inspectionTimer_ = nullptr;
    int eventsPerSec_ = 0;
    int sendsPerSec_ = 0;
    qulonglong totalSent_ = 0;
    bool telemetryActive_ = false;
    QString inspectedSlotId_;
    input::StickBench stickBench_;
    QVariantMap inputSnapshot_;
    QVariantMap stickTest_;
    arch::Observable<std::vector<reducer::DiagnosticsEvent>>::Subscription diagnosticsLogSub_;
    arch::Observable<source::controllerdb::ControllerDbStatus>::Subscription controllerDbSub_;
    arch::Observable<source::ControllerDbPreferences>::Subscription controllerDbPrefsSub_;
    arch::Observable<source::PadTestOutcomeMap>::Subscription outcomesSub_;
};

} // namespace dish::qml
