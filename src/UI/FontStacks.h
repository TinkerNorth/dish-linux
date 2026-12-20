// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop font stacks (D-0, D-76): Dish never bundles a UI font over the desktop's own.
// `pickFamily` takes the available list as an argument so the ordering rule is testable
// without a live font database.

#pragma once

#include <QCoreApplication>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QString>
#include <QStringList>

namespace dish::ui {

// Case-insensitive: fontconfig's reported casing varies by family.
inline QString pickFamily(const QStringList& candidates, const QStringList& available,
                          const QString& fallback) {
    for (const QString& candidate : candidates) {
        for (const QString& family : available) {
            if (family.compare(candidate, Qt::CaseInsensitive) == 0) { return family; }
        }
    }
    return fallback;
}

inline QStringList monoCandidates() {
    return {QStringLiteral("Noto Sans Mono"), QStringLiteral("DejaVu Sans Mono"),
            QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"),
            QStringLiteral("Fira Mono"),      QStringLiteral("Source Code Pro"),
            QStringLiteral("Liberation Mono")};
}

inline QString preferredMonoFamily() {
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) == nullptr) {
        return QStringLiteral("monospace");
    }
    return pickFamily(monoCandidates(), QFontDatabase::families(),
                      QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
}

// Always follow the desktop's configured UI font (Adwaita Sans, Cantarell, Noto Sans, Ubuntu,
// DejaVu Sans, etc.).
inline QString preferredSansFamily() {
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) == nullptr) {
        return QStringLiteral("sans-serif");
    }
    const QString systemUi = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    if (!systemUi.isEmpty()) { return systemUi; }
    return QGuiApplication::font().family();
}

} // namespace dish::ui
