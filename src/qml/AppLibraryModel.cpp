// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppLibraryModel.h"

#include "core/library/FallbackArt.h"
#include "core/screen/AppLibraryLogic.h"

#include <QVariantMap>

#include <algorithm>
#include <functional>

namespace dish::qml {

namespace {

AppLibraryRow rowFromVariantMap(const QVariantMap& m, const QSet<QString>& localFavs) {
    AppLibraryRow r;
    r.appId = m.value(QStringLiteral("appId")).toString();
    r.name = m.value(QStringLiteral("name")).toString();
    r.sortTitle = m.value(QStringLiteral("sortTitle")).toString();
    if (r.sortTitle.isEmpty()) { r.sortTitle = r.name; }
    r.kind = m.value(QStringLiteral("kind")).toString();
    r.category = m.value(QStringLiteral("category")).toString();
    r.source = m.value(QStringLiteral("source")).toString();
    r.glyph = m.value(QStringLiteral("glyph")).toString();
    r.installed = m.value(QStringLiteral("installed"), true).toBool();
    r.running = m.value(QStringLiteral("running"), false).toBool();
    r.closing = m.value(QStringLiteral("closing"), false).toBool();
    r.stillRunning = m.value(QStringLiteral("stillRunning"), false).toBool();
    r.closable = m.value(QStringLiteral("closable"), false).toBool();
    r.lastPlayed = m.value(QStringLiteral("lastPlayed"), qint64(0)).toLongLong();
    r.playtimeMinutes = m.value(QStringLiteral("playtimeMinutes"), 0).toInt();
    r.sizeOnDiskBytes = m.value(QStringLiteral("sizeOnDiskBytes"), quint64(0)).toULongLong();
    r.releaseYear = m.value(QStringLiteral("releaseYear"), 0).toInt();
    r.genres = m.value(QStringLiteral("genres")).toStringList();
    r.favorite = m.value(QStringLiteral("favorite"), false).toBool() || localFavs.contains(r.appId);
    r.hdrSupported = m.value(QStringLiteral("hdrSupported"), false).toBool();
    r.hasCustomSettings = m.value(QStringLiteral("hasCustomSettings"), false).toBool();
    r.monogram = m.value(QStringLiteral("monogram")).toString();
    if (r.monogram.isEmpty()) {
        r.monogram = QString::fromStdString(dish::library::fallbackMonogram(r.name.toStdString()));
    }
    if (m.contains(QStringLiteral("fallbackPaletteIdx"))) {
        r.fallbackPaletteIdx = m.value(QStringLiteral("fallbackPaletteIdx")).toInt() & 7;
    } else {
        r.fallbackPaletteIdx =
            static_cast<int>(dish::library::fallbackPaletteIndex(r.appId.toStdString()));
    }
    r.hasArt = m.value(QStringLiteral("hasArt"), false).toBool();
    r.artAvailable = m.value(QStringLiteral("artAvailable"), r.hasArt).toBool();
    r.artAspect = m.value(QStringLiteral("artAspect")).toString();
    r.artUrl = m.value(QStringLiteral("artUrl")).toString();
    r.hasHeroArt = m.value(QStringLiteral("hasHeroArt"), false).toBool();
    r.heroArtUrl = m.value(QStringLiteral("heroArtUrl")).toString();
    r.hasLogoArt = m.value(QStringLiteral("hasLogoArt"), false).toBool();
    r.logoArtUrl = m.value(QStringLiteral("logoArtUrl")).toString();
    return r;
}

dish::screen::LibraryItemKey itemKeyOf(const AppLibraryRow& r) {
    dish::screen::LibraryItemKey k;
    k.id = r.appId.toStdString();
    k.name = r.name.toStdString();
    k.sortTitle = r.sortTitle.toStdString();
    k.kind = r.kind.toStdString();
    k.category = r.category.toStdString();
    k.source = r.source.toStdString();
    k.installed = r.installed;
    k.running = r.running;
    k.favorite = r.favorite;
    k.hasCustomSettings = r.hasCustomSettings;
    k.lastPlayed = r.lastPlayed;
    k.playtimeMinutes = r.playtimeMinutes;
    k.sizeOnDiskBytes = r.sizeOnDiskBytes;
    return k;
}

} // namespace

AppLibraryModel::AppLibraryModel(QString sectionKind, QObject* parent)
    : QAbstractListModel(parent), sectionKind_(std::move(sectionKind)) {}

bool AppLibraryModel::isLauncherRow(const AppLibraryRow& row) noexcept {
    return row.category == QLatin1String("desktop") || row.category == QLatin1String("launcher") ||
           row.kind == QLatin1String("desktop") || row.kind == QLatin1String("steamBigPicture") ||
           row.kind == QLatin1String("bigPicture") || row.kind == QLatin1String("playnite") ||
           row.kind == QLatin1String("library") || row.appId == QLatin1String("desktop");
}

int AppLibraryModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) { return 0; }
    return static_cast<int>(filtered_.size());
}

