// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Typed virtualized QSortFilterProxyModel over a private diffed source model
// for AppLibraryPage (Games & Launchers). Keeps GridView/ListView delegate
// identity and scroll position intact across source refreshes, filter/sort
// changes, and per-row artwork updates (zero modelReset, zero layoutChanged
// on art notifications).

#pragma once

#include <QSet>
#include <QSortFilterProxyModel>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <memory>

namespace dish::qml {

class AppLibrarySourceModel;

struct AppLibraryRow {
    QString appId;
    QString name;
    QString sortTitle;
    QString kind;
    QString category;
    QString source;
    QString glyph;
    bool installed = true;
    bool running = false;
    bool closing = false;
    bool stillRunning = false;
    bool closable = false;
    qint64 lastPlayed = 0;
    int playtimeMinutes = 0;
    quint64 sizeOnDiskBytes = 0;
    int releaseYear = 0;
    QStringList genres;
    bool favorite = false;
    bool hdrSupported = false;
    bool hasCustomSettings = false;
    QString monogram;
    int fallbackPaletteIdx = 0;
    bool hasArt = false;
    bool artAvailable = false;
    QString artAspect;
    QString artUrl;
    bool hasHeroArt = false;
    QString heroArtUrl;
    bool hasLogoArt = false;
    QString logoArtUrl;

    bool operator==(const AppLibraryRow&) const = default;
};

class AppLibraryModel : public QSortFilterProxyModel {
    Q_OBJECT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY countChanged)
    Q_PROPERTY(QString connectionId READ connectionId NOTIFY filterChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(QString filterMode READ filterMode WRITE setFilterMode NOTIFY filterChanged)
    Q_PROPERTY(QString sourceFilter READ sourceFilter WRITE setSourceFilter NOTIFY filterChanged)
    Q_PROPERTY(QString sortMode READ sortMode WRITE setSortMode NOTIFY filterChanged)
    Q_PROPERTY(QString sectionKind READ sectionKind WRITE setSectionKind NOTIFY filterChanged)

  public:
    enum Role : std::uint16_t {
        AppIdRole = Qt::UserRole + 1,
        NameRole,
        SortTitleRole,
        KindRole,
        CategoryRole,
        SourceRole,
        GlyphRole,
        InstalledRole,
        RunningRole,
        ClosingRole,
        StillRunningRole,
        ClosableRole,
        LastPlayedRole,
        PlaytimeMinutesRole,
        SizeOnDiskBytesRole,
        ReleaseYearRole,
        FavoriteRole,
        HdrSupportedRole,
        HasCustomSettingsRole,
        MonogramRole,
        FallbackPaletteIdxRole,
        HasArtRole,
        ArtAvailableRole,
        ArtAspectRole,
        ArtUrlRole,
        HasHeroArtRole,
        HeroArtUrlRole,
        HasLogoArtRole,
        LogoArtUrlRole,
    };

    explicit AppLibraryModel(QString sectionKind = QStringLiteral("all"),
                             QObject* parent = nullptr);
    ~AppLibraryModel() override;

    int count() const noexcept { return rowCount(); }
    int totalCount() const noexcept;
    QString connectionId() const { return connectionId_; }
    QString searchQuery() const { return searchQuery_; }
    QString filterMode() const { return filterMode_; }
    QString sourceFilter() const { return sourceFilter_; }
    QString sortMode() const { return sortMode_; }
    QString sectionKind() const { return sectionKind_; }

    void setConnectionId(const QString& connectionId);
    void setSearchQuery(const QString& query);
    void setFilterMode(const QString& mode);
    void setSourceFilter(const QString& source);
    void setSortMode(const QString& mode);
    void setSectionKind(const QString& kind);

    // Sets the local persisted favorites set (appIds) for the current PC.
    void setLocalFavorites(const QSet<QString>& favoriteAppIds);

    // Diff-replaces the backing catalog snapshot (typically from
    // ScreenSessionManager::allAppsFor) without resetting the model.
    void setSourceApps(const QString& connectionId, const QVariantList& rawApps);

    // Surgical O(batch) artwork notification: emits dataChanged directly on
    // proxy indices so GridView never resets scroll position or re-sorts.
    void notifyArtReady(const QString& connectionId, const QStringList& appIds,
                        const std::function<void(AppLibraryRow&)>& updater);

    // Pure helper exposed for unit testing section classification.
    static bool isLauncherRow(const AppLibraryRow& row) noexcept;

    Q_INVOKABLE QString firstAppId() const;
    Q_INVOKABLE QVariantMap get(int row) const;

  Q_SIGNALS:
    void countChanged();
    void filterChanged();

  protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;
    bool lessThan(const QModelIndex& sourceLeft, const QModelIndex& sourceRight) const override;

  private:
    template <typename MutateFn> void applyFilterChange(MutateFn&& mutate);
    void notifyArtRows(const QList<int>& sourceRows, const QList<int>& roles);

    std::unique_ptr<AppLibrarySourceModel> source_;
    QString connectionId_;
    QString searchQuery_;
    QString filterMode_ = QStringLiteral("all");
    QString sourceFilter_ = QStringLiteral("all");
    QString sortMode_ = QStringLiteral("default");
    QString sectionKind_ = QStringLiteral("all"); // "all" | "launchers" | "games"
};

} // namespace dish::qml
