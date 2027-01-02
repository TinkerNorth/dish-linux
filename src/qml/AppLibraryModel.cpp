// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/AppLibraryModel.h"

#include "Util/FallbackMonogram.h"
#include "core/library/FallbackArt.h"
#include "core/screen/AppLibraryLogic.h"
#include "qml/ModelListDiff.h"

#include <QAbstractListModel>
#include <QSignalBlocker>
#include <QVariantMap>

#include <algorithm>
#include <utility>
#include <vector>

namespace dish::qml {

namespace {

struct SourceRowEntry {
    AppLibraryRow row;
    bool remoteFavorite = false;

    bool operator==(const SourceRowEntry&) const = default;
};

SourceRowEntry entryFromVariantMap(const QVariantMap& m, const QSet<QString>& localFavs) {
    SourceRowEntry entry;
    AppLibraryRow& r = entry.row;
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
    entry.remoteFavorite = m.value(QStringLiteral("favorite"), false).toBool();
    r.favorite = entry.remoteFavorite || localFavs.contains(r.appId);
    r.hdrSupported = m.value(QStringLiteral("hdrSupported"), false).toBool();
    r.hasCustomSettings = m.value(QStringLiteral("hasCustomSettings"), false).toBool();
    r.monogram = m.value(QStringLiteral("monogram")).toString();
    if (r.monogram.isEmpty()) { r.monogram = dish::library::fallbackMonogram(r.name); }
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
    return entry;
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

class AppLibrarySourceModel final : public QAbstractListModel {
  public:
    using ArtNotifyFn = std::function<void(const QList<int>&, const QList<int>&)>;

    explicit AppLibrarySourceModel(ArtNotifyFn onArtRows, QObject* parentObj = nullptr)
        : QAbstractListModel(parentObj), onArtRows_(std::move(onArtRows)) {}

    int rowCount(const QModelIndex& parentIdx = QModelIndex()) const override {
        if (parentIdx.isValid()) { return 0; }
        return static_cast<int>(entries_.size());
    }

    int totalCount() const noexcept { return static_cast<int>(entries_.size()); }

    const AppLibraryRow& rowAt(int rowIdx) const {
        return entries_[static_cast<std::size_t>(rowIdx)].row;
    }

    QVariant data(const QModelIndex& modelIdx, int role = Qt::DisplayRole) const override {
        if (!modelIdx.isValid() || modelIdx.row() < 0 ||
            static_cast<std::size_t>(modelIdx.row()) >= entries_.size()) {
            return {};
        }
        const AppLibraryRow& r = entries_[static_cast<std::size_t>(modelIdx.row())].row;
        using R = AppLibraryModel::Role;
        switch (role) {
        case R::AppIdRole:
            return r.appId;
        case R::NameRole:
            return r.name;
        case R::SortTitleRole:
            return r.sortTitle;
        case R::KindRole:
            return r.kind;
        case R::CategoryRole:
            return r.category;
        case R::SourceRole:
            return r.source;
        case R::GlyphRole:
            return r.glyph;
        case R::InstalledRole:
            return r.installed;
        case R::RunningRole:
            return r.running;
        case R::ClosingRole:
            return r.closing;
        case R::StillRunningRole:
            return r.stillRunning;
        case R::ClosableRole:
            return r.closable;
        case R::LastPlayedRole:
            return r.lastPlayed;
        case R::PlaytimeMinutesRole:
            return r.playtimeMinutes;
        case R::SizeOnDiskBytesRole:
            return r.sizeOnDiskBytes;
        case R::ReleaseYearRole:
            return r.releaseYear;
        case R::FavoriteRole:
            return r.favorite;
        case R::HdrSupportedRole:
            return r.hdrSupported;
        case R::HasCustomSettingsRole:
            return r.hasCustomSettings;
        case R::MonogramRole:
            return r.monogram;
        case R::FallbackPaletteIdxRole:
            return r.fallbackPaletteIdx;
        case R::HasArtRole:
            return r.hasArt;
        case R::ArtAvailableRole:
            return r.artAvailable;
        case R::ArtAspectRole:
            return r.artAspect;
        case R::ArtUrlRole:
            return r.artUrl;
        case R::HasHeroArtRole:
            return r.hasHeroArt;
        case R::HeroArtUrlRole:
            return r.heroArtUrl;
        case R::HasLogoArtRole:
            return r.hasLogoArt;
        case R::LogoArtUrlRole:
            return r.logoArtUrl;
        default:
            return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override {
        using R = AppLibraryModel::Role;
        return {
            {R::AppIdRole, QByteArrayLiteral("appId")},
            {R::NameRole, QByteArrayLiteral("name")},
            {R::SortTitleRole, QByteArrayLiteral("sortTitle")},
            {R::KindRole, QByteArrayLiteral("kind")},
            {R::CategoryRole, QByteArrayLiteral("category")},
            {R::SourceRole, QByteArrayLiteral("source")},
            {R::GlyphRole, QByteArrayLiteral("glyph")},
            {R::InstalledRole, QByteArrayLiteral("installed")},
            {R::RunningRole, QByteArrayLiteral("running")},
            {R::ClosingRole, QByteArrayLiteral("closing")},
            {R::StillRunningRole, QByteArrayLiteral("stillRunning")},
            {R::ClosableRole, QByteArrayLiteral("closable")},
            {R::LastPlayedRole, QByteArrayLiteral("lastPlayed")},
            {R::PlaytimeMinutesRole, QByteArrayLiteral("playtimeMinutes")},
            {R::SizeOnDiskBytesRole, QByteArrayLiteral("sizeOnDiskBytes")},
            {R::ReleaseYearRole, QByteArrayLiteral("releaseYear")},
            {R::FavoriteRole, QByteArrayLiteral("favorite")},
            {R::HdrSupportedRole, QByteArrayLiteral("hdrSupported")},
            {R::HasCustomSettingsRole, QByteArrayLiteral("hasCustomSettings")},
            {R::MonogramRole, QByteArrayLiteral("monogram")},
            {R::FallbackPaletteIdxRole, QByteArrayLiteral("fallbackPaletteIdx")},
            {R::HasArtRole, QByteArrayLiteral("hasArt")},
            {R::ArtAvailableRole, QByteArrayLiteral("artAvailable")},
            {R::ArtAspectRole, QByteArrayLiteral("artAspect")},
            {R::ArtUrlRole, QByteArrayLiteral("artUrl")},
            {R::HasHeroArtRole, QByteArrayLiteral("hasHeroArt")},
            {R::HeroArtUrlRole, QByteArrayLiteral("heroArtUrl")},
            {R::HasLogoArtRole, QByteArrayLiteral("hasLogoArt")},
            {R::LogoArtUrlRole, QByteArrayLiteral("logoArtUrl")},
        };
    }

    QVariantMap mapAt(int rowIdx) const {
        const QModelIndex idx = index(rowIdx, 0);
        if (!idx.isValid()) { return {}; }
        QVariantMap out;
        const auto roles = roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            out.insert(QString::fromLatin1(it.value()), data(idx, it.key()));
        }
        return out;
    }

    void setLocalFavorites(const QSet<QString>& favoriteAppIds) {
        if (localFavorites_ == favoriteAppIds) { return; }
        localFavorites_ = favoriteAppIds;
        for (int rowIdx = 0; rowIdx < static_cast<int>(entries_.size()); ++rowIdx) {
            SourceRowEntry& entry = entries_[static_cast<std::size_t>(rowIdx)];
            const bool nextFav = entry.remoteFavorite || localFavorites_.contains(entry.row.appId);
            if (entry.row.favorite == nextFav) { continue; }
            entry.row.favorite = nextFav;
            const QModelIndex idx = index(rowIdx, 0);
            emit dataChanged(idx, idx, {AppLibraryModel::FavoriteRole});
        }
    }

    void setRawApps(const QVariantList& rawApps) {
        std::vector<SourceRowEntry> next;
        next.reserve(static_cast<std::size_t>(rawApps.size()));
        for (const QVariant& v : rawApps) {
            if (v.canConvert<QVariantMap>()) {
                next.push_back(entryFromVariantMap(v.toMap(), localFavorites_));
            }
        }

        detail::syncListById(
            entries_, next, [](const SourceRowEntry& e) { return e.row.appId; },
            [](const SourceRowEntry& cur, const SourceRowEntry& nxt) -> std::optional<QList<int>> {
                if (cur == nxt) { return std::nullopt; }
                return QList<int>{};
            },
            [this](int first, int last) {
                beginRemoveRows(QModelIndex{}, first, last);
                entries_.erase(entries_.begin() + first, entries_.begin() + last + 1);
                endRemoveRows();
            },
            [this](int from, int to) {
                beginMoveRows(QModelIndex{}, from, from, QModelIndex{}, to < from ? to : to + 1);
                auto item = std::move(entries_[static_cast<std::size_t>(from)]);
                entries_.erase(entries_.begin() + from);
                entries_.insert(entries_.begin() + to, std::move(item));
                endMoveRows();
            },
            [this, &next](int first, int last) {
                beginInsertRows(QModelIndex{}, first, last);
                entries_.insert(entries_.begin() + first, next.begin() + first,
                                next.begin() + last + 1);
                endInsertRows();
            },
            [this](int first, int last, const QList<int>& roles) {
                emit dataChanged(index(first, 0), index(last, 0), roles);
            });
    }

    void notifyArtReady(const QStringList& appIds,
                        const std::function<void(AppLibraryRow&)>& updater) {
        QSet<QString> targetSet(appIds.cbegin(), appIds.cend());
        QList<int> updatedRows;
        for (int rowIdx = 0; rowIdx < static_cast<int>(entries_.size()); ++rowIdx) {
            AppLibraryRow& r = entries_[static_cast<std::size_t>(rowIdx)].row;
            if (!targetSet.contains(r.appId)) { continue; }
            updater(r);
            updatedRows.push_back(rowIdx);
        }
        if (updatedRows.isEmpty() || !onArtRows_) { return; }
        using R = AppLibraryModel::Role;
        const QList<int> changedRoles{R::HasArtRole,     R::ArtAvailableRole, R::ArtUrlRole,
                                      R::ArtAspectRole,  R::HasHeroArtRole,   R::HeroArtUrlRole,
                                      R::HasLogoArtRole, R::LogoArtUrlRole};
        onArtRows_(updatedRows, changedRoles);
    }

  private:
    ArtNotifyFn onArtRows_;
    QSet<QString> localFavorites_;
    std::vector<SourceRowEntry> entries_;
};

AppLibraryModel::AppLibraryModel(QString sectionKind, QObject* parent)
    : QSortFilterProxyModel(parent),
      source_(std::make_unique<AppLibrarySourceModel>(
          [this](const QList<int>& rows, const QList<int>& roles) { notifyArtRows(rows, roles); },
          nullptr)),
      sectionKind_(std::move(sectionKind)) {
    setSourceModel(source_.get());
    setDynamicSortFilter(true);
    sort(0, Qt::AscendingOrder);

    QObject::connect(this, &QAbstractItemModel::rowsInserted, this, &AppLibraryModel::countChanged);
    QObject::connect(this, &QAbstractItemModel::rowsRemoved, this, &AppLibraryModel::countChanged);
    QObject::connect(this, &QAbstractItemModel::modelReset, this, &AppLibraryModel::countChanged);
    QObject::connect(source_.get(), &QAbstractItemModel::rowsInserted, this,
                     &AppLibraryModel::countChanged);
    QObject::connect(source_.get(), &QAbstractItemModel::rowsRemoved, this,
                     &AppLibraryModel::countChanged);
    QObject::connect(source_.get(), &QAbstractItemModel::modelReset, this,
                     &AppLibraryModel::countChanged);
}

AppLibraryModel::~AppLibraryModel() {
    const QSignalBlocker blocker(this);
    QObject::disconnect(this, &QAbstractItemModel::rowsInserted, this,
                        &AppLibraryModel::countChanged);
    QObject::disconnect(this, &QAbstractItemModel::rowsRemoved, this,
                        &AppLibraryModel::countChanged);
    QObject::disconnect(this, &QAbstractItemModel::modelReset, this,
                        &AppLibraryModel::countChanged);
    if (source_) { QObject::disconnect(source_.get(), nullptr, this, nullptr); }
    setSourceModel(nullptr);
    source_.reset();
}

int AppLibraryModel::totalCount() const noexcept { return source_ ? source_->totalCount() : 0; }

bool AppLibraryModel::isLauncherRow(const AppLibraryRow& row) noexcept {
    return row.category == QLatin1String("desktop") || row.category == QLatin1String("launcher") ||
           row.kind == QLatin1String("desktop") || row.kind == QLatin1String("steamBigPicture") ||
           row.kind == QLatin1String("bigPicture") || row.kind == QLatin1String("playnite") ||
           row.kind == QLatin1String("library") || row.appId == QLatin1String("desktop");
}

template <typename MutateFn> void AppLibraryModel::applyFilterChange(MutateFn&& mutate) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    std::forward<MutateFn>(mutate)();
    endFilterChange(Direction::Rows);
#else
    std::forward<MutateFn>(mutate)();
    invalidateRowsFilter();
#endif
}

void AppLibraryModel::setConnectionId(const QString& connectionId) {
    if (connectionId_ == connectionId) { return; }
    connectionId_ = connectionId;
    emit filterChanged();
}

void AppLibraryModel::setSearchQuery(const QString& query) {
    if (searchQuery_ == query) { return; }
    applyFilterChange([&] { searchQuery_ = query; });
    emit filterChanged();
}

void AppLibraryModel::setFilterMode(const QString& mode) {
    const QString norm = mode.trimmed().isEmpty() ? QStringLiteral("all") : mode.trimmed();
    if (filterMode_ == norm) { return; }
    applyFilterChange([&] { filterMode_ = norm; });
    emit filterChanged();
}

void AppLibraryModel::setSourceFilter(const QString& source) {
    const QString norm = source.trimmed().isEmpty() ? QStringLiteral("all") : source.trimmed();
    if (sourceFilter_ == norm) { return; }
    applyFilterChange([&] { sourceFilter_ = norm; });
    emit filterChanged();
}

void AppLibraryModel::setSortMode(const QString& mode) {
    const QString norm = mode.trimmed().isEmpty() ? QStringLiteral("default") : mode.trimmed();
    if (sortMode_ == norm) { return; }
    sortMode_ = norm;
    invalidate();
    emit filterChanged();
}

void AppLibraryModel::setSectionKind(const QString& kind) {
    const QString norm = kind.trimmed().isEmpty() ? QStringLiteral("all") : kind.trimmed();
    if (sectionKind_ == norm) { return; }
    sectionKind_ = norm;
    invalidate();
    emit filterChanged();
}

void AppLibraryModel::setLocalFavorites(const QSet<QString>& favoriteAppIds) {
    if (source_) { source_->setLocalFavorites(favoriteAppIds); }
}

void AppLibraryModel::setSourceApps(const QString& connectionId, const QVariantList& rawApps) {
    const bool connMoved = connectionId_ != connectionId;
    connectionId_ = connectionId;
    if (source_) { source_->setRawApps(rawApps); }
    if (connMoved) { emit filterChanged(); }
}

void AppLibraryModel::notifyArtReady(const QString& connectionId, const QStringList& appIds,
                                     const std::function<void(AppLibraryRow&)>& updater) {
    if (connectionId != connectionId_ || appIds.isEmpty() || !updater || !source_) { return; }
    source_->notifyArtReady(appIds, updater);
}

QString AppLibraryModel::firstAppId() const {
    if (rowCount() <= 0) { return {}; }
    return data(index(0, 0), AppIdRole).toString();
}

QVariantMap AppLibraryModel::get(int row) const {
    if (!source_) { return {}; }
    const QModelIndex proxyIdx = index(row, 0);
    if (!proxyIdx.isValid()) { return {}; }
    return source_->mapAt(mapToSource(proxyIdx).row());
}

bool AppLibraryModel::filterAcceptsRow(int sourceRow, const QModelIndex& /*sourceParent*/) const {
    if (!source_) { return false; }
    const AppLibraryRow& row = source_->rowAt(sourceRow);
    const bool onlyLaunchers = sectionKind_ == QLatin1String("launchers");
    const bool onlyGames = sectionKind_ == QLatin1String("games");
    const bool isLauncher = isLauncherRow(row);
    if (onlyLaunchers && !isLauncher) { return false; }
    if (onlyGames && isLauncher) { return false; }

    const QString q = searchQuery_.trimmed();
    if (!q.isEmpty() && !row.name.contains(q, Qt::CaseInsensitive) &&
        !row.source.contains(q, Qt::CaseInsensitive)) {
        return false;
    }
    if (sourceFilter_ != QLatin1String("all") &&
        row.source.compare(sourceFilter_, Qt::CaseInsensitive) != 0) {
        return false;
    }
    if (filterMode_ == QLatin1String("running") && !row.running) { return false; }
    if (filterMode_ == QLatin1String("recent") && row.lastPlayed <= 0 && !row.running) {
        return false;
    }
    if (filterMode_ == QLatin1String("installed") && !row.installed) { return false; }
    if (filterMode_ == QLatin1String("favorites") && !row.favorite) { return false; }
    if (filterMode_ == QLatin1String("custom") && !row.hasCustomSettings) { return false; }
    return true;
}

bool AppLibraryModel::lessThan(const QModelIndex& sourceLeft,
                               const QModelIndex& sourceRight) const {
    if (!source_) { return sourceLeft.row() < sourceRight.row(); }
    const AppLibraryRow& a = source_->rowAt(sourceLeft.row());
    const AppLibraryRow& b = source_->rowAt(sourceRight.row());
    const auto ka = itemKeyOf(a);
    const auto kb = itemKeyOf(b);

    auto strictOrder = [&](bool aBeforeB, bool bBeforeA) -> bool {
        if (aBeforeB != bBeforeA) { return aBeforeB; }
        return sourceLeft.row() < sourceRight.row();
    };

    if (sectionKind_ == QLatin1String("launchers")) {
        return strictOrder(dish::screen::compareLauncherItems(ka, kb),
                           dish::screen::compareLauncherItems(kb, ka));
    }

    const std::string sortStd = sortMode_.toStdString();
    if (sortStd == "size") {
        if (a.sizeOnDiskBytes != b.sizeOnDiskBytes) {
            return a.sizeOnDiskBytes > b.sizeOnDiskBytes;
        }
        return strictOrder(
            dish::screen::compareLibraryItems(ka, kb, dish::screen::LibrarySortMode::NameAsc),
            dish::screen::compareLibraryItems(kb, ka, dish::screen::LibrarySortMode::NameAsc));
    }
    const dish::screen::LibrarySortMode mode = (sortStd == "az")
                                                   ? dish::screen::LibrarySortMode::NameAsc
                                                   : dish::screen::parseLibrarySortMode(sortStd);
    return strictOrder(dish::screen::compareLibraryItems(ka, kb, mode),
                       dish::screen::compareLibraryItems(kb, ka, mode));
}

void AppLibraryModel::notifyArtRows(const QList<int>& sourceRows, const QList<int>& roles) {
    if (!source_) { return; }
    // Emit art-only role changes straight on proxy indices so dynamicSortFilter
    // never re-evaluates filterAcceptsRow()/lessThan() for artwork refreshes.
    for (const int srcRow : sourceRows) {
        const QModelIndex proxyIdx = mapFromSource(source_->index(srcRow, 0));
        if (proxyIdx.isValid()) { emit dataChanged(proxyIdx, proxyIdx, roles); }
    }
}

} // namespace dish::qml
