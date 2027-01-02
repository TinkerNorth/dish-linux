#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Fails when a test run left anything in the runner's own HOME or XDG folders.
#
# CI only: a fresh runner holds nothing of Dish's, so whatever appears in these
# locations after ctest was written by a test that escaped HermeticProcess.cpp.
set -euo pipefail

shopt -s nullglob
left=()
for base in \
    "${XDG_CONFIG_HOME:-$HOME/.config}" \
    "${XDG_DATA_HOME:-$HOME/.local/share}" \
    "${XDG_STATE_HOME:-$HOME/.local/state}" \
    "${XDG_CACHE_HOME:-$HOME/.cache}"
do
    for pattern in "$base"/com.tinkernorth.Dish* "$base"/Dish* "$base"/TinkerNorth* "$base"/qttest; do
        if [[ -e "$pattern" ]]; then
            left+=("$pattern")
        fi
    done
done

if (( ${#left[@]} > 0 )); then
    echo "The tests wrote outside their own process: ${left[*]}" >&2
    exit 1
fi
echo "The tests left nothing in this account's HOME or XDG folders."
