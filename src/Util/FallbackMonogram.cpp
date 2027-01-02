// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Util/FallbackMonogram.h"

#include <QStringView>
#include <QTextBoundaryFinder>

#include <array>

namespace dish::library {

namespace {

constexpr std::array<QStringView, 3> kArticles{u"the ", u"an ", u"a "};

// `words` has one space between two words and none at the ends, so a match has a word after it.
QStringView withoutLeadingArticle(QStringView words) {
    for (const QStringView article : kArticles) {
        if (words.startsWith(article, Qt::CaseInsensitive)) { return words.sliced(article.size()); }
    }
    return words;
}

QStringView firstClusters(QStringView text, int count) {
    QTextBoundaryFinder clusters(QTextBoundaryFinder::Grapheme, text);
    qsizetype end = 0;
    for (int i = 0; i < count && end < text.size(); ++i) { end = clusters.toNextBoundary(); }
    return text.first(end);
}

} // namespace

QString fallbackMonogram(const QString& title) {
    const QString words = title.simplified();
    const QString upper = withoutLeadingArticle(words).toString().toUpper();
    if (upper.isEmpty()) { return QStringLiteral("?"); }

    const qsizetype space = upper.indexOf(QLatin1Char(' '));
    if (space < 0) { return firstClusters(upper, 2).toString(); }
    const QStringView first = firstClusters(QStringView(upper).first(space), 1);
    const QStringView second = firstClusters(QStringView(upper).sliced(space + 1), 1);
    return first.toString() + second.toString();
}

} // namespace dish::library
