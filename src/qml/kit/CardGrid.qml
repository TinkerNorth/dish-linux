// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Single-Tab-stop roving card Flow: Tab enters the grid on one active card,
// Left/Right/Up/Down/Home/End move focus across visible cards and scroll the
// enclosing Page Flickable so the focused card stays in view.

import QtQuick
import Dish.Chrome

Flow {
    id: grid

    readonly property bool isCardGrid: true
    property int activeIndex: 0

    spacing: Tokens.cardGap

    function findRovingTarget(item, depth) {
        if (!item || !item.visible || depth > 4)
            return null;
        const kRoving = "rovingCard";
        if (item[kRoving] === true)
            return item;
        const kids = item.children;
        if (!kids)
            return null;
        for (let i = 0; i < kids.length; ++i) {
            const found = grid.findRovingTarget(kids[i], depth + 1);
            if (found)
                return found;
        }
        return null;
    }

    function visibleCards() {
        const result = [];
        const kids = grid.children;
        const kCardEnabled = "cardEnabled";
        for (let i = 0; i < kids.length; ++i) {
            const child = kids[i];
            if (!child || !child.visible || child.width <= 0 || child.height <= 0)
                continue;
            const target = grid.findRovingTarget(child, 0);
            if (target && target.enabled && target[kCardEnabled] !== false)
                result.push({ cell: child, target: target });
        }
        return result;
    }

    function syncRovingFocus(preserveFocus) {
        const cards = grid.visibleCards();
        if (cards.length === 0)
            return;
        const focused = preserveFocus ? cards.findIndex(card => card.target.activeFocus) : -1;
        const clamped = focused >= 0 ? focused : Math.max(0, Math.min(grid.activeIndex, cards.length - 1));
        if (clamped !== grid.activeIndex)
            grid.activeIndex = clamped;
        const kPolicy = "cardFocusPolicy";
        for (let i = 0; i < cards.length; ++i)
            cards[i].target[kPolicy] = (i === clamped) ? Qt.StrongFocus : Qt.ClickFocus;
    }

    function ensureVisible(item) {
        if (!item)
            return;
        const kContentY = "contentY";
        const kContentHeight = "contentHeight";
        const kContentItem = "contentItem";
        const kInteractive = "interactive";
        let cur = item.parent;
        while (cur) {
            if (cur[kContentY] !== undefined && cur[kContentHeight] !== undefined
                    && cur[kContentItem] !== undefined && cur[kInteractive] === true
                    && cur.height > 0) {
                const pos = item.mapToItem(cur[kContentItem], 0, 0);
                const top = pos.y;
                const bottom = pos.y + item.height;
                const maxY = Math.max(0, cur[kContentHeight] - cur.height);
                if (top < cur[kContentY])
                    cur[kContentY] = Math.max(0, top - Tokens.s4);
                else if (bottom > cur[kContentY] + cur.height)
                    cur[kContentY] = Math.min(maxY, bottom - cur.height + Tokens.s4);
                return;
            }
            cur = cur.parent;
        }
    }

    function noteCardFocused(cardScope) {
        const cards = grid.visibleCards();
        for (let i = 0; i < cards.length; ++i) {
            if (cards[i].target === cardScope) {
                grid.activeIndex = i;
                grid.syncRovingFocus();
                grid.ensureVisible(cards[i].cell);
                return;
            }
        }
    }

    function focusCardAt(cards, index) {
        if (index < 0 || index >= cards.length)
            return;
        grid.activeIndex = index;
        grid.syncRovingFocus();
        const entry = cards[index];
        if (typeof entry.target.focusCardSurface === "function")
            entry.target.focusCardSurface(Qt.TabFocusReason);
        else
            entry.target.forceActiveFocus(Qt.TabFocusReason);
        grid.ensureVisible(entry.cell);
    }

    function findVerticalNeighbor(cards, curIdx, direction) {
        const curCell = cards[curIdx].cell;
        const curX = curCell.x;
        const curY = curCell.y;
        let bestRowY = direction > 0 ? 1e9 : -1e9;
        for (let i = 0; i < cards.length; ++i) {
            const y = cards[i].cell.y;
            if (direction > 0 && y > curY + 4 && y < bestRowY)
                bestRowY = y;
            else if (direction < 0 && y < curY - 4 && y > bestRowY)
                bestRowY = y;
        }
        if (bestRowY > 1e8 || bestRowY < -1e8)
            return -1;
        let bestIdx = -1;
        let bestDx = 1e9;
        for (let i = 0; i < cards.length; ++i) {
            if (Math.abs(cards[i].cell.y - bestRowY) <= 4) {
                const dx = Math.abs(cards[i].cell.x - curX);
                if (dx < bestDx) {
                    bestDx = dx;
                    bestIdx = i;
                }
            }
        }
        return bestIdx;
    }

    onChildrenChanged: Qt.callLater(grid.syncRovingFocus, true)
    onVisibleChildrenChanged: Qt.callLater(grid.syncRovingFocus, true)
    Component.onCompleted: Qt.callLater(function () { grid.syncRovingFocus(); })

    Keys.onPressed: function (event) {
        const cards = grid.visibleCards();
        if (cards.length <= 1)
            return;
        let curIdx = -1;
        for (let i = 0; i < cards.length; ++i) {
            if (cards[i].target.surfaceFocused === true) {
                curIdx = i;
                break;
            }
        }
        if (curIdx < 0)
            return;

        let nextIdx = -1;
        if (event.key === Qt.Key_Right)
            nextIdx = Math.min(cards.length - 1, curIdx + 1);
        else if (event.key === Qt.Key_Left)
            nextIdx = Math.max(0, curIdx - 1);
        else if (event.key === Qt.Key_Home)
            nextIdx = 0;
        else if (event.key === Qt.Key_End)
            nextIdx = cards.length - 1;
        else if (event.key === Qt.Key_Down)
            nextIdx = grid.findVerticalNeighbor(cards, curIdx, 1);
        else if (event.key === Qt.Key_Up)
            nextIdx = grid.findVerticalNeighbor(cards, curIdx, -1);

        if (nextIdx >= 0 && nextIdx !== curIdx) {
            event.accepted = true;
            grid.focusCardAt(cards, nextIdx);
        }
    }
}
