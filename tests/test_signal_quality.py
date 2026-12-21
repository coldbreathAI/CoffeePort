"""Console evidence must stay within a single launch and the right edition."""

import io
import tempfile
import unittest
from pathlib import Path

from core import review, session_report
from core.build import read
from tests.spanish import ES

SPEC = {
    "log_profile": "Test EUR v0",
    "release": "0.1.4",
    "repairs": [
        {"id": "test_color", "format": "0x823", "fixed": "0.1.2"},
    ],
}
HEADER = "[nexo] Test EUR v0, Nexo 0.1.4, build QA\n"
FPS = "[dk] 30.0 fps\n" * 3
END = "[game] exit(0)\n"
FORMAT = "[dk] unsupported GX2 surface format 0x823\n"
OLD = HEADER.replace("0.1.4", "0.1.1") + FORMAT + END
PREP = "[prep] cached=2 known_pending=3 embedded=0 new=0\n"
HITCH = (
    "[hitch] frame 42 took 900 ms: draw, shaders 722.6 ms (48 DKSH loads), present\n"
)


def parse(text):
    raw = text.encode("utf-8")
    return session_report._parse(io.BytesIO(raw), "run.log", len(raw), lambda: False)


def check(*logs):
    return review.inspect_sessions([parse(text) for text in logs], SPEC)


class SignalQuality(unittest.TestCase):
    def test_driver_fault_cannot_be_a_clean_followup_even_with_an_exit(self):
        for warning in (
            "[gpu] Queue (2) entered error state\n",
            "[gpu]   GPU page fault (info 0xDEADBEEF)\n",
            "[gpu]   info32: 7 (MMU fault)\n",
        ):
            with self.subTest(warning=warning):
                current = HEADER + warning + FPS + END
                result = check(OLD, current)
                self.assertEqual(result["status"], "available")
                self.assertFalse(result["followup"])
                self.assertGreater(result["other"], 0)
                self.assertEqual(check(current)["status"], "unknown")
                self.assertEqual(check(HEADER + warning)["status"], "unknown")

    def test_prep_problems_do_not_imply_a_crash_or_confirm_a_fix(self):
        for warning in (
            "[prep] invalid embedded shader list ignored\n",
            PREP
            + "[prep] no progress for 30 seconds, returning to normal compilation\n",
            PREP + "[prep] done ready=2 failed=1 remaining=0 elapsed_ms=98\n",
        ):
            with self.subTest(warning=warning):
                current = HEADER + warning + FPS + END
                self.assertEqual(parse(current)["status"], "exit")
                result = check(OLD, current)
                self.assertGreater(result["other"], 0)
                self.assertFalse(result["followup"])
                self.assertEqual(check(current)["status"], "unknown")

    def test_voluntary_skip_and_shader_pause_do_not_identify_a_fault(self):
        for event in (
            HITCH,
            PREP + "[prep] starting now\n",
            PREP + "[prep] continued ready=1 failed=0 remaining=2 elapsed_ms=30\n",
        ):
            with self.subTest(event=event):
                current = HEADER + event + FPS + END
                self.assertEqual(check(current)["status"], "clear")
                self.assertEqual(check(OLD, current)["status"], "observed")
                failure = check(HEADER + event + "FATAL: other\n")
                self.assertEqual(failure["status"], "unknown")
                self.assertFalse(failure["fixes"])

    def test_incomplete_or_zero_fps_session_is_not_confirmation(self):
        for current in (HEADER + FPS, HEADER + PREP + FPS + END):
            with self.subTest(current=current):
                result = check(current)
                self.assertEqual(result["status"], "unknown")
                self.assertEqual(result["incomplete"], 1)
                self.assertFalse(result["other"])
                self.assertFalse(check(OLD, current)["followup"])
        zero = HEADER + FPS.replace("30.0", "0.0") + END
        self.assertEqual(check(OLD, zero)["status"], "available")
        self.assertEqual(check(OLD, HEADER + FORMAT, zero)["status"], "regression")

    def test_missing_data_has_no_versioned_fix_to_confirm(self):
        bad = HEADER + ES["legacy_missing_rpx_line"]
        for logs in ((bad, HEADER + FPS + END), (HEADER + FPS + END, bad)):
            result = check(*logs)
            self.assertEqual(result["status"], "available")
            self.assertTrue(result["full_install"])
            self.assertEqual(result["fixes"], ["game_data"])

    def test_multiple_headers_are_rejected_without_losing_separate_logs(self):
        for header in (HEADER, HEADER.replace("EUR", "USA"), "\ufeff" + HEADER):
            with self.subTest(header=header), self.assertRaises(ValueError):
                parse(HEADER + FPS + header + FORMAT)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            logs = root / "logs"
            logs.mkdir()
            (logs / "mixed.log").write_text(HEADER + OLD, encoding="utf-8")
            with self.assertRaisesRegex(ValueError, ES["multiple_sessions"]):
                session_report.analyze(
                    logs, root / "out", lambda _: None, lambda: False
                )
            (logs / "single.log").write_text(HEADER + FPS + END, encoding="utf-8")
            report = session_report.analyze(
                logs, root / "out", lambda _: None, lambda: False
            )
            data = read(report.with_name("sesion.json"))
            self.assertEqual(data["skipped"], 1)
            self.assertEqual(len(data["sessions"]), 1)
            self.assertFalse(data["gx2_formats"])
            self.assertEqual(data["sessions"][0]["name"], "single.log")
