#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Audit undefined networking/resolver symbols in a test binary and its linked libQt6Network.

Every networking or name-resolution symbol imported by a test executable or libQt6Network.so.6 must
either be in SAFE_SYMBOLS (known never to reach another host on its own) or be defined and exported
in the executable's dynamic symbol table by tests/HermeticNetwork.cpp.

    scripts/check-network-imports.py <test-executable>
"""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

# Symbols matching network / DNS families that we audit strictly.
NET_SYMBOL_RE = re.compile(
    r"^(?:"
    r"connect|bind|listen|accept4?|shutdown|socket|socketpair|"
    r"send(?:to|msg|mmsg)?|recv(?:from|msg|mmsg)?|"
    r"(?:get|set)sockopt|get(?:sock|peer)name|"
    r"getaddrinfo(?:_a)?|freeaddrinfo|gai_strerror|getnameinfo|"
    r"gethostby\w+|sethostent|endhostent|"
    r"(?:__)?res_\w+|dn_expand|dn_comp|"
    r"inet_\w+|getifaddrs|freeifaddrs|if_\w+"
    r")$"
)

# Symbols known to reach nobody, or nobody an already-judged connect() has not reached.
SAFE_SYMBOLS: frozenset[str] = frozenset(
    {
        "accept",
        "accept4",
        "dn_comp",
        "dn_expand",
        "freeaddrinfo",
        "freeifaddrs",
        "gai_strerror",
        "getifaddrs",
        "getpeername",
        "getsockname",
        "getsockopt",
        "if_indextoname",
        "if_nametoindex",
        "inet_aton",
        "inet_ntoa",
        "inet_ntop",
        "inet_pton",
        "listen",
        "recv",
        "recvfrom",
        "recvmmsg",
        "recvmsg",
        "__res_nclose",
        "__res_ninit",
        "__res_state",
        "res_nmkquery",
        "send",
        "shutdown",
        "socket",
        "socketpair",
    }
)


def strip_version(sym: str) -> str:
    return sym.split("@", 1)[0]


def nm_symbols(binary: Path, flag: str) -> set[str]:
    out = subprocess.check_output(
        ["nm", "-D", flag, str(binary)], text=True, stderr=subprocess.PIPE
    )
    syms: set[str] = set()
    for line in out.splitlines():
        parts = line.split()
        if parts:
            syms.add(strip_version(parts[-1]))
    return syms


def linked_qt_network(exe: Path) -> Path | None:
    out = subprocess.check_output(["ldd", str(exe)], text=True, stderr=subprocess.PIPE)
    for line in out.splitlines():
        if "libQt6Network" in line and "=>" in line:
            rhs = line.split("=>", 1)[1].strip().split()[0]
            p = Path(rhs)
            if p.exists():
                return p
    return None


def unjudged_symbols(undefined: set[str], exported: set[str]) -> list[str]:
    bad: list[str] = []
    for sym in sorted(undefined):
        if not NET_SYMBOL_RE.match(sym):
            continue
        if sym in SAFE_SYMBOLS or sym in exported:
            continue
        bad.append(sym)
    return bad


def main(exe_path: str) -> int:
    exe = Path(exe_path)
    if not exe.exists():
        print(f"check-network-imports: missing binary {exe}", file=sys.stderr)
        return 1

    exported = nm_symbols(exe, "--defined-only")
    undefined = nm_symbols(exe, "--undefined-only")
    qt_net = linked_qt_network(exe)
    if qt_net is not None:
        undefined |= nm_symbols(qt_net, "--undefined-only")

    bad = unjudged_symbols(undefined, exported)
    if bad:
        print(
            f"check-network-imports: {exe.name} imports unjudged network symbol(s): "
            + ", ".join(bad),
            file=sys.stderr,
        )
        return 1

    print(
        f"check-network-imports: {exe.name} OK "
        f"(audited {len([s for s in undefined if NET_SYMBOL_RE.match(s)])} network symbols)"
    )
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: check-network-imports.py <test-executable>", file=sys.stderr)
        raise SystemExit(2)
    raise SystemExit(main(sys.argv[1]))