QVariant AppLibraryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= filtered_.size()) {
        return {};
    }
    const AppLibraryRow& r = filtered_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case AppIdRole:
        return r.appId;
    case NameRole:
        return r.name;
    case SortTitleRole:
        return r.sortTitle;
    case KindRole:
        return r.kind;
    case CategoryRole:
        return r.category;
    case SourceRole:
        return r.source;
    case GlyphRole:
        return r.glyph;
    case InstalledRole:
        return r.installed;
    case RunningRole:
        return r.running;
    case ClosingRole:
        return r.closing;
    case StillRunningRole:
        return r.stillRunning;
    case ClosableRole:
        return r.closable;
    case LastPlayedRole:
        return r.lastPlayed;
    case PlaytimeMinutesRole:
        return r.playtimeMinutes;
    case SizeOnDiskBytesRole:
        return r.sizeOnDiskBytes;
    case ReleaseYearRole:
        return r.releaseYear;
    case FavoriteRole:
        return r.favorite;
    case HdrSupportedRole:
        return r.hdrSupported;
    case HasCustomSettingsRole:
        return r.hasCustomSettings;
    case MonogramRole:
        return r.monogram;
    case FallbackPaletteIdxRole:
        return r.fallbackPaletteIdx;
    case HasArtRole:
        return r.hasArt;
    case ArtAvailableRole:
        return r.artAvailable;
    case ArtAspectRole:
        return r.artAspect;
    case ArtUrlRole:
        return r.artUrl;
    case HasHeroArtRole:
        return r.hasHeroArt;
    case HeroArtUrlRole:
        return r.heroArtUrl;
    case HasLogoArtRole:
        return r.hasLogoArt;
    case LogoArtUrlRole:
        return r.logoArtUrl;
    default:
        return {};
    }
}

QHash<int, QByteArray> AppLibraryModel::roleNames() const {
    return {
        {AppIdRole, QByteArrayLiteral("appId")},
        {NameRole, QByteArrayLiteral("name")},
        {SortTitleRole, QByteArrayLiteral("sortTitle")},
        {KindRole, QByteArrayLiteral("kind")},
        {CategoryRole, QByteArrayLiteral("category")},
        {SourceRole, QByteArrayLiteral("source")},
        {GlyphRole, QByteArrayLiteral("glyph")},
        {InstalledRole, QByteArrayLiteral("installed")},
        {RunningRole, QByteArrayLiteral("running")},
        {ClosingRole, QByteArrayLiteral("closing")},
        {StillRunningRole, QByteArrayLiteral("stillRunning")},
        {ClosableRole, QByteArrayLiteral("closable")},
        {LastPlayedRole, QByteArrayLiteral("lastPlayed")},
        {PlaytimeMinutesRole, QByteArrayLiteral("playtimeMinutes")},
        {SizeOnDiskBytesRole, QByteArrayLiteral("sizeOnDiskBytes")},
        {ReleaseYearRole, QByteArrayLiteral("releaseYear")},
        {FavoriteRole, QByteArrayLiteral("favorite")},
        {HdrSupportedRole, QByteArrayLiteral("hdrSupported")},
        {HasCustomSettingsRole, QByteArrayLiteral("hasCustomSettings")},
        {MonogramRole, QByteArrayLiteral("monogram")},
        {FallbackPaletteIdxRole, QByteArrayLiteral("fallbackPaletteIdx")},
        {HasArtRole, QByteArrayLiteral("hasArt")},
        {ArtAvailableRole, QByteArrayLiteral("artAvailable")},
        {ArtAspectRole, QByteArrayLiteral("artAspect")},
        {ArtUrlRole, QByteArrayLiteral("artUrl")},
        {HasHeroArtRole, QByteArrayLiteral("hasHeroArt")},
        {HeroArtUrlRole, QByteArrayLiteral("heroArtUrl")},
        {HasLogoArtRole, QByteArrayLiteral("hasLogoArt")},
        {LogoArtUrlRole, QByteArrayLiteral("logoArtUrl")},
    };
}

void AppLibraryModel::setConnectionId(const QString& connectionId) {
    if (connectionId_ == connectionId) { return; }
    connectionId_ = connectionId;
    emit filterChanged();
}

void AppLibraryModel::setSearchQuery(const QString& query) {
    if (searchQuery_ == query) { return; }
    searchQuery_ = query;
    rebuildFiltered();
    emit filterChanged();
}

void AppLibraryModel::setFilterMode(const QString& mode) {
    const QString norm = mode.trimmed().isEmpty() ? QStringLiteral("all") : mode.trimmed();
    if (filterMode_ == norm) { return; }
    filterMode_ = norm;
    rebuildFiltered();
    emit filterChanged();
}

void AppLibraryModel::setSourceFilter(const QString& source) {
    const QString norm = source.trimmed().isEmpty() ? QStringLiteral("all") : source.trimmed();
    if (sourceFilter_ == norm) { return; }
    sourceFilter_ = norm;
    rebuildFiltered();
    emit filterChanged();
}

