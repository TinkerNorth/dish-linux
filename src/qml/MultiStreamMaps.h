// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QVariant projections for Protocol v8 Multi-Stream state, displays,
// viewer rosters, and active Cast sessions.

#pragma once

#include "composer/MultiStreamTypes.h"
#include "core/reducer/MultiStreamSessionReducer.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <optional>
#include <vector>

namespace dish::qml {

QString multiStreamCtaToken(reducer::StreamCtaKind kind);

QVariantList projectActiveCastSessions(const std::vector<composer::PcRecordView>& pcs);

QVariantMap projectMultiStreamState(bool supported,
                                    const std::optional<composer::PcRecordView>& pc);

} // namespace dish::qml
