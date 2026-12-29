#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Runs the DishLiveSatelliteE2ETests suite against a local or LAN Satellite host.
# Usage:
#   DISH_E2E_HOST=192.168.1.50 [DISH_E2E_PORT=9443] \
#   [DISH_E2E_DEVICE=... DISH_E2E_HMAC=...] \
#   ./scripts/e2e_local.sh [build-dir]

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-${repo_root}/build}"
if [[ $# -gt 0 ]]; then
    shift
fi

if [[ ! -x "${build_dir}/tests/DishLiveSatelliteE2ETests" ]]; then
    cmake --build "${build_dir}" --target DishLiveSatelliteE2ETests
fi

exec "${build_dir}/tests/DishLiveSatelliteE2ETests" --reporter console "$@"
