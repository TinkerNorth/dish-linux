// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QVariant projections and localized status/fix formatters for the
// Play surface, Play cards, App Library rows, Telemetry HUD, and Screen section.

#pragma once

#include "composer/MultiStreamController.h"
#include "composer/MultiStreamTypes.h"
#include "core/screen/ScreenDecisions.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <vector>

namespace dish::qml {

QString formatPlayStatusText(const dish::screen::PlayStatus& status);
QString formatPlayFixLabel(dish::screen::PlayStatusKind kind, bool& tonal);
QString formatPlayFixAction(dish::screen::PlayStatusKind kind);
QString localizeReconfigureNotice(composer::ReconfigureNoticeKind kind);
QString moonlightVendorDisplayLabel(const QString& vendor);

QString formatPlaySurfaceTitle(const composer::ActivePlayView& v);
QString formatPlaySurfaceStatus(const composer::ActivePlayView& v);
QString formatPlaySurfaceStats(const composer::MultiStreamController* controller);
QString formatResolvedAutoDisplaySummary(const dish::screen::DisplayProbeSnapshot& probe);

QVariantMap projectPlayTelemetryState(const composer::ActivePlayView& v);
QVariantMap projectPlayWindowState(const composer::ActivePlayView& v, const QString& pictureFigures,
                                   const QVariantList& switchApps);
QVariantList projectLibraryApps(const std::vector<composer::LibraryAppItem>& items);
QVariantList projectPlayCards(const composer::MultiStreamController* controller);
QVariantMap projectScreenSection(const composer::MultiStreamController* controller,
                                 const QString& connectionId);

} // namespace dish::qml
