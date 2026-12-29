// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "repository/OfflineAppLibraryRepository.h"

#include <QHash>

namespace dish::test {

class FakeOfflineAppLibraryRepository final : public repository::IOfflineAppLibraryRepository {
  public:
    QList<models::ScreenAppDto> load(const QString& connectionId) const override {
        return byConn_.value(connectionId);
    }

    void save(const QString& connectionId, const QList<models::ScreenAppDto>& apps) const override {
        byConn_.insert(connectionId, apps);
        ++saveCalls_;
    }

    void purge(const QString& connectionId) const override {
        byConn_.remove(connectionId);
        ++purgeCalls_;
    }

    void seed(const QString& connectionId, const QList<models::ScreenAppDto>& apps) {
        byConn_.insert(connectionId, apps);
    }

    int saveCalls() const noexcept { return saveCalls_; }
    int purgeCalls() const noexcept { return purgeCalls_; }

  private:
    mutable QHash<QString, QList<models::ScreenAppDto>> byConn_;
    mutable int saveCalls_ = 0;
    mutable int purgeCalls_ = 0;
};

} // namespace dish::test
