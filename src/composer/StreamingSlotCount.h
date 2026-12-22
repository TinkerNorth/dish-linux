// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// How many slots are actively streaming to a host — the upstream count the
// WakeStateComposer folds into a WakeState. Lives in composer/ rather than core/
// only because it speaks the Qt vocabulary of the connection layer.

#pragma once

#include "Models/Models.h"

#include <QList>

namespace dish::composer {

inline int streamingSlotCount(const QList<models::ControllerSlot>& slotList) {
    int count = 0;
    for (const auto& slot : slotList) {
        if (slot.streaming()) { ++count; }
    }
    return count;
}

} // namespace dish::composer
