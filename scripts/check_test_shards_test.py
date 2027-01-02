#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""scripts/check-test-shards.py finds every case the shards miss or repeat.

    python3 -m unittest discover -s scripts -p 'check_test_shards_test.py' -t scripts
"""
import importlib.util
import unittest
from collections import Counter
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "check-test-shards.py"
SPEC = importlib.util.spec_from_file_location("check_test_shards", SCRIPT)
check_test_shards = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check_test_shards)

A, B, C = (("a", "a.cpp", "1"), ("b", "b.cpp", "1"), ("c", "c.cpp", "1"))


class ProblemsTest(unittest.TestCase):
    def test_slices_of_one_order_have_none(self):
        self.assertEqual(
            [], check_test_shards.problems(Counter([A, B, C]), [Counter([A, B]), Counter([C])])
        )

    def test_a_case_in_no_shard_and_a_case_in_two_are_both_named(self):
        self.assertEqual(
            ["b.cpp(1): in 2 shards: b", "c.cpp(1): in 0 shards: c"],
            check_test_shards.problems(Counter([A, B, C]), [Counter([A, B]), Counter([B])]),
        )

    def test_a_listing_without_cases_is_a_problem_and_not_a_pass(self):
        nothing = check_test_shards.cases("<MatchingTests><Renamed/></MatchingTests>")
        self.assertEqual(
            ["the executable lists no case"], check_test_shards.problems(nothing, [nothing])
        )


class ReadingTest(unittest.TestCase):
    def test_two_cases_with_one_name_stay_two(self):
        case = "<TestCase><Name>a</Name><SourceInfo><File>{0}</File><Line>1</Line></SourceInfo></TestCase>"
        listing = (
            "<MatchingTests>" + case.format("a.cpp") + case.format("b.cpp") + "</MatchingTests>"
        )
        self.assertEqual(
            Counter([("a", "a.cpp", "1"), ("a", "b.cpp", "1")]), check_test_shards.cases(listing)
        )

    def test_only_the_shards_of_the_registered_tests_are_taken(self):
        shard = ["DishTests", "--order", "lex", "--shard-count", "2", "--shard-index", "0"]
        tests = {"tests": [{"name": "not built"}, {"command": ["other"]}, {"command": shard}]}
        self.assertEqual([shard], check_test_shards.shard_commands(tests))


if __name__ == "__main__":
    unittest.main()
