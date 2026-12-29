// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless mapper assembling composer::BundleFacts from live controller,
// host, session, and diagnostics snapshot inputs without pulling AppModel into
// DiagnosticsViewModel.

#pragma once

#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "Models/Models.h"
#include "composer/ConnectionsComposer.h"
#include "composer/HostSnapshotCollector.h"
#include "core/controllerdb/AttachedRecords.h"
#include "core/diagnostics/DiagnosticsBundle.h"
#include "core/diagnostics/HostSnapshot.h"
#include "core/diagnostics/WriteVerdict.h"
#include "core/reducer/DiagnosticsLog.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/store/PadTestOutcomeStore.h"
#include "source/system/MachineIdentity.h"
#include "source/usb/UsbGamepadManager.h"

#include <QList>
#include <QString>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dish {
class SlotRouter;
} // namespace dish

namespace dish::net {
class WifiConnection;
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::audio {
class SpeakerPlayoutEngine;
} // namespace dish::source::audio

namespace dish::qml {

struct DiagnosticsBundleInputs {
    QString appVersion;
    source::MachineIdentity machine;
    diagnostics::PowerFacts power;
    std::optional<diagnostics::ThermalState> thermal;
    source::controllerdb::ControllerDbStatus controllerDb;
    QList<models::ControllerSlot> slotList;
    std::vector<composer::ConnectionRow> connectionRows;
    QList<source::moon::MoonlightRow> moonlightRows;
    std::vector<reducer::DiagnosticsEvent> diagnosticsLog;
    composer::HostSnapshots hostSnapshots;

    const net::WifiConnectionManager* wifi = nullptr;
    const source::moon::MoonlightManager* moonlight = nullptr;
    const input::GamepadInputProcessor* processor = nullptr;
    const input::SDLGamepadBridge* bridge = nullptr;
    const SlotRouter* router = nullptr;
    const source::audio::SpeakerPlayoutEngine* speakerEngine = nullptr;
    const source::PadTestOutcomeStore* padOutcomes = nullptr;

    std::function<std::optional<controllerdb::AttachedIdentity>(const QString&)> attachedIdentity;
    std::function<std::optional<source::usb::UsbDeviceInfo>(const QString&)> directDeviceFor;
    std::function<std::optional<diagnostics::WriteVerdict>(const QString&)> lastDirectWrite;
    std::function<std::optional<models::CatalogDto>(const QString&)> cachedCatalog;
    std::function<std::optional<diagnostics::Json>(const QString&, const QString&)> captureFor;
};

bool isOlderDiagnosticsSatellite(const net::WifiConnection& conn);

composer::BundleFacts buildBundleFactsFromInputs(const DiagnosticsBundleInputs& in,
                                                 std::optional<composer::BundleReport> report,
                                                 const QString& reportSlotId = QString());

std::optional<composer::BundleReport> buildBundleReport(
    const QString& category, const QString& text, const QString& slotId,
    const std::function<QString(const QString&)>& effectiveSlotId,
    const std::function<const models::ControllerSlot*(const QString&)>& slotById,
    const std::function<std::optional<controllerdb::AttachedIdentity>(const QString&)>&
        attachedIdentity);

} // namespace dish::qml
