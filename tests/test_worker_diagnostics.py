"""Worker starts are observations, not proof of a crash or a repair."""

import io
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import memory, review, session_report
from tests.spanish import ES

PROFILE = "Wii U 0005000011111111 v0"
SPEC = {"log_profile": PROFILE, "release": "0.4.12", "sha256": "a" * 64}
HEADER = f"[nexo] {PROFILE}, Nexo 0.4.12, build Test\n"
COLD = (
    "[prep] cached=0 known_pending=0 embedded=4 new=4\n"
    "[prep] done ready=4 failed=0 remaining=0 elapsed_ms=110\n"
    "[prep] compile jobs=4 worker_ms=330 elapsed_ms=110\n"
)
CACHED = (
    "[prep] cached=4 known_pending=0 embedded=4 new=0\n"
    "[prep] nothing pending\n"
    "[prep] compile jobs=0 worker_ms=0 elapsed_ms=0\n"
)
LAUNCH = ES["legacy_launch_line"]
START = '[thread] start "QueuedThread" core 2 prio 16 affinity 4\n'
WAIT = (
    "[watchdog] no frame for 3.0 s (swap 0). Render thread: waiting for commands; "
    "0 command words queued; game syncs issued 12, done 12\n"
)
BURST = LAUNCH + START * 240 + WAIT + START * 17
SUMMARY = "[threads] workers starts=40 reused=33 active=2 peak=7 finished=38 failed=0\n"
MANY = "[threads] workers starts=320 reused=313 active=1 peak=7 finished=319 failed=0\n"
END = "[dk] 30.0 fps\n" * 3 + "[game] exit(0)\n"


def parse(body):
    raw = (HEADER + body).encode()
    return session_report._parse(io.BytesIO(raw), "run.log", len(raw), lambda: False)


