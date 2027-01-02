// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Persists user-pinned favorite apps per PC in QSettings (eliminates direct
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

    virtual QSet<QString> loadForPc(const QString& connectionId) const = 0;
    virtual void saveForPc(const QString& connectionId, const QSet<QString>& favs) const = 0;
    virtual void removeForPc(const QString& connectionId) const = 0;
    virtual void migratePcId(const QString& oldId, const QString& newId) const = 0;
};

class AppFavoritesRepository final : public IAppFavoritesRepository {
  public:
    explicit AppFavoritesRepository(std::shared_ptr<QSettings> settings = nullptr);

    QSet<QString> loadForPc(const QString& connectionId) const override;
    void saveForPc(const QString& connectionId, const QSet<QString>& favs) const override;
    void removeForPc(const QString& connectionId) const override;
    void migratePcId(const QString& oldId, const QString& newId) const override;

  private:
    std::shared_ptr<QSettings> settings_;
};

} // namespace dish::repository
