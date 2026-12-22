// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <utility>

namespace dish::qml {

struct ConnectionCard {
    QVariantMap data;
    bool live;
    bool ready;
    int active;
    int elsewhere;
    int capacity;
    bool busy;
};

inline int connectionPriority(const ConnectionCard& card) {
    if (card.live) { return card.active; }
    return card.ready ? 0 : -1;
}

inline bool onlineAndFull(const ConnectionCard& card) {
    if (!card.live) { return false; }
    const bool occupied = card.capacity > 0 && card.active + card.elsewhere >= card.capacity;
    return occupied || card.busy;
}

inline QVariantList connectionCards(QList<ConnectionCard> cards, const bool availableOnly) {
    if (availableOnly) {
        cards.removeIf(onlineAndFull);
        std::stable_sort(cards.begin(), cards.end(), [](const auto& left, const auto& right) {
            return connectionPriority(left) > connectionPriority(right);
        });
    }
    QVariantList out;
    out.reserve(cards.size());
    for (const auto& card : std::as_const(cards)) { out.append(card.data); }
    return out;
}

inline QVariantMap activeDirections(const QVariantList& rows, const bool microphoneLive) {
    QStringList active;
    for (const auto& entry : rows) {
        const auto row = entry.toMap();
        if (row.value(QStringLiteral("verdict")) != QStringLiteral("available")) { continue; }
        active.append(row.value(QStringLiteral("feature")).toString());
    }
    // Every confirmed route carries the base report. The editor solver lists optional
    // features only, including destinations without a type catalogue.
    QStringList toPc{QStringLiteral("gamepad")};
    for (const auto& key : {QStringLiteral("motion"), QStringLiteral("touchpad"),
                            QStringLiteral("extendedButtons")}) {
        if (active.contains(key)) { toPc.append(key); }
    }
    if (microphoneLive && active.contains(QStringLiteral("mic"))) {
        toPc.append(QStringLiteral("mic"));
    }
    QStringList fromPc;
    for (const auto& key : {QStringLiteral("rumble"), QStringLiteral("triggerRumble"),
                            QStringLiteral("triggerEffects"), QStringLiteral("lightbar"),
                            QStringLiteral("playerLeds"), QStringLiteral("micLed"),
                            QStringLiteral("speaker"), QStringLiteral("hapticAudio")}) {
        if (active.contains(key)) { fromPc.append(key); }
    }
    return {{QStringLiteral("toPc"), toPc}, {QStringLiteral("fromPc"), fromPc}};
}

} // namespace dish::qml