class WorkerDiagnostics(unittest.TestCase):
    def test_cold_and_cached_launch_stop_before_first_frame(self):
        sessions = [parse(p + BURST) for p in (COLD, CACHED)]
        for session in sessions:
            self.assertEqual(session["status"], "unknown")
            self.assertEqual(
                session["startup_workers"], {"queued_starts": 257, "wait_seconds": 3.0}
            )
            result = review.inspect_sessions([session], SPEC)
            self.assertEqual(result["status"], "unknown")
            self.assertEqual(result["incomplete"], 1)
            self.assertFalse(
                result["fixes"] or result["repeated"] or result["followup"]
            )
            self.assertEqual(memory._issues(session, result), [("startup_workers", "")])
            for lang, words in (("en", "first frame"), ("es", ES["first_frame"])):
                details = str(session_report.graphics_fields(session, lang))
                self.assertIn(words, details)
                self.assertIn("257", details)
                self.assertIn(words, " ".join(memory.notes(result, lang)))
                self.assertIn(words, memory.case_labels(lang)["startup_workers"])
        self.assertEqual(review.inspect_sessions(sessions, SPEC)["startup_workers"], 2)

    def test_recovery_or_other_signals_cannot_produce_a_startup_warning(self):
        for more in (
            "[watchdog] frames again after 4.5 s\n",
            WAIT.replace("swap 0", "swap 10"),
            WAIT.replace("0 command", "8 command"),
            "[gx2] frame 10, 30.0 swaps/s\n",
            "[dk] frame 1: layout=tv TV=1 GamePad=0\n",
            "[gx2] slow swap 1: 150.1 ms\n",
            "[dk] 30.0 fps\n",
            "[hitch] frame 1 took 400 ms\n",
            "[game] exit(0)\n",
            '[crash] abort() called in thread "other", frame 0\n',
            "FATAL: another failure\n",
            "[gpu] Queue (2) entered error state\n",
            "[files] entry 1 unreadable\n",
        ):
            with self.subTest(more=more):
                self.assertFalse(parse(COLD + BURST + more).get("startup_workers"))
        for prep in (
            "",
            COLD.replace("failed=0", "failed=1"),
            COLD.replace("remaining=0", "remaining=1"),
            COLD.replace("done", "continued"),
            CACHED.replace("cached=4", "cached=0"),
            CACHED.replace("new=0", "new=1"),
        ):
            with self.subTest(prep=prep):
                self.assertFalse(parse(prep + BURST).get("startup_workers"))
        for events in (
            START * 240 + WAIT,
            LAUNCH + START * 8 + WAIT,
            LAUNCH + START * 240,
            BURST.replace("QueuedThread", "OtherThread"),
            BURST.replace("swap 0", "swap 1"),
            BURST.replace("done 12", "done 11"),
            BURST.replace("0 command", "8 command"),
            BURST.replace("waiting for commands", "executing"),
        ):
            with self.subTest(events=events[:100]):
                self.assertFalse(parse(COLD + events).get("startup_workers"))

    def test_worker_snapshots_are_cumulative_and_do_not_block_a_clean_session(self):
        newer = "[threads] workers starts=50 reused=43 active=1 peak=7 finished=49 failed=0\n"
        session = parse(COLD + BURST + SUMMARY + newer + END)
        self.assertEqual(
            session["workers"],
            {
                "starts": 50,
                "reused": 43,
                "active": 1,
                "peak": 7,
                "finished": 49,
                "failed": 0,
            },
        )
        result = review.inspect_sessions([session], SPEC)
        self.assertEqual(result["status"], "clear")
        self.assertTrue(result["followup"])
        self.assertFalse(memory._issues(session, result))
        for lang, words in (("en", "43 reused"), ("es", ES["forty_three_reused"])):
            self.assertIn(words, str(session_report.graphics_fields(session, lang)))

    def test_summary_only_startup_does_not_require_per_thread_logging(self):
        body = CACHED + LAUNCH + SUMMARY + WAIT + MANY
        session = parse(body)
        self.assertEqual(
            session["startup_workers"], {"worker_starts": 320, "wait_seconds": 3.0}
        )
        result = review.inspect_sessions([session], SPEC)
        self.assertEqual(memory._issues(session, result), [("startup_workers", "")])
        self.assertEqual(result["status"], "unknown")
        self.assertFalse(result["fixes"] or result["repeated"])
        for lang, words in (("en", "first frame"), ("es", ES["first_frame"])):
            details = str(session_report.graphics_fields(session, lang))
            self.assertIn(words, details)
            self.assertIn("320", details)
            self.assertNotIn("QueuedThread", details)
        for events in (
            body + END,
            body + "[watchdog] frames again after 4.5 s\n",
            CACHED + LAUNCH + MANY,
            CACHED + LAUNCH + SUMMARY + WAIT,
            CACHED + MANY + LAUNCH + WAIT,
        ):
            with self.subTest(events=events):
                self.assertFalse(parse(events).get("startup_workers"))

    def test_explicit_host_creation_failure_takes_priority_over_a_worker_burst(self):
        failure = MANY.replace("failed=0", "failed=2")
        session = parse(COLD + BURST + failure)
        result = review.inspect_sessions([session], SPEC)
        self.assertEqual(memory._issues(session, result), [("worker_failure", "")])
        self.assertEqual(result["status"], "unknown")
        self.assertFalse(result["fixes"] or result["followup"])
        self.assertFalse(session.get("startup_workers"))
        for lang, words in (
            ("en", "Host thread creation"),
            ("es", ES["console_thread_creation"]),
        ):
            self.assertIn(words, str(session_report.graphics_fields(session, lang)))

    def test_worker_failure_is_visible_even_when_play_resumes(self):
        failure = SUMMARY.replace("failed=0", "failed=1")
        session = parse(CACHED + LAUNCH + failure + SUMMARY + END)
        self.assertEqual(session["workers"]["failed"], 1)
        self.assertEqual(session["status"], "exit")
        result = review.inspect_sessions([session], SPEC)
        self.assertEqual(result["status"], "unknown")
        self.assertFalse(result["fixes"] or result["followup"])
        self.assertEqual(memory._issues(session, result), [("worker_failure", "")])
        for lang in ("en", "es"):
            self.assertIn(
                memory.case_labels(lang)["worker_failure"], memory.notes(result, lang)
            )

    def test_partial_or_impossible_counters_are_ignored(self):
        for row in (
            SUMMARY.replace("active=2", "active=8"),
            SUMMARY.replace("reused=33", "reused=45"),
            SUMMARY.replace("finished=38", "finished=43"),
            SUMMARY.replace("peak=7", "peak=41"),
            SUMMARY.replace("failed=0", "failed=-1"),
            SUMMARY.replace("failed=0", "failed="),
            SUMMARY.replace("failed=0", "failed=1 extra text"),
            "ignored " + SUMMARY,
        ):
            with self.subTest(row=row):
                self.assertFalse(parse(row).get("workers"))

    def test_local_history_groups_the_two_starts_without_suggesting_a_repair(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            logs, output = path / "logs", path / "out"
            logs.mkdir()
            for n, prep in enumerate((COLD, CACHED)):
                (logs / f"{n}.log").write_text(HEADER + prep + BURST, encoding="utf-8")
            report = session_report.analyze(logs, output, lambda s: None, lambda: False)
            self.assertIn(ES["first_frame"], report.read_text(encoding="utf-8"))
            with patch.object(review, "library_engines", return_value=[(None, SPEC)]):
                cases = memory.Journal(output).cases(output)
            self.assertEqual(
                [(c["category"], c["count"]) for c in cases], [("startup_workers", 2)]
            )
