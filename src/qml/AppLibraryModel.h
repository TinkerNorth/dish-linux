// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Typed virtualized QAbstractListModel for AppLibraryPage (Games & Launchers).
// Replaces raw QVariantList Repeater instantiations so 500+ Steam/Playnite/
// Heroic/Lutris libraries scroll at 60-120 Hz with O(viewport) delegate memory,
// per-row 32 ms coalesced artwork updates (dataChanged without model resets),
// deterministic FNV-1a 64-bit fallback palette indexing, and persistent
// per-(pcId, appId) Favorites.

#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <cstdint>
#include <vector>

namespace dish::qml {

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
};

class AppLibraryModel : public QAbstractListModel {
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

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const noexcept { return static_cast<int>(filtered_.size()); }
    int totalCount() const noexcept { return static_cast<int>(allRows_.size()); }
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

    // Replaces the backing catalog snapshot (typically from ScreenSessionManager::allAppsFor)
    // and re-applies filtering/sorting with minimal row churn.
    void setSourceApps(const QString& connectionId, const QVariantList& rawApps);

    // Surgical O(batch) artwork notification: updates ONLY affected rows via
    // dataChanged() so GridView never resets scroll position or destroys delegates.
    void notifyArtReady(const QString& connectionId, const QStringList& appIds,
                        const std::function<void(AppLibraryRow&)>& updater);

    // Pure helper exposed for unit testing section classification.
    static bool isLauncherRow(const AppLibraryRow& row) noexcept;

    Q_INVOKABLE QString firstAppId() const {
        return filtered_.empty() ? QString() : filtered_.front().appId;
    }

  Q_SIGNALS:
    void countChanged();
    void filterChanged();

  private:
    void rebuildFiltered();

    QString connectionId_;
    QString searchQuery_;
    QString filterMode_ = QStringLiteral("all");
    QString sourceFilter_ = QStringLiteral("all");
    QString sortMode_ = QStringLiteral("default");
    QString sectionKind_ = QStringLiteral("all"); // "all" | "launchers" | "games"
    QSet<QString> localFavorites_;

    std::vector<AppLibraryRow> allRows_;
    std::vector<AppLibraryRow> filtered_;
};

} // namespace dish::qml
