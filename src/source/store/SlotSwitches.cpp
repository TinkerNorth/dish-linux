// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/store/SlotSwitches.h"

#include <QString>

#include <optional>

namespace dish::source {

namespace {

void carryToggle(SlotToggleStore& store, const std::string& fromSlotId,
                 const std::string& toSlotId) {
    const std::optional<bool> carried =
        store.state().read([&fromSlotId](const SlotToggleMap& switches) -> std::optional<bool> {
            const auto it = switches.find(fromSlotId);
            if (it == switches.end()) { return std::nullopt; }
            return it->second;
        });
    if (!carried.has_value()) {
        store.forget(toSlotId);
        return;
    }
    store.setEnabled(toSlotId, *carried);
}

void carryQtToggle(QtSlotToggleStore& store, const QString& fromSlotId, const QString& toSlotId) {
    const std::optional<bool> carried =
        store.state().read([&fromSlotId](const QtSlotToggleMap& switches) -> std::optional<bool> {
            const auto it = switches.find(fromSlotId);
            if (it == switches.end()) { return std::nullopt; }
            return it->second;
        });
    if (!carried.has_value()) {
        store.forget(toSlotId);
        return;
    }
    store.setEnabled(toSlotId, *carried);
}

} // namespace

void carrySlotSwitches(const SlotSwitchStores& stores, const std::string& fromSlotId,
                       const std::string& toSlotId) {
    carryToggle(stores.motion, fromSlotId, toSlotId);
    carryQtToggle(stores.rumble, QString::fromStdString(fromSlotId),
                  QString::fromStdString(toSlotId));
    carryToggle(stores.mic, fromSlotId, toSlotId);
    carryToggle(stores.speaker, fromSlotId, toSlotId);
}

} // namespace dish::source
