// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Persists user-pinned favorite apps per PC in dish.conf (eliminates direct
// QSettings access from src/qml/AppViewModel.cpp).

#pragma once

#include <QSet>
#include <QString>

#include <memory>

class QSettings;

namespace dish::repository {

class IAppFavoritesRepository {
  public:
    virtual ~IAppFavoritesRepository() = default;

    virtual QSet<QString> load() const = 0;
    virtual void save(const QSet<QString>& keys) const = 0;
};

class AppFavoritesRepository final : public IAppFavoritesRepository {
  public:
    explicit AppFavoritesRepository(std::shared_ptr<QSettings> settings = nullptr);

    QSet<QString> load() const override;
    void save(const QSet<QString>& keys) const override;

    static QString keyFor(const QString& connectionId, const QString& appId);

  private:
    std::shared_ptr<QSettings> settings_;
};

} // namespace dish::repository
