// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Tracks logical controller slot identities across SDL <-> USB-Direct twin
// transitions so QML pages never hold stale slot ids mid-path-switch.
// Strictly pure composer layer: ZERO tr(), ZERO QVariant*, ZERO QtGui/QML.

#pragma once

#include "Models/Models.h"
#include "core/reducer/SlotIdentity.h"

#include <QHash>
#include <QList>
#include <QString>

#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dish::composer {

struct SlotIdentityMigration {
    QString fromId;
    QString toId;
    bool bothUnbound = false;
};

class SlotIdentityTracker {
  public:
    // Updates the known logical-identity table from the latest slot list and
    // returns genuine twin migrations (oldId -> newId) detected on this pass.
    std::vector<SlotIdentityMigration>
    updateFromSlots(const QList<models::ControllerSlot>& slotList);

    QString resolveCurrentSlotId(const QString& slotId,
                                 const QList<models::ControllerSlot>& slotList) const;
    QString resolveSlotIdForBind(const QString& slotId,
                                 const QList<models::ControllerSlot>& slotList) const;
    QString effectiveSlotId(const QString& slotId,
                            const QList<models::ControllerSlot>& slotList) const;

    std::optional<std::pair<int, int>> knownUsbIdentity(const QString& slotId) const;

  private:
    std::vector<reducer::SlotIdentityInfo>
    buildCurrent(const QList<models::ControllerSlot>& slotList) const;

    std::unordered_map<std::string, reducer::SlotIdentityInfo> known_;
    std::vector<reducer::SlotIdentityInfo> last_;
    QHash<QString, bool> lastBound_;
};

} // namespace dish::composer
