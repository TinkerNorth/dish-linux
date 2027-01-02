// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/store/SlotToggleStore.h"

namespace dish::source {

SlotToggleMap SlotToggleStore::hydrate(repository::SlotToggleRepository* repo) {
    SlotToggleMap out;
    if (repo == nullptr) { return out; }
    for (const auto& pref : repo->all()) { out[pref.slotId.toStdString()] = pref.enabled; }
    return out;
}

SlotToggleStore::SlotToggleStore(repository::SlotToggleRepository* repo, bool defaultEnabled)
    : arch::StateSource<SlotToggleMap>(hydrate(repo)), repo_(repo),
      defaultEnabled_(defaultEnabled) {}

bool SlotToggleStore::isEnabled(const std::string& slotId) const {
    return state().read([this, &slotId](const SlotToggleMap& switches) {
        const auto it = switches.find(slotId);
        return it == switches.end() ? defaultEnabled_ : it->second;
    });
}

void SlotToggleStore::setEnabled(const std::string& slotId, bool enabled) {
    if (repo_ != nullptr) {
        if (repo_->isCorrupt()) { return; }
        repo_->put(repository::SlotToggle{QString::fromStdString(slotId), enabled});
    }
    setState([&](const SlotToggleMap& current) {
        SlotToggleMap next = current;
        next[slotId] = enabled;
        return next;
    });
}

void SlotToggleStore::forget(const std::string& slotId) {
    if (repo_ != nullptr) {
        if (repo_->isCorrupt()) { return; }
        repo_->remove(QString::fromStdString(slotId));
    }
    setState([&](const SlotToggleMap& current) {
        if (current.find(slotId) == current.end()) { return current; }
        SlotToggleMap next = current;
        next.erase(slotId);
        return next;
    });
}

QtSlotToggleMap QtSlotToggleStore::hydrate(repository::SlotToggleRepository* repo) {
    QtSlotToggleMap out;
    if (repo == nullptr) { return out; }
    for (const auto& pref : repo->all()) { out[pref.slotId] = pref.enabled; }
    return out;
}

QtSlotToggleStore::QtSlotToggleStore(repository::SlotToggleRepository* repo, bool defaultEnabled)
    : arch::StateSource<QtSlotToggleMap>(hydrate(repo)), repo_(repo),
      defaultEnabled_(defaultEnabled) {}

bool QtSlotToggleStore::isEnabled(const QString& slotId) const {
    return state().read([this, &slotId](const QtSlotToggleMap& switches) {
        const auto it = switches.find(slotId);
        return it == switches.end() ? defaultEnabled_ : it->second;
    });
}

void QtSlotToggleStore::setEnabled(const QString& slotId, bool enabled) {
    if (repo_ != nullptr) {
        if (repo_->isCorrupt()) { return; }
        repo_->put(repository::SlotToggle{slotId, enabled});
    }
    setState([&](const QtSlotToggleMap& current) {
        QtSlotToggleMap next = current;
        next[slotId] = enabled;
        return next;
    });
}

void QtSlotToggleStore::forget(const QString& slotId) {
    if (repo_ != nullptr) {
        if (repo_->isCorrupt()) { return; }
        repo_->remove(slotId);
    }
    setState([&](const QtSlotToggleMap& current) {
        if (current.find(slotId) == current.end()) { return current; }
        QtSlotToggleMap next = current;
        next.erase(slotId);
        return next;
    });
}

} // namespace dish::source
