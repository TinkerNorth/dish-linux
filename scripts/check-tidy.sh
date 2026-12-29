#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# clang-tidy over src/ outside src/UI/ and src/qml/, every finding an error:
# the sweep linux-ci.yml and scripts/ci-local.sh both run.
#
#   scripts/check-tidy.sh           (after `cmake --build --preset debug`)
#
# Reads the debug tree rather than configuring a second one: CMakeLists exports
# the compile database globally, so build/ already has entries for every src/
# file, and its mocs are generated. --warnings-as-errors keeps the gate here
# without forking the fleet-canonical .clang-tidy (WarningsAsErrors: '').
# src/UI/ and src/qml/ are outside it because moc and qmltyperegistrar output
# compiled into them is generated code no source change can fix (see
# CONTRIBUTING.md, clang-tidy).
#
# .clang-tidy sets HeaderFilterRegex over src/**/*.h, so every header transitively
# included by an analysed .cpp is checked as part of that translation unit. Using
# Ninja's recorded depfiles avoids re-parsing those headers standalone hundreds of
# times while still passing every header not included by any analysed .cpp directly
# to clang-tidy. When DISH_TIDY_CACHE_DIR is set, each .cpp translation unit is
# content-hashed from its preprocessed output, compile flags, .clang-tidy and
# clang-tidy version so unchanged translation units are not re-analysed.
set -euo pipefail
cd "$(dirname "$0")/.."
# shellcheck source=scripts/tools.sh
source scripts/tools.sh

# The pinned clang-tidy only: another version is another set of checks, and a
# green run with it says nothing about CI's verdict.
got="$(clang-tidy --version 2>/dev/null | grep -oE 'version [0-9]+\.[0-9]+\.[0-9]+' | head -1 | cut -d' ' -f2 || true)"
if [ "${got}" != "${DISH_CLANG_TIDY_VERSION}" ]; then
    echo "clang-tidy ${got:-none} on PATH, the pin is ${DISH_CLANG_TIDY_VERSION}: pipx install clang-tidy==${DISH_CLANG_TIDY_VERSION}" >&2
    exit 1
fi

python3 - "${DISH_CLANG_TIDY_VERSION}" <<'PY'
import concurrent.futures
import hashlib
import json
import os
import shlex
import subprocess
import sys

tidy_version = sys.argv[1]
repo_root = os.path.realpath(".")
build_dir = os.path.join(repo_root, "build")
cache_dir = os.environ.get("DISH_TIDY_CACHE_DIR", "").strip()

cpp_files = []
h_files = []
for root, dirs, files in os.walk(os.path.join(repo_root, "src")):
    rel_root = os.path.relpath(root, repo_root).replace(os.sep, "/")
    if rel_root == "src/UI" or rel_root.startswith("src/UI/") or \
       rel_root == "src/qml" or rel_root.startswith("src/qml/"):
        dirs[:] = []
        continue
    for name in sorted(files):
        full = os.path.join(root, name)
        rel = os.path.relpath(full, repo_root).replace(os.sep, "/")
        if name.endswith(".cpp"):
            cpp_files.append(rel)
        elif name.endswith(".h"):
            h_files.append(rel)

cpp_files.sort()
h_files.sort()
cpp_set = set(cpp_files)

# Load compile_commands.json to map each analysed .cpp to its command and .o target.
cc_path = os.path.join(build_dir, "compile_commands.json")
entries_by_rel = {}
obj_to_rel = {}
if os.path.isfile(cc_path):
    with open(cc_path, "r", encoding="utf-8") as fh:
        for entry in json.load(fh):
            src = os.path.realpath(entry["file"])
            try:
                rel = os.path.relpath(src, repo_root).replace(os.sep, "/")
            except ValueError:
                continue
            if rel not in cpp_set:
                continue
            # Prefer first-party library entry over any test target if a file appears more than once.
            out_path = entry.get("output", "")
            is_test_out = ("DishTests" in out_path) or ("/tests/" in out_path.replace("\\", "/"))
            if rel not in entries_by_rel or not is_test_out:
                entries_by_rel[rel] = entry
            out = entry.get("output", "")
            if not out:
                argv = entry.get("arguments") or shlex.split(entry.get("command", ""))
                for idx, tok in enumerate(argv[:-1]):
                    if tok == "-o":
                        out = argv[idx + 1]
                        break
            if out:
                obj_to_rel[out.replace(os.sep, "/")] = rel

