"""A burst, a failed request and a driver termination are different events."""

import io
import unittest

from core import memory, review, session_report
from tests.spanish import ES

_PROFILE = "Wii U 0005000011111111 v0"
_SPEC = {"log_profile": _PROFILE, "type": "automatic", "release": "0.4.10"}
_POOL = "[dk] upload pool: frame 47, "
_REQUEST = _POOL + "creating page 2, 8192 KiB\n"
_SUMMARY = _POOL + "21 slices, 3145728 bytes, 2 pages, 1 reused\n"
_LEGACY = "[dk] upload staging: frame 20 needs more than the 32 MiB ring; a one-off 16 KiB block\n"


def parse(body):
    data = (f"[nexo] {_PROFILE}, Nexo 0.4.9, build Test\n" + body).encode()
    return session_report._parse(io.BytesIO(data), "test.log", len(data), lambda: False)


class UploadDiagnostics(unittest.TestCase):
    def test_log_capped_during_old_transition_never_proves_crash(self):
        session = parse(_LEGACY.replace("frame 20", "frame 19") + _LEGACY * 20)
        self.assertEqual(
            session["texture_uploads"],
            {"frame": 20, "ring": 32, "attempts": 20, "kib": 320},
        )
        self.assertEqual(session["status"], "unknown")
        state = review.inspect_sessions([session], _SPEC)
        self.assertEqual(state["fixes"], [])
        self.assertEqual(memory._issues(session, state), [("incomplete", "")])
        for language, words in (("en", "at least 20"), ("es", ES["at_least_twenty"])):
            fields = str(session_report.graphics_fields(session, language))
            self.assertIn(words, fields)
            self.assertIn("320 KiB", fields)

    def test_submission_is_not_a_failure(self):
        session = parse(_REQUEST + _SUMMARY + "[game] exit(0)\n")
        uploads = session["texture_uploads"]
        self.assertNotIn("request", uploads)
        self.assertEqual(uploads["submitted"]["reused"], 1)
        self.assertEqual(uploads["submitted"]["bytes"], 3145728)
        self.assertEqual(session["status"], "exit")
        self.assertFalse(session.get("gpu"))
        self.assertFalse(
            memory._issues(session, review.inspect_sessions([session], _SPEC))
        )
        for language, words in (("en", "1 reused"), ("es", ES["one_reused"])):
            self.assertIn(words, str(session_report.graphics_fields(session, language)))

    def test_failed_mapping_survives_later_summary(self):
        session = parse(_REQUEST + _POOL + "allocation failed, 8192 KiB\n" + _SUMMARY)
        self.assertEqual(
            session["texture_uploads"]["failed"], {"frame": 47, "kib": 8192}
        )
        self.assertNotIn("driver_abort", session["gpu"])
        self.assertEqual(session["status"], "unknown")
        self.assertIn(
            ES["allocation_failed"], str(session_report.graphics_fields(session, "es"))
        )

    def test_incomplete_page_request_and_distinct_driver_result(self):
        for result in range(1, 10):
            session = parse(_REQUEST + f"[gpu] driver abort result={result}\n")
            self.assertEqual(session["texture_uploads"]["request"]["number"], 2)
            self.assertEqual(session["gpu"], {"driver_abort": result})
            self.assertEqual(session["status"], "fatal")
            state = review.inspect_sessions([session], _SPEC)
            self.assertEqual(
                memory._issues(session, state), [("gpu", f"DkResult {result}")]
            )
            self.assertFalse(state["fixes"])
            fields = str(session_report.graphics_fields(session, "es"))
            self.assertEqual(ES["out_of_memory"] in fields, result == 3)
            self.assertIn("8192 KiB", fields)
            self.assertIn(
                f"DkResult {result}", str(session_report.graphics_fields(session, "en"))
            )

    def test_invalid_or_unrecognized_data_is_ignored(self):
        for row in (
            _SUMMARY.replace("1 reused", "5 reused"),
            _SUMMARY.replace("21 slices", "1 slices"),
            _REQUEST.replace("8192", "-1"),
            _LEGACY.replace("16 KiB", "16384 KiB bogus"),
            "[gpu] driver abort result=0",
            "[gpu] driver abort result=10",
            "[gpu] driver abort result=3 (extra data)",
        ):
            session = parse(row)
            self.assertFalse(session["gpu"])
            self.assertFalse(session["texture_uploads"])
            self.assertEqual(session["status"], "unknown")
