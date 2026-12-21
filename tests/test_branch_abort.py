"""Preserve an indirect branch as the primary event in a shutdown trace."""

import io
import json
import unittest

from core import memory, review, session_report
from tests.spanish import ES

PROFILE = "Wii U 0005000011111111 v0"
HEADER = f"[nexo] {PROFILE}, Nexo 0.4.10, build Test\n"
SPEC = {"log_profile": PROFILE, "type": "automatic", "release": "0.4.10"}
BRANCH = (
    "FATAL: indirect branch to unknown address 0000003C (lr=030000BC ctr=0000003C)\n"
)
ABORT = '\n[crash] abort() called in thread "Example worker", frame 186\n'
DETAIL = (
    "[crash] pc code+0x100, lr 0x0, sp 0x1234, fault address 0x0\n"
    "[crash] render thread: waiting\n"
    "[crash] guest thread 10000300: lr 030000bc, r1 10000200, r3 10001000, r4 00000000\n"
    "[crash] fp abcdef\n"
    "[crash] heap never used: 4000 MiB\n"
)
DRIVER = "[gpu] driver abort result=1\n"


def parse(text):
    raw = (HEADER + text).encode()
    return session_report._parse(io.BytesIO(raw), "run.log", len(raw), lambda: False)


class BranchAbortDiagnostics(unittest.TestCase):
    def test_unknown_branch_precedes_unspecified_driver_result(self):
        s = parse(BRANCH + ABORT + DETAIL + DRIVER)
        self.assertEqual(s["status"], "branch")
        self.assertEqual(s["crash_frame"], 186)
        self.assertEqual(
            s["branch"], {"target": "0000003C", "lr": "030000BC", "ctr": "0000003C"}
        )
        self.assertEqual(
            s.get("branch_abort"),
            {
                "frame": 186,
                "guest_lr_matches": True,
                "render_waiting": True,
                "driver_result": 1,
            },
        )
        self.assertFalse(s["gpu"])
        state = review.inspect_sessions([s], SPEC)
        self.assertFalse(state["fixes"])
        self.assertEqual(memory._issues(s, state), [("unknown", "0000003C · 030000BC")])
        for lang, phrase, match, waiting in (
            ("en", "indirect branch", "guest thread", "waiting"),
            ("es", ES["indirect_branch"], ES["game_thread"], ES["waiting"]),
        ):
            text = str(session_report.graphics_fields(s, lang))
            for item in (phrase, match, waiting, "186", "DkResult 1"):
                self.assertIn(item, text)
            for item in (
                "Graphics driver abort",
                ES["graphics_driver_exit"],
                "Out of memory",
                ES["out_of_memory"],
            ):
                self.assertNotIn(item, text)
        for private in ("10000300", "Example worker", "10001000", "4000 MiB"):
            self.assertNotIn(private, json.dumps(s))

    def test_unrelated_or_incomplete_abort_keeps_driver_evidence(self):
        for lines in (
            DRIVER,
            BRANCH + DRIVER,
            ABORT + DETAIL + DRIVER,
            DRIVER + BRANCH + ABORT,
            BRANCH + ABORT.replace("abort() called", "data abort") + DRIVER,
            BRANCH + ABORT.replace("Example worker", "GX2 render") + DRIVER,
            BRANCH + ABORT + DETAIL.replace("030000bc", "030000cc") + DRIVER,
            BRANCH + ABORT + "FATAL: other\n" + DRIVER,
            BRANCH + ABORT + ABORT + DRIVER,
            BRANCH + ABORT + "[game] exit(0)\n" + DRIVER,
        ):
            with self.subTest(lines=lines):
                s = parse(lines)
                self.assertFalse(s.get("branch_abort"))
                self.assertEqual(s["gpu"]["driver_abort"], 1)
        for code in range(2, 10):
            s = parse(BRANCH + ABORT + DETAIL + DRIVER.replace("=1", f"={code}"))
            self.assertEqual(s["gpu"]["driver_abort"], code)
            self.assertFalse(s.get("branch_abort"))
        self.assertFalse(parse(BRANCH + ABORT + DETAIL).get("branch_abort"))

    def test_distinct_gpu_fault_remains_visible(self):
        s = parse("[gpu] Queue (5) entered error state\n" + BRANCH + ABORT + DRIVER)
        self.assertTrue(s["gpu"]["queue_fault"])
        self.assertEqual(s["status"], "branch")
        self.assertTrue(s["branch_abort"]["driver_result"])
        self.assertFalse(s["branch_abort"]["guest_lr_matches"])
        self.assertFalse(s["branch_abort"]["render_waiting"])
        self.assertIn(
            ("gpu", "GX2"), memory._issues(s, review.inspect_sessions([s], SPEC))
        )
