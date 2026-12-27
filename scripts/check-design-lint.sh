#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Design-system hygiene gate (D-102):
#   1. Verifies src/UI/DishTokens.h matches ../dish-design/tokens/dist/qt/DishTokens.h
#      byte-for-byte whenever the sibling dish-design repo is checked out.
#   2. Runs scripts/qml-lint-literals.sh --mode error.
#   3. Verifies zero em-dashes (U+2014), zero exclamation marks, and zero retired
#      "DualShock 4" copy inside translated UI strings (qsTr / qsTranslate /
#      QT_TR_NOOP / tr).

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

# 1. Token parity check (when sibling dish-design checkout exists)
design_tokens="$repo_root/../dish-design/tokens/dist/qt/DishTokens.h"
if [[ -f "$design_tokens" ]]; then
    if ! cmp -s "$design_tokens" "$repo_root/src/UI/DishTokens.h"; then
        echo "ERROR: src/UI/DishTokens.h differs from ../dish-design/tokens/dist/qt/DishTokens.h" >&2
        diff -u "$design_tokens" "$repo_root/src/UI/DishTokens.h" || true
        exit 1
    fi
fi

# 2. QML literal check
bash "$repo_root/scripts/qml-lint-literals.sh" --mode error

# 3. Translated UI string copy hygiene check
python3 - "$repo_root/src" <<'EOF'
import pathlib, re, sys

root = pathlib.Path(sys.argv[1])
call_re = re.compile(r'(?:qsTr|qsTranslate|QT_TR_NOOP|(?<![A-Za-z0-9_])tr)\s*\(([^)]*)\)', re.S)
str_re = re.compile(r'"((?:[^"\\]|\\.)*)"')

errors = []
for p in sorted(root.rglob('*')):
    if p.suffix not in ('.qml', '.cpp', '.h'):
        continue
    text = p.read_text(encoding='utf-8', errors='replace')
    # Strip line comments before scanning multi-line calls
    lines = text.splitlines()
    for lineno, line in enumerate(lines, 1):
        s = line.lstrip()
        if s.startswith('//') or s.startswith('*') or s.startswith('/*'):
            continue
        if not any(tok in line for tok in ('qsTr(', 'qsTranslate(', 'QT_TR_NOOP(', 'tr("', 'QCoreApplication::translate(')):
            continue
        for m in str_re.finditer(line):
            val = m.group(1)
            if '\u2014' in val:
                errors.append(f"{p.relative_to(root)}:{lineno}: em-dash in UI string: {val}")
            if '!' in val:
                errors.append(f"{p.relative_to(root)}:{lineno}: exclamation mark in UI string: {val}")
            if 'dualshock 4' in val.lower():
                errors.append(f"{p.relative_to(root)}:{lineno}: retired 'DualShock 4' glossary term: {val}")

if errors:
    for e in errors:
        print(f"ERROR {e}", file=sys.stderr)
    print(f"check-design-lint: {len(errors)} copy hygiene error(s).", file=sys.stderr)
    sys.exit(1)

print("check-design-lint: OK (tokens synced, QML literals clean, 0 copy violations).")
EOF
