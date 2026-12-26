#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Builds the sideload Flatpak from packaging/flatpak/com.tinkernorth.Dish.yml
# and exports it as a single-file bundle:
#
#   scripts/build-flatpak.sh               dist/Dish-<CMake version>-x86_64.flatpak
#   scripts/build-flatpak.sh <version>     dist/Dish-<version>-x86_64.flatpak
#
# Needs flatpak and flatpak-builder (and elfutils, whose eu-strip finishes each
# module). The KDE runtime and Sdk branch comes from scripts/tools.sh and is
# installed per user from Flathub if missing. flatpak-ci.yml and release.yml's
# flatpak job both run this, so a pull request builds the bundle a tag ships.
set -euo pipefail
cd "$(dirname "$0")/.."
# shellcheck source=scripts/tools.sh
source scripts/tools.sh

version="${1:-}"
if [ -z "${version}" ]; then
    version="$(awk '/^project\(Dish/ { inproj = 1 }
                    inproj && /^[[:space:]]*VERSION[[:space:]]/ { print $2; exit }' CMakeLists.txt)"
fi
arch="$(uname -m)"

flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
# --no-related skips optional GL, codec and locale extensions not needed to
# build the bundle or inspect the runtime's Qt libraries.
flatpak install --user -y --noninteractive --no-related flathub \
    "org.kde.Platform//${DISH_KDE_RUNTIME}" "org.kde.Sdk//${DISH_KDE_RUNTIME}"

# Configure ccache inside .flatpak-builder/ccache (bind-mounted at /run/ccache
# by flatpak-builder --ccache) so cached objects stay compact and path-neutral.
mkdir -p .flatpak-builder/ccache
cat > .flatpak-builder/ccache/ccache.conf <<'CONF'
max_size = 350M
compression = true
compression_level = 6
hash_dir = false
sloppiness = locale,time_macros
CONF

# --disable-rofiles-fuse: a CI runner or container has no FUSE.
# --ccache: reuse compiled objects across runs via .flatpak-builder/ccache.
flatpak-builder --user --force-clean --disable-rofiles-fuse --ccache \
    --repo=build-flatpak/repo build-flatpak/build \
    packaging/flatpak/com.tinkernorth.Dish.yml

mkdir -p dist
flatpak build-bundle build-flatpak/repo "dist/Dish-${version}-${arch}.flatpak" com.tinkernorth.Dish
ls -l "dist/Dish-${version}-${arch}.flatpak"
