// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Repository owning offline JSON disk caching of Protocol 7 discovered app
// libraries (keeps filesystem I/O out of composer::AppLibraryCoordinator).

#pragma once

#include "Models/ScreenModels.h"

#include <QList>
#include <QString>

namespace dish::repository {

class IOfflineAppLibraryRepository {
  public:
    virtual ~IOfflineAppLibraryRepository() = default;

    virtual QList<models::ScreenAppDto> load(const QString& connectionId) const = 0;
    virtual void save(const QString& connectionId,
                      const QList<models::ScreenAppDto>& apps) const = 0;
    virtual void purge(const QString& connectionId) const = 0;
};

class OfflineAppLibraryRepository final : public IOfflineAppLibraryRepository {
  public:
    explicit OfflineAppLibraryRepository(QString rootDir = QString());

    QList<models::ScreenAppDto> load(const QString& connectionId) const override;
    void save(const QString& connectionId, const QList<models::ScreenAppDto>& apps) const override;
    void purge(const QString& connectionId) const override;

    static QString defaultRootDir();

  private:
    QString pathFor(const QString& connectionId) const;

    QString rootDir_;
};

} // namespace dish::repository
