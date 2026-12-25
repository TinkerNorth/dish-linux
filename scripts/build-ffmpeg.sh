#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Builds a minimal, strictly-LGPL, decode-only FFmpeg (DISH_FFMPEG_VERSION in
# scripts/tools.sh) from its official release tarball into a prefix for the
# AppImage build host:
#
#   scripts/build-ffmpeg.sh <prefix> [<work dir>]
#
# Ubuntu 22.04's distribution libavcodec58 links GPL codecs (libx264, libx265,
# libxvidcore) and carries unpatched advisories. Building from source with
# --disable-gpl --disable-nonfree --disable-autodetect --disable-everything
# produces shared libavcodec + libavutil carrying ONLY LGPL H.264/HEVC decoders
# plus VA-API and V4L2-M2M hardware acceleration and zero GPL libraries.
set -euo pipefail
repo_root="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=scripts/tools.sh
source "${repo_root}/scripts/tools.sh"

prefix="${1:?usage: $0 <prefix> [<work dir>]}"
work="${2:-$(mktemp -d)}"
mkdir -p "${work}"

fetch_pinned \
    "https://ffmpeg.org/releases/ffmpeg-${DISH_FFMPEG_VERSION}.tar.xz" \
    "${work}/ffmpeg.tar.xz" "${DISH_FFMPEG_SHA256}"
tar xf "${work}/ffmpeg.tar.xz" -C "${work}"

build_dir="${work}/ffmpeg-build"
mkdir -p "${build_dir}"
(
    cd "${build_dir}"
    "${work}/ffmpeg-${DISH_FFMPEG_VERSION}/configure" \
        --prefix="${prefix}" \
        --disable-gpl \
        --disable-nonfree \
        --disable-version3 \
        --disable-static \
        --enable-shared \
        --disable-programs \
        --disable-doc \
        --disable-network \
        --disable-autodetect \
        --disable-everything \
        --disable-avdevice \
        --disable-avformat \
        --disable-avfilter \
        --disable-swscale \
        --disable-swresample \
        --enable-pthreads \
        --enable-avcodec \
        --enable-avutil \
        --enable-decoder=h264,hevc,h264_v4l2m2m,hevc_v4l2m2m \
        --enable-parser=h264,hevc \
        --enable-hwaccel=h264_vaapi,hevc_vaapi \
        --enable-vaapi \
        --enable-v4l2-m2m \
        --enable-libdrm
    make -j"$(nproc)"
    make install
)
