#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Fails a build whose translation catalogues no longer match the source. A stale
# .ts is not a compile error, so without this check a build stays green while
# every new string ships in English to non-English users.
#
# Re-runs lupdate with the same flags CMake uses, then asks git whether anything
# changed. A dirty tree means a string was added, edited or deleted without
# refreshing the catalogues, and the fix is the line the failure prints.
#
# NOTE: this REWRITES translations/*.ts in your working tree. It refuses to run
# if they are already dirty, so nothing of yours is lost, but expect modified
# files afterwards.
#
# Coverage is ENFORCED, not reported. An untranslated string does not fail a
# build, it just silently ships in English to someone who does not read it, and
# nothing else in the suite can see that. Every catalogue must be complete.
#
# The source catalogue (dish_en.ts) is seeded from its own source strings first
# — see scripts/seed-source-language.py for why that is not busywork — so the
# count means the same thing in all six and the gate is one rule, not five
# languages plus an exception.

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

lupdate="${LUPDATE:-}"
if [[ -z "$lupdate" ]]; then
    for candidate in lupdate-qt6 lupdate6 lupdate; do
        if command -v "$candidate" >/dev/null 2>&1; then
            lupdate="$candidate"
            break
        fi
    done
fi
if [[ -z "$lupdate" ]]; then
    echo "lupdate not found. Install qt6-l10n-tools, or set LUPDATE." >&2
    exit 1
fi

# Before 6.9, lupdate resolves a class whose definition and member bodies live
# in different files to a bare class name, dropping the namespace. It would
# rewrite the dish::net::WifiConnectionManager context to WifiConnectionManager
# — not what moc hands tr() at run time, so the entry could never be looked up.
# Since this script rewrites the catalogues in place, refuse rather than let a
# distro lupdate quietly do that. CI pins the version in
# .github/actions/setup-qt.
lupdate_version="$("$lupdate" -version 2>/dev/null || true)"
if [[ ! "$lupdate_version" =~ ([0-9]+)\.([0-9]+) ]]; then
    echo "could not read a version out of '$lupdate -version'." >&2
    exit 1
fi
lupdate_major="${BASH_REMATCH[1]}"
lupdate_minor="${BASH_REMATCH[2]}"
if (( lupdate_major < 6 || (lupdate_major == 6 && lupdate_minor < 9) )); then
    echo "lupdate ${lupdate_major}.${lupdate_minor} is too old; this gate needs 6.9 or newer." >&2
    echo "It would drop the namespace off a context and rewrite catalogues that" >&2
    echo "no longer match what tr() looks up. Point LUPDATE at a newer Qt." >&2
    exit 1
fi

if ! git diff --quiet -- translations/; then
    echo "translations/ is already dirty; commit or stash first." >&2
    exit 1
fi

# Keep identical to the CMake invocation. On drift the gate fails on formatting
# rather than content, and people learn to ignore it.
"$lupdate" -locations none -no-obsolete \
    -recursive src \
    -ts translations/dish_en.ts translations/dish_bs.ts translations/dish_de.ts \
       translations/dish_es.ts translations/dish_fr.ts translations/dish_pt_BR.ts

# The source catalogue answers for itself; every other language needs words.
if ! command -v python3 >/dev/null 2>&1; then
    echo "python3 not found; scripts/seed-source-language.py needs it." >&2
    exit 1
fi
python3 scripts/seed-source-language.py translations/dish_en.ts

if ! git diff --quiet -- translations/; then
    echo
    echo "Translation catalogues are out of date. Run:"
    echo "    scripts/check-translations.sh && git add translations/"
    echo
    git --no-pager diff --stat -- translations/
    exit 1
fi

echo
python3 -I - translations/dish_*.ts <<'PY'
import os
import sys
import xml.etree.ElementTree as ET

incomplete = False
missing_sources = set()
for ts_path in sys.argv[1:]:
    root = ET.parse(ts_path).getroot()
    messages = root.findall(".//message")
    unfinished = 0
    for msg in messages:
        tr = msg.find("translation")
        if tr is not None and tr.get("type") == "unfinished":
            unfinished += 1
            src = msg.find("source")
            if src is not None and src.text:
                missing_sources.add(src.text)
    total = len(messages)
    print(f"{os.path.basename(ts_path):<28} {total - unfinished}/{total} translated")
    if unfinished > 0:
        incomplete = True

if incomplete:
    print()
    print("Untranslated strings remain. Every catalogue must be complete before")
    print("merge: a missing translation is not a blank, it is English shown to")
    print("someone who does not read English.")
    print()
    print("Sources still needing words (the union across catalogues):")
    ordered = sorted(missing_sources)
    for src in ordered[:30]:
        print(f"  {src}")
    if len(ordered) > 30:
        print(f"  … and {len(ordered) - 30} more")
    sys.exit(1)
PY

echo
echo "Translation catalogues are in sync, and every catalogue is complete."
