// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Desktop font stack rules (D-0, D-76): mono walks the preferred Linux stack
// (Noto Sans Mono -> DejaVu Sans Mono -> ...) and UI sans follows the system's
// GeneralFont with no bundled font files.

#include "UI/FontStacks.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>
#include <QStringList>

using dish::ui::monoCandidates;
using dish::ui::pickFamily;

TEST_CASE("pickFamily returns the first CANDIDATE present, not the first available",
          "[fonts][stacks]") {
    const QStringList candidates{QStringLiteral("Noto Sans Mono"),
                                 QStringLiteral("DejaVu Sans Mono")};
    const QStringList available{QStringLiteral("DejaVu Sans Mono"),
                                QStringLiteral("Noto Sans Mono"), QStringLiteral("DejaVu Sans")};
    REQUIRE(pickFamily(candidates, available, QStringLiteral("monospace")) ==
            QStringLiteral("Noto Sans Mono"));
}

TEST_CASE("pickFamily walks down the stack when the preferred family is missing",
          "[fonts][stacks]") {
    const QStringList candidates{QStringLiteral("Noto Sans Mono"),
                                 QStringLiteral("DejaVu Sans Mono"),
                                 QStringLiteral("JetBrains Mono")};
    REQUIRE(pickFamily(candidates,
                       {QStringLiteral("DejaVu Sans Mono"), QStringLiteral("JetBrains Mono")},
                       QStringLiteral("monospace")) == QStringLiteral("DejaVu Sans Mono"));
    REQUIRE(pickFamily(candidates, {QStringLiteral("JetBrains Mono")},
                       QStringLiteral("monospace")) == QStringLiteral("JetBrains Mono"));
}

TEST_CASE("pickFamily falls back only when no candidate is installed", "[fonts][stacks]") {
    const QStringList candidates{QStringLiteral("Noto Sans Mono"),
                                 QStringLiteral("DejaVu Sans Mono")};
    REQUIRE(pickFamily(candidates, {QStringLiteral("DejaVu Sans"), QStringLiteral("monospace")},
                       QStringLiteral("monospace")) == QStringLiteral("monospace"));
    REQUIRE(pickFamily(candidates, {}, QStringLiteral("monospace")) == QStringLiteral("monospace"));
    REQUIRE(pickFamily({}, {QStringLiteral("Noto Sans Mono")}, QStringLiteral("monospace")) ==
            QStringLiteral("monospace"));
}

TEST_CASE("pickFamily matches case-insensitively and keeps the database spelling",
          "[fonts][stacks]") {
    REQUIRE(pickFamily({QStringLiteral("Noto Sans Mono")}, {QStringLiteral("noto sans mono")},
                       QStringLiteral("monospace")) == QStringLiteral("noto sans mono"));
}

TEST_CASE("the mono stack leads with Linux desktop mono faces and never bundles Inter",
          "[fonts][stacks]") {
    const QStringList candidates = monoCandidates();
    REQUIRE(candidates.size() >= 2);
    REQUIRE(candidates.at(0) == QStringLiteral("Noto Sans Mono"));
    REQUIRE(candidates.at(1) == QStringLiteral("DejaVu Sans Mono"));

    const QStringList available{QStringLiteral("monospace"), QStringLiteral("DejaVu Sans Mono"),
                                QStringLiteral("DejaVu Serif")};
    const QString picked = pickFamily(candidates, available, QStringLiteral("monospace"));
    REQUIRE(picked != QStringLiteral("monospace"));
    REQUIRE(picked == QStringLiteral("DejaVu Sans Mono"));
}
