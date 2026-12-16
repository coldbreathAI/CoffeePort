"""Verify CPU checkpoints without distributing a game, test save or trace."""

import os
import unittest
from contextlib import redirect_stdout
from io import StringIO
from types import SimpleNamespace
from unittest.mock import patch

from native.test.smoke_auto import check_route, route_environment


class RouteCheck(unittest.TestCase):
    events = (
        "[test-io] 110 save 0 /vol/save/user/profile.dat\n"
        "[test-io] 130 read 4096 /vol/content/Movies/Intro.usm\n"
    )

    def setUp(self):
        capture = redirect_stdout(StringIO())
        capture.__enter__()
        self.addCleanup(capture.__exit__, None, None, None)

    def test_require_real_reads_after_commit(self):
        expected = ["save=profile.dat", "read=movies/intro.usm"]
        check_route(self.events, expected, 250, 120)
        for text in (
            self.events.replace("4096", "0"),
            self.events.replace("130", "100"),
            self.events.replace("110", "251"),
            self.events.replace("profile.dat", "oldprofile.dat"),
            self.events.replace("read", "open"),
            self.events.replace("save", "read"),
            "GX2 swaps=250 draws=100000\n",
        ):
            with self.subTest(text=text), self.assertRaises(SystemExit):
                check_route(text, expected, 250)
        with self.assertRaises(SystemExit):
            check_route(self.events, expected, 250, 121)
        with self.assertRaises(SystemExit):
            check_route(self.events, ["read=intro.usm"] * 2, 250)
        check_route("", [], 1)

    def test_count_only_distinct_bytes(self):
        from native.test.smoke_auto import read_coverage

        ranges = "[test-range] 6 4\n[test-range] 0 3\n[test-range] 8 2\n"
        self.assertEqual(read_coverage(ranges * 4, 10), 7)
        self.assertEqual(read_coverage(ranges + "[test-range] 2 5\n", 10), 10)
        with self.assertRaises(ValueError):
            read_coverage(ranges, 9)
        with self.assertRaises(SystemExit):
            read_coverage("[test-io] 1 read 10 /vol/content/intro", 10)

    def test_no_stale_input_or_invalid_route(self):
        options = {
            "buttons": "A.+DL",
            "first": 0,
            "step": 42,
            "hold": 6,
            "stop": 210,
            "swaps": 300,
            "after": 60,
            "expect": ["read=Movies/Intro.usm"],
        }
        with patch.dict(os.environ, {"COFFEE_TEST_BUTTONS": "Y"}):
            self.assertEqual(
                route_environment(SimpleNamespace(**options))["COFFEE_TEST_BUTTONS"],
                "A.+DL",
            )
            opts = SimpleNamespace(**dict(options, buttons=None))
            self.assertNotIn("COFFEE_TEST_BUTTONS", route_environment(opts))
        for key, value in (
            ("buttons", "a#"),
            ("first", -1),
            ("step", 6),
            ("hold", 0),
            ("stop", 301),
            ("after", -1),
            ("expect", []),
            ("expect", ["open=x"]),
            ("expect", ["read=../x"]),
        ):
            with self.subTest(key=key), self.assertRaises(ValueError):
                route_environment(SimpleNamespace(**{**options, key: value}))
