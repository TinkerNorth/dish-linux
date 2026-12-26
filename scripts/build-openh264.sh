#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Builds pinned Cisco OpenH264 (DISH_OPENH264_VERSION in scripts/tools.sh,
# BSD-2-Clause) as a shared library into a prefix for the AppImage build host:
#
#   scripts/build-openh264.sh <prefix> [<work dir>]
#
# Ubuntu 22.04's distribution libavcodec58 links GPL codecs (libx264, libx265,
# libxvidcore) and upstream FFmpeg carries blanket NVD CPE advisories. Building
# OpenH264 from its pinned source tarball gives the AppImage a zero-GPL,
# zero-FFmpeg software H.264 decoder alongside runtime-loaded host GStreamer
# hardware decoders.
set -euo pipefail
repo_root="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=scripts/tools.sh
source "${repo_root}/scripts/tools.sh"

prefix="${1:?usage: $0 <prefix> [<work dir>]}"
work="${2:-$(mktemp -d)}"
mkdir -p "${work}"

fetch_pinned \
    "https://github.com/cisco/openh264/archive/refs/tags/v${DISH_OPENH264_VERSION}.tar.gz" \
    "${work}/openh264.tar.gz" "${DISH_OPENH264_SHA256}"
tar xzf "${work}/openh264.tar.gz" -C "${work}"

src_dir="${work}/openh264-${DISH_OPENH264_VERSION}"
LDFLAGS="-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack" \
    make -C "${src_dir}" \
    -j"$(nproc)" \
    PREFIX="${prefix}" \
    LIBDIR_NAME=lib \
    SHAREDLIB_DIR="${prefix}/lib" \
    BUILDTYPE=Release \
    install-shared
