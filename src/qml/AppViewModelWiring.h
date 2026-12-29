// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Narrow wiring helpers that connect dish::AppModel subsystems to the 10
// bounded-context QML facades without pulling AppModel* into any sub-facade.

#pragma once

#include "composer/ApplyBindingCoordinator.h"
#include "composer/CaptureModeCoordinator.h"
#include "composer/DiagnosticsSessionCoordinator.h"
#include "composer/SlotIdentityTracker.h"
#include "core/reducer/DeepLink.h"
#include "core/reducer/HandheldEnvironment.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ControllerCardMaps.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsBundleMapper.h"
#include "qml/DiagnosticsViewModel.h"
#include "source/http/ConnectionSnapshotGateway.h"

#include <QString>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace dish {
class AppModel;
} // namespace dish

namespace dish::qml {

QVariantMap deepLinkToVariantMap(const reducer::DeepLink& link);

reducer::HandheldVerdict evaluateHandheldForModel(const dish::AppModel* model, bool cliHandheld,
                                                  const QString& layoutPrefToken);

SlotHardwareRoutes slotHardwareRoutesFor(const dish::AppModel* model, const QString& slotId);

void fetchConnectionSnapshot(dish::AppModel* model, const QString& key, int timeoutMs,
                             const source::ConnectionSnapshotGateway::RawReply& reply);

DiagnosticsBundleInputs gatherDiagnosticsBundleInputs(
    const dish::AppModel* model, const composer::DiagnosticsSessionCoordinator* session,
    const QString& appVersion,
    std::function<std::optional<diagnostics::Json>(const QString&, const QString&)> captureFor);

composer::ApplyBindingCoordinator::Callbacks
buildApplyBindingCallbacks(dish::AppModel* model, ControllersViewModel* controllers,
                           std::function<QString(const QString&)> resolveSlotIdForBind);

ControllersViewModel::Deps buildControllersDeps(dish::AppModel* model,
                                                composer::SlotIdentityTracker* slotTracker,
                                                composer::CaptureModeCoordinator* capture,
                                                std::function<bool()> isHandheldMode,
                                                std::function<BindingSetupViewModel*()> getSetup,
                                                std::function<void()> onCountsUpdated);

BindingSetupViewModel::Deps buildSetupDeps(dish::AppModel* model,
                                           composer::SlotIdentityTracker* slotTracker,
                                           ControllersViewModel* controllers);

DiagnosticsViewModel::Deps buildDiagnosticsDeps(dish::AppModel* model, const QString& appVersion,
                                                composer::CaptureModeCoordinator* capture,
                                                composer::DiagnosticsSessionCoordinator* session,
                                                ControllersViewModel* controllers,
                                                BindingSetupViewModel* setup,
                                                std::function<void()> onOwnershipChanged,
                                                std::function<bool()> shouldRunTelemetryTimer);

} // namespace dish::qml
