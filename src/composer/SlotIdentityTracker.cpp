// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/SlotIdentityTracker.h"

#include <QSet>

#include <utility>

namespace dish::composer {

std::vector<reducer::SlotIdentityInfo>
SlotIdentityTracker::buildCurrent(const QList<models::ControllerSlot>& slotList) const {
    std::vector<reducer::SlotIdentityInput> raw;
    raw.reserve(static_cast<std::size_t>(slotList.size()));
    for (const auto& s : slotList) {
        raw.push_back(reducer::SlotIdentityInput{
            s.id.toStdString(),
            s.vendorId,
            s.productId,
            s.usbDirect,
            s.bluetooth,
            s.bindable,
            s.padIdentity.toStdString(),
        });
    }
    return reducer::buildSlotIdentities(raw, known_);
}

std::vector<SlotIdentityMigration>
SlotIdentityTracker::updateFromSlots(const QList<models::ControllerSlot>& slotList) {
    const auto current = buildCurrent(slotList);
    for (const auto& info : current) {
        if (!info.id.empty()) { known_[info.id] = info; }
    }

    QSet<QString> currentIdSet;
    currentIdSet.reserve(slotList.size());
    QHash<QString, bool> nextBound;
    for (const auto& s : slotList) {
        currentIdSet.insert(s.id);
        nextBound.insert(s.id, s.boundConnectionId.has_value());
    }

    std::vector<SlotIdentityMigration> migrations;
    for (const auto& prev : last_) {
        const QString prevId = QString::fromStdString(prev.id);
        if (currentIdSet.contains(prevId)) { continue; }
        const std::string migrated =
            reducer::resolveSlotIdentity(prev.id, known_, current, false, false);
        if (migrated.empty() || migrated == prev.id) { continue; }
        const QString toId = QString::fromStdString(migrated);
        bool wasAlreadyPresent = false;
        for (const auto& oldS : last_) {
            if (oldS.id == migrated) {
                wasAlreadyPresent = true;
                break;
            }
        }
        if (wasAlreadyPresent) { continue; }
        migrations.push_back(SlotIdentityMigration{
            prevId, toId, !lastBound_.value(prevId, false) && !nextBound.value(toId, false)});
    }

    last_ = current;
    lastBound_ = std::move(nextBound);
    return migrations;
}

QString
SlotIdentityTracker::resolveCurrentSlotId(const QString& slotId,
                                          const QList<models::ControllerSlot>& slotList) const {
    return QString::fromStdString(reducer::resolveSlotIdentity(
        slotId.toStdString(), known_, buildCurrent(slotList), false, false));
}

QString
SlotIdentityTracker::resolveSlotIdForBind(const QString& slotId,
                                          const QList<models::ControllerSlot>& slotList) const {
    return QString::fromStdString(reducer::resolveSlotIdentity(slotId.toStdString(), known_,
                                                               buildCurrent(slotList), true, true));
}

QString SlotIdentityTracker::effectiveSlotId(const QString& slotId,
                                             const QList<models::ControllerSlot>& slotList) const {
    const QString resolved = resolveCurrentSlotId(slotId, slotList);
    return resolved.isEmpty() ? slotId : resolved;
}

std::optional<std::pair<int, int>>
SlotIdentityTracker::knownUsbIdentity(const QString& slotId) const {
    const auto it = known_.find(slotId.toStdString());
    if (it != known_.end() && it->second.hasUsbIdentity()) {
        return std::make_pair(it->second.vendorId, it->second.productId);
    }
    return std::nullopt;
}

} // namespace dish::composer
