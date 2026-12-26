#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# lcov over the Debug suite: build-cov/, cov.info, and the summary on stdout.
# linux-ci.yml's coverage job and scripts/ci-local.sh --with-coverage both run
# this.
#
# -fprofile-update=atomic: gcov's counters are non-atomic by default, so the
# threaded tests race them and geninfo aborts on a negative count. Timing
# dependent, so it passes until it doesn't.
set -euo pipefail
cd "$(dirname "$0")/.."

# CMAKE_DISABLE_FIND_PACKAGE_Catch2: this lane builds the suite against the
# FetchContent Catch2 tests/CMakeLists.txt pins, the copy a contributor without
# the distribution package gets, so the fallback is not an untested path.
cmake -S . -B build-cov -G Ninja \
    -DCMAKE_BUILD_TYPE=Debug \
    -DDISH_BUILD_TESTS=ON \
    -DDISH_TEST_SHARDS=12 \
    -DCMAKE_DISABLE_FIND_PACKAGE_Catch2=ON \
    -DCMAKE_CXX_FLAGS="--coverage -fprofile-abs-path -fprofile-update=atomic" \
    -DCMAKE_EXE_LINKER_FLAGS="--coverage"
# DishTests pulls in dish_core, Catch2, release_translations and
# DishTrackedMutexStatsTests; the QML app executable Dish is not run by ctest
# and contributes zero .gcda files.
cmake --build build-cov --parallel --target DishTests
(cd build-cov && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --parallel)
lcov_parallel=()
if lcov --help 2>&1 | grep -q -- '--parallel'; then
    lcov_parallel=(--parallel "$(nproc)")
fi
lcov --capture --directory build-cov --output-file cov.info \
    "${lcov_parallel[@]+"${lcov_parallel[@]}"}" \
    --ignore-errors mismatch,gcov,source
lcov --remove cov.info '/usr/*' '*/build-cov/*' '*/tests/*' \
    --output-file cov.info --ignore-errors unused
lcov --summary cov.info 2>&1
