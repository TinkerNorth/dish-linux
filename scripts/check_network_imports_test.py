#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Unit tests for scripts/check-network-imports.py."""
from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "check-network-imports.py"
SPEC = importlib.util.spec_from_file_location("check_network_imports", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
MOD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MOD)


class NetworkImportsAuditTest(unittest.TestCase):
    def test_safe_and_exported_symbols_pass(self) -> None:
        undefined = {"socket", "recv", "connect", "sendto", "getaddrinfo", "res_nsend", "strlen"}
        exported = {"connect", "sendto", "getaddrinfo", "res_nsend"}
        self.assertEqual([], MOD.unjudged_symbols(undefined, exported))

    def test_unjudged_network_or_dns_symbol_is_flagged(self) -> None:
        undefined = {"socket", "connect", "gethostbyname2", "res_query"}
        exported = {"connect"}
        self.assertEqual(
            ["gethostbyname2", "res_query"],
            MOD.unjudged_symbols(undefined, exported),
        )

    def test_version_suffix_stripped(self) -> None:
        self.assertEqual("connect", MOD.strip_version("connect@GLIBC_2.2.5"))
        self.assertEqual("res_nsend", MOD.strip_version("res_nsend@@GLIBC_2.34"))


if __name__ == "__main__":
    unittest.main()