# Find headers actually included when compiling the analysed .cpp files via Ninja's
# depfile database. Any header outside this set is still passed standalone.
covered_headers = set()
if os.path.isfile(os.path.join(build_dir, "build.ninja")) and obj_to_rel:
    proc = subprocess.run(
        ["ninja", "-C", build_dir, "-t", "deps"],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode == 0:
        active = False
        for line in proc.stdout.splitlines():
            if not line:
                active = False
                continue
            if not line[0].isspace():
                target = line.split(":", 1)[0].strip()
                active = (target in obj_to_rel) and ("(VALID)" in line)
            elif active:
                dep = line.strip()
                dep_abs = os.path.realpath(
                    dep if os.path.isabs(dep) else os.path.join(build_dir, dep)
                )
                if dep_abs.startswith(repo_root + os.sep):
                    rel_dep = os.path.relpath(dep_abs, repo_root).replace(os.sep, "/")
                    if rel_dep.endswith(".h"):
                        covered_headers.add(rel_dep)

standalone_headers = [h for h in h_files if h not in covered_headers]
targets = cpp_files + standalone_headers

config_bytes = b""
tidy_cfg = os.path.join(repo_root, ".clang-tidy")
if os.path.isfile(tidy_cfg):
    with open(tidy_cfg, "rb") as fh:
        config_bytes = fh.read()

config_prefix = hashlib.sha256(
    b"v1\0" + tidy_version.encode("utf-8") + b"\0" + config_bytes
).hexdigest()

if cache_dir:
    os.makedirs(cache_dir, exist_ok=True)


def preprocess_digest(rel_path):
    entry = entries_by_rel.get(rel_path)
    if entry is None:
        return None
    argv = list(entry["arguments"]) if "arguments" in entry else shlex.split(entry["command"])
    if not argv:
        return None
    if os.path.basename(argv[0]) == "ccache":
        argv = argv[1:]
    if not argv:
        return None

    filtered = []
    skip_next = False
    for tok in argv:
        if skip_next:
            skip_next = False
            continue
        if tok in ("-o", "-MF", "-MT", "-MQ"):
            skip_next = True
            continue
        if tok in ("-c", "-MD", "-MMD", "-MP"):
            continue
        if tok.startswith(("-MF", "-MT", "-MQ", "-save-temps")):
            continue
        filtered.append(tok)

    filtered.extend(["-E", "-o", "-"])
    proc = subprocess.run(
        filtered,
        cwd=entry.get("directory", build_dir),
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        return None

    h = hashlib.sha256()
    h.update(config_prefix.encode("ascii"))
    h.update(b"\0")
    h.update(rel_path.encode("utf-8"))
    h.update(b"\0")
    h.update("\0".join(filtered).encode("utf-8"))
    h.update(b"\0")
    h.update(proc.stdout)
    return h.hexdigest()


def check_one(rel_path):
    marker = None
    if cache_dir and rel_path in entries_by_rel:
        digest = preprocess_digest(rel_path)
        if digest is not None:
            marker = os.path.join(cache_dir, f"{digest}.ok")
            if os.path.isfile(marker):
                return (rel_path, 0, "", "", True)

    proc = subprocess.run(
        ["clang-tidy", "-p", build_dir, "--quiet", "--warnings-as-errors=*", rel_path],
        cwd=repo_root,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode == 0 and marker is not None:
        tmp = f"{marker}.{os.getpid()}.tmp"
        try:
            with open(tmp, "wb"):
                pass
            os.replace(tmp, marker)
        except OSError:
            pass
    return (rel_path, proc.returncode, proc.stdout, proc.stderr, False)


workers = os.cpu_count() or 4
failures = []
cached_count = 0
ran_count = 0
with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
    for rel_path, rc, out, err, hit in pool.map(check_one, targets):
        if hit:
            cached_count += 1
        else:
            ran_count += 1
        if rc != 0:
            failures.append((rel_path, rc, out, err))

if failures:
    for rel_path, rc, out, err in failures:
        if out:
            sys.stdout.write(out)
        if err:
            sys.stderr.write(err)
        sys.stderr.write(f"clang-tidy failed on {rel_path} (exit {rc})\n")
    sys.exit(1)

print(
    f"clang-tidy: OK ({len(cpp_files)} .cpp + {len(standalone_headers)} standalone .h; "
    f"{len(covered_headers)} .h checked via includes; {ran_count} run, {cached_count} cached)"
)
PY
