#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Fails a package lane whose binary is not the one a release ships:
#
#   scripts/check-sentry-linked.sh <build tree> [<components.spdx.json>]
#
# release.yml builds the .deb, the .rpm and the AppImage with the SENTRY_DSN
# secret, and a DSN compiles the Sentry SDK in (and, in the AppImage, the
# libcurl it sends with). A pull-request lane built without one tests a
# different binary, so its install, launch and SBOM checks say nothing about
# the release. linux-ci.yml's package lanes and appimage-ci.yml build with a
# DSN that resolves nowhere and run this after the build: the build tree's
# dish (the unstripped binary scripts/sentry-cli.sh uploads symbols for) must
# link sentry_init, and the AppImage's components SBOM, when given, must name
# sentry-native and libcurl as carried by the AppImage.
set -euo pipefail
cd "$(dirname "$0")/.."

tree="${1:?usage: $0 <build tree> [<components.spdx.json>]}"
sbom="${2:-}"

fail() {
    echo "::error::$1" >&2
    exit 1
}

bin="$(find "${tree}" -maxdepth 2 -type f -name dish -perm -u+x -print -quit)"
[ -n "${bin}" ] || fail "no dish binary under ${tree}"
nm "${bin}" | grep -q ' sentry_init$' \
    || fail "${bin} does not link the Sentry SDK; a release build does (set DISH_SENTRY_DSN for this lane)"
echo "${bin} links the Sentry SDK"

if [ -n "${sbom}" ]; then
    python3 - "${sbom}" <<'PY'
import json, sys

sbom = sys.argv[1]
packages = json.load(open(sbom, encoding="utf-8"))["packages"]
missing = [name for name in ("sentry-native", "libcurl")
           if not any(p["name"] == name and "the AppImage" in p.get("comment", "") for p in packages)]
if missing:
    for name in missing:
        print(f"::error::{sbom} does not name {name} as carried by the AppImage")
    sys.exit(1)
print(f"{sbom} names sentry-native and libcurl in the AppImage")
PY
fi
