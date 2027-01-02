#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Every DishTests case runs in exactly one of the shards CTest starts.

With DISH_TEST_SHARDS set, tests/CMakeLists.txt registers DishTests as that many Catch2 shards.
Catch2 orders the cases and gives each shard one slice of the list, so the slices only fit together
when every shard orders the cases alike. In its default random order each process shuffles with a
seed of its own: the shards then overlap, and about a third of the cases run in none of them while
CTest reports every shard as passed.

This takes each shard's command from CTest, asks that same command which cases it would run, and
compares the shards with every case in the executable. A hidden case ("[.]") counts as missed,
because no shard runs one.

    scripts/check-test-shards.py <ctest> <build-dir>
"""
import json
import subprocess
import sys
import xml.etree.ElementTree as ElementTree
from collections import Counter
from concurrent.futures import ThreadPoolExecutor


def shard_commands(tests):
    """The command of every shard among the tests `ctest --show-only=json-v1` lists."""
    return [test["command"] for test in tests["tests"] if "--shard-index" in test.get("command", [])]


def cases(listing):
    """The cases in one `--list-tests --reporter xml` listing. Two may share a name, never a line."""
    return Counter(
        (case.findtext("Name"), case.findtext("SourceInfo/File"), case.findtext("SourceInfo/Line"))
        for case in ElementTree.fromstring(listing).iter("TestCase")
    )


def problems(every_case, shards):
    """One line for each case that the shards together miss or repeat."""
    if not every_case:
        return ["the executable lists no case"]
    runs = sum(shards, Counter())
    return [
        f"{file}({line}): in {runs[name, file, line]} shards: {name}"
        for name, file, line in sorted(every_case | runs)
        if runs[name, file, line] != every_case[name, file, line]
    ]


def output_of(command):
    return subprocess.run(command, check=True, stdout=subprocess.PIPE).stdout


def main(ctest, build_dir):
    commands = shard_commands(
        json.loads(output_of([ctest, "--test-dir", build_dir, "--show-only=json-v1"]))
    )
    if not commands:
        print(f"check-test-shards: {build_dir} registers no shard")
        return 1
    # The pattern "*" also matches the hidden cases, which a run without one leaves out.
    listings = [[commands[0][0], "*"], *commands]
    with ThreadPoolExecutor() as pool:
        every_case, *shards = pool.map(
            lambda command: cases(output_of([*command, "--list-tests", "--reporter", "xml"])),
            listings,
        )
    found = problems(every_case, shards)
    sys.stdout.reconfigure(errors="backslashreplace")
    for problem in found[:50]:
        print(problem)
    verdict = f"{len(found)} are missed or repeated" if found else "each runs exactly once"
    print(f"check-test-shards: {sum(every_case.values())} cases in {len(shards)} shards; {verdict}")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
