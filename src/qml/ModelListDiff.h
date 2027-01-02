// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stable ID-based list model diffing (remove / move / insert / coalesce dataChanged).
// Keeps QML Repeater/ListView/GridView delegate identity and focus intact across
// non-tail removals, insertions, and reorders, while scoping dataChanged to
// changed rows and roles.

#pragma once

#include <QList>

#include <cstddef>
#include <optional>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

namespace dish::qml::detail {

inline void mergeDiffRoles(QList<int>& dest, const QList<int>& src) {
    if (src.isEmpty()) {
        dest.clear();
        return;
    }
    for (int role : src) {
        if (!dest.contains(role)) { dest.push_back(role); }
    }
}

struct RowPatch {
    int row = 0;
    QList<int> roles;
    bool allRoles = false;
};

template <typename Container> const auto& elemAt(const Container& c, int i) {
    return c[static_cast<decltype(c.size())>(i)];
}

template <typename Container> auto& elemAt(Container& c, int i) {
    return c[static_cast<decltype(c.size())>(i)];
}

template <typename Container, typename IdFn, typename DiffRolesFn, typename RemoveRangeFn,
          typename MoveOneFn, typename InsertRangeFn, typename EmitChangedFn>
bool syncListById(Container& current, const Container& next, IdFn idOf, DiffRolesFn diffRoles,
                  RemoveRangeFn removeRange, MoveOneFn moveOne, InsertRangeFn insertRange,
                  EmitChangedFn emitChanged) {
    const int oldCount = static_cast<int>(current.size());
    const int newCount = static_cast<int>(next.size());

    using Value = typename Container::value_type;
    using Id = std::decay_t<decltype(idOf(std::declval<const Value&>()))>;
    std::set<Id> nextIds;
    for (int i = 0; i < newCount; ++i) { nextIds.insert(idOf(elemAt(next, i))); }

    // Phase 1: remove departed items (descending contiguous runs).
    for (int i = static_cast<int>(current.size()) - 1; i >= 0;) {
        if (nextIds.count(idOf(elemAt(current, i))) != 0) {
            --i;
            continue;
        }
        const int last = i;
        while (i > 0 && nextIds.count(idOf(elemAt(current, i - 1))) == 0) { --i; }
        removeRange(i, last);
        --i;
    }

    // Build target relative order of survivors still in `current`.
    std::set<Id> survivingIds;
    for (int i = 0; i < static_cast<int>(current.size()); ++i) {
        survivingIds.insert(idOf(elemAt(current, i)));
    }
    std::vector<Id> targetOrder;
    targetOrder.reserve(survivingIds.size());
    for (int i = 0; i < newCount; ++i) {
        const auto id = idOf(elemAt(next, i));
        if (survivingIds.count(id) != 0) { targetOrder.push_back(id); }
    }

    // Phase 2: reorder survivors to match `next` relative order.
    for (int targetIdx = 0; targetIdx < static_cast<int>(targetOrder.size()); ++targetIdx) {
        int curPos = targetIdx;
        while (curPos < static_cast<int>(current.size()) &&
               idOf(elemAt(current, curPos)) != targetOrder[static_cast<std::size_t>(targetIdx)]) {
            ++curPos;
        }
        if (curPos < static_cast<int>(current.size()) && curPos != targetIdx) {
            moveOne(curPos, targetIdx);
        }
    }

    // Phase 3: insert new items in contiguous runs and diff surviving items.
    std::vector<RowPatch> patches;
    int curIdx = 0;
    for (int newIdx = 0; newIdx < newCount;) {
        if (curIdx < static_cast<int>(current.size()) &&
            idOf(elemAt(current, curIdx)) == idOf(elemAt(next, newIdx))) {
            const std::optional<QList<int>> diff =
                diffRoles(elemAt(current, curIdx), elemAt(next, newIdx));
            if (diff.has_value()) {
                patches.push_back({newIdx, *diff, diff->isEmpty()});
                elemAt(current, curIdx) = elemAt(next, newIdx);
            }
            ++curIdx;
            ++newIdx;
            continue;
        }
        const int runStart = newIdx;
        while (newIdx < newCount &&
               !(curIdx < static_cast<int>(current.size()) &&
                 idOf(elemAt(current, curIdx)) == idOf(elemAt(next, newIdx)))) {
            ++newIdx;
        }
        const int runEnd = newIdx - 1;
        insertRange(runStart, runEnd);
        curIdx += (runEnd - runStart + 1);
    }

    // Phase 4: emit coalesced dataChanged only for modified surviving rows.
    for (std::size_t p = 0; p < patches.size();) {
        const int start = patches[p].row;
        int end = start;
        bool allRoles = patches[p].allRoles;
        QList<int> merged = patches[p].roles;
        ++p;
        while (p < patches.size() && patches[p].row == end + 1) {
            end = patches[p].row;
            if (patches[p].allRoles) {
                allRoles = true;
                merged.clear();
            } else if (!allRoles) {
                mergeDiffRoles(merged, patches[p].roles);
            }
            ++p;
        }
        emitChanged(start, end, allRoles ? QList<int>{} : merged);
    }

    return oldCount != newCount;
}

} // namespace dish::qml::detail