void AppLibraryModel::setSortMode(const QString& mode) {
    const QString norm = mode.trimmed().isEmpty() ? QStringLiteral("recent") : mode.trimmed();
    if (sortMode_ == norm) { return; }
    sortMode_ = norm;
    rebuildFiltered();
    emit filterChanged();
}

void AppLibraryModel::setSectionKind(const QString& kind) {
    const QString norm = kind.trimmed().isEmpty() ? QStringLiteral("all") : kind.trimmed();
    if (sectionKind_ == norm) { return; }
    sectionKind_ = norm;
    rebuildFiltered();
    emit filterChanged();
}

void AppLibraryModel::setLocalFavorites(const QSet<QString>& favoriteAppIds) {
    if (localFavorites_ == favoriteAppIds) { return; }
    localFavorites_ = favoriteAppIds;
    for (AppLibraryRow& row : allRows_) { row.favorite = localFavorites_.contains(row.appId); }
    rebuildFiltered();
}

void AppLibraryModel::setSourceApps(const QString& connectionId, const QVariantList& rawApps) {
    const bool connMoved = connectionId_ != connectionId;
    connectionId_ = connectionId;
    allRows_.clear();
    allRows_.reserve(static_cast<std::size_t>(rawApps.size()));
    for (const QVariant& v : rawApps) {
        if (v.canConvert<QVariantMap>()) {
            allRows_.push_back(rowFromVariantMap(v.toMap(), localFavorites_));
        }
    }
    rebuildFiltered();
    if (connMoved) { emit filterChanged(); }
}

void AppLibraryModel::notifyArtReady(const QString& connectionId, const QStringList& appIds,
                                     const std::function<void(AppLibraryRow&)>& updater) {
    if (connectionId != connectionId_ || appIds.isEmpty() || !updater) { return; }
    QSet<QString> targetSet(appIds.cbegin(), appIds.cend());
    for (AppLibraryRow& r : allRows_) {
        if (targetSet.contains(r.appId)) { updater(r); }
    }
    const QList<int> changedRoles{HasArtRole,     ArtUrlRole,     ArtAspectRole, HasHeroArtRole,
                                  HeroArtUrlRole, HasLogoArtRole, LogoArtUrlRole};
    for (std::size_t i = 0U; i < filtered_.size(); ++i) {
        if (targetSet.contains(filtered_[i].appId)) {
            updater(filtered_[i]);
            const QModelIndex idx = index(static_cast<int>(i), 0);
            emit dataChanged(idx, idx, changedRoles);
        }
    }
}

void AppLibraryModel::rebuildFiltered() {
    std::vector<AppLibraryRow> next;
    next.reserve(allRows_.size());

    const QString q = searchQuery_.trimmed();
    const bool onlyLaunchers = sectionKind_ == QLatin1String("launchers");
    const bool onlyGames = sectionKind_ == QLatin1String("games");

    for (const AppLibraryRow& row : allRows_) {
        const bool isLauncher = isLauncherRow(row);
        if (onlyLaunchers && !isLauncher) { continue; }
        if (onlyGames && isLauncher) { continue; }

        if (!q.isEmpty() && !row.name.contains(q, Qt::CaseInsensitive) &&
            !row.source.contains(q, Qt::CaseInsensitive)) {
            continue;
        }
        if (sourceFilter_ != QLatin1String("all") &&
            row.source.compare(sourceFilter_, Qt::CaseInsensitive) != 0) {
            continue;
        }
        if (filterMode_ == QLatin1String("running") && !row.running) { continue; }
        if (filterMode_ == QLatin1String("recent") && row.lastPlayed <= 0 && !row.running) {
            continue;
        }
        if (filterMode_ == QLatin1String("installed") && !row.installed) { continue; }
        if (filterMode_ == QLatin1String("favorites") && !row.favorite) { continue; }
        if (filterMode_ == QLatin1String("custom") && !row.hasCustomSettings) { continue; }
        next.push_back(row);
    }

    const std::string sortStd = sortMode_.toStdString();
    std::sort(next.begin(), next.end(), [&](const AppLibraryRow& a, const AppLibraryRow& b) {
        const auto ka = itemKeyOf(a);
        const auto kb = itemKeyOf(b);
        if (onlyLaunchers) { return dish::screen::compareLauncherItems(ka, kb); }
        if (sortStd == "name" || sortStd == "az") {
            return dish::screen::compareLibraryItemsBySort(ka, kb,
                                                           dish::screen::LibrarySortMode::NameAsc);
        }
        if (sortStd == "playtime") {
            return dish::screen::compareLibraryItemsBySort(ka, kb,
                                                           dish::screen::LibrarySortMode::Playtime);
        }
        if (sortStd == "size") {
            return dish::screen::compareLibraryItemsBySort(ka, kb,
                                                           dish::screen::LibrarySortMode::Size);
        }
        return dish::screen::compareLibraryItems(ka, kb);
    });

    beginResetModel();
    filtered_ = std::move(next);
    endResetModel();
    emit countChanged();
}

} // namespace dish::qml
