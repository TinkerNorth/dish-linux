// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SlotToggleRepository — durable per-slot boolean switches stored as one compact
// JSON array under a caller-named QSettings key ("motion_preferences",
// "rumble_preferences", "mic_preferences", "speaker_preferences").
//
// Two invariants:
//   * get() on an unwritten slot returns std::nullopt; the store layer owns the default.
//   * Corrupt or non-array JSON reads as an empty list while preserving the on-disk
//     blob across writes (X-15).

#pragma once

#include "architecture/Repository.h"

#include <QSettings>
#include <QString>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace dish::repository {

struct SlotToggle {
    QString slotId;
    bool enabled = false;

    bool operator==(const SlotToggle&) const = default;
};

class SlotToggleRepository final : public arch::KeyedRepository<QString, SlotToggle> {
  public:
    // `listKey` isolates each switch family inside the shared QSettings store.
    // nullptr settings -> repository::makeSettings(); tests inject their own.
    explicit SlotToggleRepository(QString listKey, std::shared_ptr<QSettings> settings = nullptr);

    QString keyOf(const SlotToggle& value) const override { return value.slotId; }

    std::optional<SlotToggle> get(const QString& slotId) const override;
    std::vector<SlotToggle> all() const override;
    void put(const QString& slotId, const SlotToggle& value) override;
    void remove(const QString& slotId) override;
    void clear() override;
    bool isCorrupt() const;

    // Un-hide the KeyedRepository value-overloads the declarations above shadow.
    using arch::KeyedRepository<QString, SlotToggle>::put;
    using arch::KeyedRepository<QString, SlotToggle>::removeValue;

  private:
    QString listKey_;
    std::shared_ptr<QSettings> settings_;
    mutable std::mutex mutex_;
};

} // namespace dish::repository
