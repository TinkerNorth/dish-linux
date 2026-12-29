// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/DiagnosticsViewModel.h"

#include "Input/GamepadInputProcessor.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "app/SlotRouter.h"
#include "composer/DiagnosticsRecorder.h"
#include "composer/FeedbackBenchCoordinator.h"
#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/DiagnosticsBundle.h"
#include "source/diagnostics/DiagnosticsBundleJson.h"
#include "core/input/InputReadout.h"
#include "qml/DiagnosticsMaps.h"
#include "qml/RenderTokens.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/system/DiagnosticsHandoff.h"

#include <QLocale>
#include <QTimer>

#include <chrono>
#include <string>
#include <string_view>
#include <utility>

namespace dish::qml {

namespace {

constexpr int kInspectionPollMs = 33;

std::int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string stringsLocale() {
    std::vector<std::string> languages;
    for (const QString& language : QLocale().uiLanguages()) {
        languages.push_back(language.toStdString());
    }
    return controllerdb::stringsLocaleFor(languages);
}

std::string_view captureStateToken(const std::optional<diagnostics::CaptureProgress>& progress) {
    if (!progress.has_value()) { return "idle"; }
    switch (*progress) {
    case diagnostics::CaptureProgress::Capturing:
        return "capturing";
    case diagnostics::CaptureProgress::Captured:
        return "captured";
    case diagnostics::CaptureProgress::Failed:
        return "failed";
    }
    return "idle";
}

} // namespace

DiagnosticsViewModel::DiagnosticsViewModel(Deps deps, QObject* parent)
    : QObject(parent), deps_(std::move(deps)) {
    telemetryTimer_ = new QTimer(this);
    telemetryTimer_->setInterval(1'000);
    QObject::connect(telemetryTimer_, &QTimer::timeout, this,
                     &DiagnosticsViewModel::onTelemetryTick);

    inspectionTimer_ = new QTimer(this);
    inspectionTimer_->setInterval(kInspectionPollMs);
    QObject::connect(inspectionTimer_, &QTimer::timeout, this,
                     &DiagnosticsViewModel::onInspectionTick);

    if (deps_.diagnosticsLog != nullptr) {
        diagnosticsLogSub_ = deps_.diagnosticsLog->subscribe(
            [this](const std::vector<reducer::DiagnosticsEvent>&) {
                Q_EMIT diagnosticsLogChanged();
            },
            false);
    }
    if (deps_.controllerDbStatus != nullptr) {
        controllerDbSub_ = deps_.controllerDbStatus->subscribe(
            [this](const source::controllerdb::ControllerDbStatus&) {
                Q_EMIT controllerDbChanged();
            },
            false);
    }
    if (deps_.controllerDbPrefs != nullptr) {
        controllerDbPrefsSub_ = deps_.controllerDbPrefs->state().subscribe(
            [this](const source::ControllerDbPreferences&) { Q_EMIT controllerDbChanged(); },
            false);
    }
    if (deps_.padOutcomes != nullptr) {
        outcomesSub_ = deps_.padOutcomes->state().subscribe(
            [this](const source::PadTestOutcomeMap&) { Q_EMIT testOutcomesChanged(); }, false);
    }
    if (deps_.bench != nullptr) {
        QObject::connect(deps_.bench, &composer::FeedbackBenchCoordinator::benchChanged, this,
                         &DiagnosticsViewModel::benchChanged);
    }
    if (deps_.handoff != nullptr) {
        QObject::connect(deps_.handoff, &source::DiagnosticsHandoff::handedOff, this,
                         &DiagnosticsViewModel::diagnosticsMailHandedOff);
    }
    if (deps_.capture != nullptr) {
        QObject::connect(deps_.capture, &composer::CaptureModeCoordinator::controllerCaptureChanged,
                         this, &DiagnosticsViewModel::controllerCaptureChanged);
    }
    if (deps_.session != nullptr) {
        QObject::connect(deps_.session,
                         &composer::DiagnosticsSessionCoordinator::reportReadyChanged, this,
                         &DiagnosticsViewModel::reportReadyChanged);
    }
    onTelemetryTick();
    updateTelemetryTimer();
}

QString DiagnosticsViewModel::effectiveId(const QString& slotId) const {
    return deps_.effectiveSlotId ? deps_.effectiveSlotId(slotId) : slotId;
}

void DiagnosticsViewModel::setTelemetryActive(bool active) {
    if (telemetryActive_ == active) { return; }
    telemetryActive_ = active;
    Q_EMIT telemetryActiveChanged();
    updateTelemetryTimer();
}

void DiagnosticsViewModel::updateTelemetryTimer() {
    if (telemetryTimer_ == nullptr) { return; }
    const bool shouldRun =
        deps_.shouldRunTelemetryTimer ? deps_.shouldRunTelemetryTimer() : telemetryActive_;
    if (shouldRun) {
        if (!telemetryTimer_->isActive()) {
            onTelemetryTick();
            telemetryTimer_->start();
        }
    } else if (telemetryTimer_->isActive()) {
        telemetryTimer_->stop();
    }
}

void DiagnosticsViewModel::onTelemetryTick() {
    if (deps_.processor == nullptr) { return; }
    const auto snap = deps_.processor->drainTelemetry();
    if (snap.events == eventsPerSec_ && snap.sends == sendsPerSec_ &&
        snap.totalSent == totalSent_) {
        return;
    }
    eventsPerSec_ = snap.events;
    sendsPerSec_ = snap.sends;
    totalSent_ = snap.totalSent;
    Q_EMIT telemetryChanged();
}

QVariantList DiagnosticsViewModel::diagnosticsHosts() const {
    QVariantList out;
    if (!deps_.connectionRows) { return out; }
    for (const auto& link : deps_.connectionRows()) {
        const auto* conn =
            deps_.wifi != nullptr ? deps_.wifi->get(QString::fromStdString(link.id)) : nullptr;
        const HostSessionFacts facts =
            conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
        out.append(hostCardRow(link, facts));
    }
    return out;
}

QVariantMap DiagnosticsViewModel::diagnosticsHost(const QString& connectionId) const {
    if (!deps_.connectionRows) { return {}; }
    const std::string targetId = connectionId.toStdString();
    for (const auto& link : deps_.connectionRows()) {
        if (link.id != targetId) { continue; }
        const auto* conn = deps_.wifi != nullptr ? deps_.wifi->get(connectionId) : nullptr;
        const HostSessionFacts facts =
            conn != nullptr ? hostSessionFactsOf(*conn) : HostSessionFacts{};
        return hostCardRow(link, facts);
    }
    return {};
}

QVariantMap DiagnosticsViewModel::bindingDiagnostics(const QString& slotId) const {
    const QString eff = deps_.resolveCurrentSlotId ? deps_.resolveCurrentSlotId(slotId) : slotId;
    const auto* slot = (!eff.isEmpty() && deps_.slotById) ? deps_.slotById(eff) : nullptr;
    if (slot == nullptr) { return {}; }
    const QString moonlightHost =
        deps_.moonlightBoundHostFor ? deps_.moonlightBoundHostFor(eff) : QString();
    if (!moonlightHost.isEmpty()) { return moonlightBindingDiagnostics(*slot, moonlightHost); }
    if (slot->boundConnectionId.has_value()) {
        return satelliteBindingDiagnostics(*slot, *slot->boundConnectionId);
    }
    return {{QStringLiteral("bound"), false}};
}

QVariantMap DiagnosticsViewModel::satelliteBindingDiagnostics(const models::ControllerSlot& slot,
                                                              const QString& hostId) const {
    const auto* conn = deps_.wifi != nullptr ? deps_.wifi->get(hostId) : nullptr;
    const BindingWireFacts wire =
        conn != nullptr ? bindingWireFactsOf(*conn, slot.id) : BindingWireFacts{};
    const int nextType =
        deps_.currentTypeForConnection ? deps_.currentTypeForConnection(hostId, slot.id) : 0;
    const int type = bindingTypeOf(wire, nextType);
    const int touchpadPick =
        touchpadPickIndex(deps_.touchpadModeFor ? deps_.touchpadModeFor(hostId) : QString());
    QVariantMap row = bindingWireRow(wire);
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("satellite");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = composer::boundHostLabelOf(slot);
    row[QStringLiteral("touchpadPick")] = touchpadPick;
    row[QStringLiteral("solvedType")] = type;
    if (deps_.pickableTypesForConnection) {
        row[QStringLiteral("typeName")] =
            catalogTypeName(deps_.pickableTypesForConnection(hostId), type);
    }
    if (deps_.capabilityForCandidate) {
        row[QStringLiteral("capabilities")] = deps_.capabilityForCandidate(
            slot.id, type, QStringLiteral("satellite"), hostId,
            tokens::desiredPathToken(slot.desiredPath),
            !deps_.motionEnabledFor || deps_.motionEnabledFor(slot.id),
            !deps_.rumbleEnabledFor || deps_.rumbleEnabledFor(slot.id), touchpadPick,
            !deps_.micEnabledFor || deps_.micEnabledFor(slot.id),
            !deps_.speakerEnabledFor || deps_.speakerEnabledFor(slot.id));
    }
    return row;
}

QVariantMap DiagnosticsViewModel::moonlightBindingDiagnostics(const models::ControllerSlot& slot,
                                                              const QString& hostId) const {
    QString label = hostId;
    if (deps_.moonlight != nullptr) {
        if (const auto host = deps_.moonlight->row(hostId)) {
            label = !host->name.isEmpty() ? host->name : host->address;
        }
    }
    const int type = deps_.moonlightBindingType ? deps_.moonlightBindingType(hostId, slot.id) : 0;
    const int touchpadPick =
        touchpadPickIndex(deps_.touchpadModeFor ? deps_.touchpadModeFor(hostId) : QString());
    QVariantMap row = bindingWireRow(BindingWireFacts{});
    row[QStringLiteral("bound")] = true;
    row[QStringLiteral("hostKind")] = QStringLiteral("moonlight");
    row[QStringLiteral("hostId")] = hostId;
    row[QStringLiteral("hostLabel")] = label;
    row[QStringLiteral("touchpadPick")] = touchpadPick;
    row[QStringLiteral("solvedType")] = type;
    if (deps_.capabilityForCandidate) {
        row[QStringLiteral("capabilities")] = deps_.capabilityForCandidate(
            slot.id, type, QStringLiteral("moonlight"), hostId,
            tokens::desiredPathToken(slot.desiredPath),
            !deps_.motionEnabledFor || deps_.motionEnabledFor(slot.id),
            !deps_.rumbleEnabledFor || deps_.rumbleEnabledFor(slot.id), touchpadPick,
            !deps_.micEnabledFor || deps_.micEnabledFor(slot.id),
            !deps_.speakerEnabledFor || deps_.speakerEnabledFor(slot.id));
    }
    return row;
}

QVariantList DiagnosticsViewModel::diagnosticsLog() const {
    return deps_.diagnosticsLog != nullptr ? diagnosticsLogRows(deps_.diagnosticsLog->value())
                                           : QVariantList{};
}

void DiagnosticsViewModel::startInputInspection(const QString& slotId) {
    if (slotId != inspectedSlotId_) { dropStickTest(); }
    inspectedSlotId_ = slotId;
    if (deps_.setInspectionActive) { deps_.setInspectionActive(true); }
    if (deps_.onOwnershipChanged) { deps_.onOwnershipChanged(); }
    inspectionTimer_->start();
    onInspectionTick();
}

void DiagnosticsViewModel::dropStickTest() {
    const bool measuring = stickBench_.phase() == input::StickTestPhase::Running;
    if (measuring && !inspectedSlotId_.isEmpty() && deps_.bench != nullptr) {
        deps_.bench->cancel(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    stickBench_.clear();
}

void DiagnosticsViewModel::stopInputInspection() {
    inspectionTimer_->stop();
    dropStickTest();
    inspectedSlotId_.clear();
    if (deps_.setInspectionActive) { deps_.setInspectionActive(false); }
    if (deps_.onOwnershipChanged) { deps_.onOwnershipChanged(); }
    publishInputSnapshot({});
    publishStickTest(steadyNowMs());
}

void DiagnosticsViewModel::startStickTest(const QString& kind) {
    const auto parsed = stickTestKindFrom(kind);
    if (inspectedSlotId_.isEmpty() || !parsed.has_value()) { return; }
    const std::int64_t now = steadyNowMs();
    stickBench_.start(*parsed, now);
    if (deps_.bench != nullptr) {
        deps_.bench->start(inspectedSlotId_, benchTestOfStickKind(*parsed));
    }
    publishStickTest(now);
}

QStringList DiagnosticsViewModel::benchItems(const QString& slotId) const {
    return deps_.router != nullptr ? benchItemsRow(deps_.router->feedbackInputs(slotId))
                                   : QStringList{};
}

void DiagnosticsViewModel::startBenchTest(const QString& slotId, const QString& test) {
    const auto parsed = benchTestFrom(test);
    if (slotId.isEmpty() || !parsed.has_value() || deps_.bench == nullptr) { return; }
    if (deps_.benchOffers && !deps_.benchOffers(slotId, reducer::benchItemOf(*parsed))) { return; }
    deps_.bench->start(slotId, *parsed);
}

void DiagnosticsViewModel::stopBenchTest(const QString& slotId) {
    if (deps_.bench != nullptr) { deps_.bench->endNow(slotId); }
}

void DiagnosticsViewModel::answerBenchTest(const QString& slotId, bool worked) {
    if (deps_.bench != nullptr) { deps_.bench->answer(slotId, worked); }
}

QVariantMap DiagnosticsViewModel::benchState(const QString& slotId) const {
    if (deps_.bench == nullptr) { return {}; }
    return benchStateRow(BenchStateInputs{deps_.bench->runFor(slotId),
                                          deps_.bench->micMeterFor(slotId),
                                          deps_.bench->unavailableFor(slotId)});
}

void DiagnosticsViewModel::onInspectionTick() {
    if (deps_.processor == nullptr) { return; }
    const auto seen = deps_.processor->inspect(inspectedSlotId_.toStdString());
    publishInputSnapshot(inputSnapshotRow(seen));
    if (seen.raw.has_value()) {
        stickBench_.sample(input::stickSampleOf(seen.raw->lx, seen.raw->ly),
                           input::stickSampleOf(seen.raw->rx, seen.raw->ry));
    }
    const std::int64_t now = steadyNowMs();
    const bool wasRunning = stickBench_.phase() == input::StickTestPhase::Running;
    stickBench_.advance(now);
    if (wasRunning && stickBench_.phase() != input::StickTestPhase::Running &&
        deps_.bench != nullptr) {
        deps_.bench->endTest(inspectedSlotId_, benchTestOfStickKind(stickBench_.kind()));
    }
    publishStickTest(now);
}

void DiagnosticsViewModel::publishInputSnapshot(const QVariantMap& snapshot) {
    if (snapshot == inputSnapshot_) { return; }
    inputSnapshot_ = snapshot;
    Q_EMIT inputSnapshotChanged();
}

void DiagnosticsViewModel::publishStickTest(std::int64_t nowMs) {
    const QVariantMap next = stickTestRow(stickBench_, nowMs);
    if (next == stickTest_) { return; }
    stickTest_ = next;
    Q_EMIT stickTestChanged();
}

bool DiagnosticsViewModel::controllerDbChecksEnabled() const {
    return deps_.controllerDbPrefs != nullptr && deps_.controllerDbPrefs->checksEnabled();
}

void DiagnosticsViewModel::setControllerDbChecksEnabled(bool enabled) {
    if (deps_.controllerDbPrefs != nullptr) { deps_.controllerDbPrefs->setChecksEnabled(enabled); }
}

QVariantMap DiagnosticsViewModel::controllerDb() const {
    return deps_.controllerDbStatus != nullptr ? controllerDbRow(deps_.controllerDbStatus->value())
                                               : QVariantMap{};
}

void DiagnosticsViewModel::checkControllerDbNow() {
    if (deps_.checkControllerDbNow) { deps_.checkControllerDbNow(); }
}

QVariantMap DiagnosticsViewModel::controllerRecordFacts(const QString& slotId) const {
    const QString eff = effectiveId(slotId);
    const models::ControllerSlot* slot = deps_.slotById ? deps_.slotById(eff) : nullptr;
    RecordCardInputs inputs;
    if (deps_.attachedIdentity) { inputs.identity = deps_.attachedIdentity(eff); }
    if (deps_.controllerCatalog) { inputs.catalog = deps_.controllerCatalog(); }
    inputs.locale = stringsLocale();
    const bool overBluetooth = slot != nullptr && slot->bluetooth;
    inputs.transport =
        overBluetooth ? controllerdb::Transport::Bluetooth : controllerdb::Transport::Usb;
    inputs.host =
        controllerdb::HostFacts{deps_.machine.model.toStdString(), deps_.machine.kernelMajor};
    QVariantMap row = controllerRecordRow(inputs);
    if (deps_.lastDirectWrite) {
        row[QStringLiteral("lastWrite")] = writeVerdictRow(deps_.lastDirectWrite(eff));
    }
    if (deps_.padOutcomes != nullptr) {
        row[QStringLiteral("lastTest")] =
            testOutcomeRow(deps_.padOutcomes->lastFor(eff.toStdString()));
    }
    return row;
}

QVariantMap DiagnosticsViewModel::lastTestOutcome(const QString& slotId) const {
    if (deps_.padOutcomes == nullptr) { return {}; }
    return testOutcomeRow(deps_.padOutcomes->lastFor(effectiveId(slotId).toStdString()));
}

QVariantList DiagnosticsViewModel::diagnosticsControllers() const {
    QVariantList out;
    if (!deps_.allSlots) { return out; }
    for (const models::ControllerSlot& slot : deps_.allSlots()) {
        QVariantMap row;
        row[QStringLiteral("slotId")] = slot.id;
        row[QStringLiteral("name")] = slot.name;
        row[QStringLiteral("recordId")] = QString();
        row[QStringLiteral("chip")] = QString();
        const auto identity =
            deps_.attachedIdentity ? deps_.attachedIdentity(slot.id) : std::nullopt;
        if (identity.has_value() && identity->record.has_value()) {
            const controllerdb::ControllerRecord& record = *identity->record;
            const std::string_view chip = controllerdb::verificationChipToken(record.verification);
            row[QStringLiteral("recordId")] = QString::fromStdString(record.id);
            row[QStringLiteral("chip")] =
                QString::fromLatin1(chip.data(), static_cast<qsizetype>(chip.size()));
        }
        row[QStringLiteral("usbDirect")] = slot.usbDirect;
        row[QStringLiteral("bluetooth")] = slot.bluetooth;
        out.append(row);
    }
    return out;
}

bool DiagnosticsViewModel::reportReady() const {
    return deps_.session != nullptr && deps_.session->reportReady();
}

QVariantMap DiagnosticsViewModel::controllerCapture() const {
    const std::string_view state =
        deps_.capture != nullptr ? captureStateToken(deps_.capture->controllerCaptureProgress())
                                 : std::string_view("idle");
    QVariantMap row;
    row[QStringLiteral("slotId")] =
        deps_.capture != nullptr ? deps_.capture->controllerCaptureSlotId() : QString();
    row[QStringLiteral("state")] =
        QString::fromLatin1(state.data(), static_cast<qsizetype>(state.size()));
    return row;
}

bool DiagnosticsViewModel::captureController(const QString& slotId) {
    return deps_.capture != nullptr && deps_.capture->startControllerCapture(slotId);
}

composer::BundleFacts DiagnosticsViewModel::buildFacts(std::optional<composer::BundleReport> report,
                                                       const QString& reportSlotId) const {
    if (!deps_.gatherBundleInputs) { return composer::BundleFacts{}; }
    return buildBundleFactsFromInputs(deps_.gatherBundleInputs(), std::move(report), reportSlotId);
}

QString DiagnosticsViewModel::saveDiagnostics() {
    return deps_.session != nullptr ? deps_.session->saveDiagnostics(buildFacts(std::nullopt))
                                    : QString();
}

void DiagnosticsViewModel::prepareReport() {
    if (deps_.session == nullptr || !deps_.connectionRows) { return; }
    std::vector<std::string> live;
    for (const auto& link : deps_.connectionRows()) {
        const auto* conn =
            deps_.wifi != nullptr ? deps_.wifi->get(QString::fromStdString(link.id)) : nullptr;
        const bool askable =
            conn != nullptr && conn->client() && !isOlderDiagnosticsSatellite(*conn);
        if (askable) { live.push_back(link.id); }
    }
    deps_.session->prepareReport(live);
}

QString DiagnosticsViewModel::reportPreview(const QString& category, const QString& text,
                                            const QString& slotId) const {
    const auto rep = buildBundleReport(category, text, slotId, deps_.effectiveSlotId,
                                       deps_.slotById, deps_.attachedIdentity);
    return QString::fromStdString(composer::buildDiagnosticsBundle(buildFacts(rep, slotId)));
}

bool DiagnosticsViewModel::sendReport(const QString& category, const QString& categoryWords,
                                      const QString& text, const QString& slotId,
                                      const QString& summary) {
    if (deps_.session == nullptr) { return false; }
    const auto rep = buildBundleReport(category, text, slotId, deps_.effectiveSlotId,
                                       deps_.slotById, deps_.attachedIdentity);
    return deps_.session->sendReport(buildFacts(rep, slotId), categoryWords, text, summary,
                                     deps_.machine.model);
}

} // namespace dish::qml
