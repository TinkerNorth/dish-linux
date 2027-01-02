// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// RememberedScreenGrantRepository — durable per-PC Protocol 6 screen grant
// record under keys::kScreenGrantsKey in the shared connection-store QSettings.

#pragma once

#include "Models/ScreenModels.h"
#include "architecture/Repository.h"

#include <QMap>
#include <QSettings>
#include <QString>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace dish::repository {

class RememberedScreenGrantRepository
    : public arch::KeyedRepository<QString, models::RememberedScreenGrant> {
  public:
    explicit RememberedScreenGrantRepository(std::shared_ptr<QSettings> settings = nullptr,
                                             bool mixedStanding = false);

    QString keyOf(const models::RememberedScreenGrant& value) const override { return value.id; }

    std::optional<models::RememberedScreenGrant> get(const QString& id) const override;
    std::vector<models::RememberedScreenGrant> all() const override;
    void put(const QString& id, const models::RememberedScreenGrant& value) override;
    void remove(const QString& id) override;
    void clear() override;

    using arch::KeyedRepository<QString, models::RememberedScreenGrant>::put;
    using arch::KeyedRepository<QString, models::RememberedScreenGrant>::removeValue;

  private:
    std::optional<QMap<QString, models::RememberedScreenGrant>> readEntries() const;
    void writeEntries(const QMap<QString, models::RememberedScreenGrant>& entries);

    std::shared_ptr<QSettings> settings_;
    bool mixedStanding_ = false;
    mutable std::mutex mutex_;
};

} // namespace dish::repository
