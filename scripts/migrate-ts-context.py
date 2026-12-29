#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Deterministic 6-locale Qt .ts context migration and conservation verifier (ERR-R4-W06).

Moves/copies <message> subtrees across ALL 6 catalogues (en, bs, de, es, fr, pt_BR)
preserving <source>, <comment>, numerus="yes", English 2-form plurals, and Bosnian
3-form plurals, then runs lupdate (>= 6.9) + seed-source-language.py and asserts:
  1. 0 type="unfinished" entries across all 6 catalogues
  2. 0 blank <numerusform> entries across all 6 catalogues
  3. 100% conservation of pre-migration translations (minus explicit manifest deletions)

Manifest JSON schema:
  {
    "moves": [
      {
        "from_context": "dish::composer::BackgroundCoordinator",
        "to_context": "dish::ui::DesktopShellCopy",
        "sources": ["..."],     // optional; omit or set "all": true to copy all messages
        "all": true             // optional
      }
    ],
    "deletions": [              // optional explicitly deleted (context, source) pairs
      {"context": "...", "source": "..."}
    ]
  }
"""
from __future__ import annotations

import argparse
import copy
import json
import os
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCALES = ("en", "bs", "de", "es", "fr", "pt_BR")
TS_FILES = [ROOT / "translations" / f"dish_{loc}.ts" for loc in LOCALES]


def find_lupdate() -> str:
    env_val = os.environ.get("LUPDATE", "").strip()
    if env_val:
        return env_val
    for candidate in ("lupdate-qt6", "lupdate6", "lupdate"):
        found = shutil.which(candidate)
        if found:
            return found
    for win_path in (
        r"C:\msys64\ucrt64\bin\lupdate.exe",
        r"C:\msys64\mingw64\bin\lupdate.exe",
    ):
        if Path(win_path).is_file():
            return win_path
    raise SystemExit("lupdate not found. Set LUPDATE or install qt6-l10n-tools (>= 6.9).")


def verify_lupdate_version(lupdate: str) -> None:
    proc = subprocess.run([lupdate, "-version"], capture_output=True, text=True, check=False)
    out = (proc.stdout or "") + (proc.stderr or "")
    m = re.search(r"(\d+)\.(\d+)", out)
    if not m:
        raise SystemExit(f"Could not parse lupdate version from: {out!r}")
    major, minor = int(m.group(1)), int(m.group(2))
    if major < 6 or (major == 6 and minor < 9):
        raise SystemExit(f"lupdate {major}.{minor} is < 6.9; refusing to run.")


def translation_tuple(msg: ET.Element) -> tuple[str, ...]:
    tr = msg.find("translation")
    if tr is None:
        return ()
    if msg.get("numerus") == "yes":
        return tuple((nf.text or "") for nf in tr.findall("numerusform"))
    return (tr.text or "",)


def collect_catalogue_snapshot(ts_path: Path) -> Counter[tuple[str, str, tuple[str, ...]]]:
    """Snapshot multiset of (source, comment, translation_tuple) for every translated message."""
    tree = ET.parse(ts_path)
    root = tree.getroot()
    snap: Counter[tuple[str, str, tuple[str, ...]]] = Counter()
    for ctx in root.findall("context"):
        for msg in ctx.findall("message"):
            src = msg.findtext("source") or ""
            comment = msg.findtext("comment") or ""
            tr = msg.find("translation")
            if tr is None or tr.get("type") in ("obsolete", "vanished", "unfinished"):
                continue
            vals = translation_tuple(msg)
            if vals and all(v != "" for v in vals):
                snap[(src, comment, vals)] += 1
    return snap


def apply_moves_to_ts(ts_path: Path, moves: list[dict]) -> int:
    tree = ET.parse(ts_path)
    root = tree.getroot()
    contexts_by_name: dict[str, ET.Element] = {}
    for ctx in root.findall("context"):
        name = ctx.findtext("name") or ""
        contexts_by_name[name] = ctx

    copied = 0
    for move in moves:
        src_ctx_name = move["from_context"]
        dst_ctx_name = move["to_context"]
        src_ctx = contexts_by_name.get(src_ctx_name)
        if src_ctx is None:
            continue
        dst_ctx = contexts_by_name.get(dst_ctx_name)
        if dst_ctx is None:
            dst_ctx = ET.SubElement(root, "context")
            name_el = ET.SubElement(dst_ctx, "name")
            name_el.text = dst_ctx_name
            contexts_by_name[dst_ctx_name] = dst_ctx

        existing_keys: set[tuple[str, str]] = {
            (m.findtext("source") or "", m.findtext("comment") or "")
            for m in dst_ctx.findall("message")
        }
        wanted = None if move.get("all") or "sources" not in move else set(move["sources"])

        for msg in list(src_ctx.findall("message")):
            src_text = msg.findtext("source") or ""
            comment_text = msg.findtext("comment") or ""
            if wanted is not None and src_text not in wanted:
                continue
            if (src_text, comment_text) in existing_keys:
                continue
            dst_ctx.append(copy.deepcopy(msg))
            existing_keys.add((src_text, comment_text))
            copied += 1

    # Temporary XML write; lupdate below re-canonicalizes DOCTYPE, entity escaping & whitespace.
    tree.write(ts_path, encoding="utf-8", xml_declaration=True)
    return copied


def verify_completeness(ts_path: Path) -> list[str]:
    errors: list[str] = []
    tree = ET.parse(ts_path)
    root = tree.getroot()
    for ctx in root.findall("context"):
        cname = ctx.findtext("name") or ""
        for msg in ctx.findall("message"):
            src = msg.findtext("source") or ""
            tr = msg.find("translation")
            if tr is None:
                errors.append(f"{ts_path.name}: missing <translation> in {cname}: {src!r}")
                continue
            if tr.get("type") == "unfinished":
                errors.append(f"{ts_path.name}: unfinished translation in {cname}: {src!r}")
            if msg.get("numerus") == "yes":
                forms = tr.findall("numerusform")
                if not forms or any(not (nf.text or "").strip() for nf in forms):
                    errors.append(f"{ts_path.name}: blank <numerusform> in {cname}: {src!r}")
    return errors


def verify_conservation(
    ts_path: Path,
    before: Counter[tuple[str, str, tuple[str, ...]]],
    after: Counter[tuple[str, str, tuple[str, ...]]],
    deleted_sources: set[str],
) -> list[str]:
    errors: list[str] = []
    for key, count in before.items():
        src, comment, vals = key
        if src in deleted_sources:
            continue
        if after[key] < count:
            errors.append(
                f"{ts_path.name}: lost translation for {src!r} (comment={comment!r}, "
                f"before={count}, after={after[key]}, vals={vals!r})"
            )
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", nargs="?", help="JSON move manifest path")
    parser.add_argument(
        "--check-only",
        action="store_true",
        help="Only verify all 6 catalogues for 0 unfinished & 0 blank numerusforms",
    )
    args = parser.parse_args()

    if args.check_only:
        all_errs: list[str] = []
        for ts in TS_FILES:
            all_errs.extend(verify_completeness(ts))
        if all_errs:
            for e in all_errs:
                print(e, file=sys.stderr)
            return 1
        print("migrate-ts-context: all 6 catalogues complete (0 unfinished, 0 blank numerusforms).")
        return 0

    if not args.manifest:
        parser.error("manifest path required unless --check-only is passed")

    manifest = json.loads(Path(args.manifest).read_text("utf-8-sig"))
    moves: list[dict] = manifest.get("moves", [])
    deleted_sources: set[str] = {d["source"] for d in manifest.get("deletions", [])}

    lupdate = find_lupdate()
    verify_lupdate_version(lupdate)

    before_snaps = {ts: collect_catalogue_snapshot(ts) for ts in TS_FILES}

    total_copied = 0
    for ts in TS_FILES:
        total_copied += apply_moves_to_ts(ts, moves)

    cmd = [
        lupdate,
        "-locations",
        "none",
        "-no-obsolete",
        "-recursive",
        "src",
        "-ts",
        *[str(ts) for ts in TS_FILES],
    ]
    res = subprocess.run(cmd, cwd=ROOT, check=False)
    if res.returncode != 0:
        raise SystemExit(f"lupdate failed with exit code {res.returncode}")

    seed_script = ROOT / "scripts" / "seed-source-language.py"
    res2 = subprocess.run(
        [sys.executable, str(seed_script), str(ROOT / "translations" / "dish_en.ts")],
        cwd=ROOT,
        check=False,
    )
    if res2.returncode != 0:
        raise SystemExit(f"seed-source-language.py failed with exit code {res2.returncode}")

    errors: list[str] = []
    for ts in TS_FILES:
        errors.extend(verify_completeness(ts))
        after_snap = collect_catalogue_snapshot(ts)
        errors.extend(verify_conservation(ts, before_snaps[ts], after_snap, deleted_sources))

    if errors:
        for e in errors[:50]:
            print(e, file=sys.stderr)
        print(f"\nmigrate-ts-context: FAILED ({len(errors)} error(s)).", file=sys.stderr)
        return 1

    print(
        f"migrate-ts-context: OK ({total_copied} messages copied across 6 locales; "
        "0 unfinished, 0 blank numerusforms, 100% conservation verified)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
