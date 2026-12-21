"""Keep measured cache activity and counters separate from faults."""

import io
import unittest

from core import session_report
from tests.spanish import ES

_HEADER = "[nexo] Wii U 0005000011111111 v0, Nexo 0.4.8, build Test\n"
_SAMPLE = (
    "[gx2] occlusion queries=17 visible=5 zero=12 pending=3 via_stamp=16 waits=1\n"
)


def parsed(body):
    data = (_HEADER + body + "[game] exit(0)\n").encode()
    return session_report._parse(io.BytesIO(data), "test.log", len(data), lambda: False)


class PlaybackDetails(unittest.TestCase):
    def test_usage_and_visibility(self):
        session = parsed(
            "[preload] content_bytes ram=13 sd=2\n"
            "[preload] content_bytes ram=103 sd=22\n" + _SAMPLE
        )
        self.assertEqual(session["play_reads"], {"ram": 103, "sd": 22})
        self.assertEqual(session["visibility"]["zero"], 12)
        self.assertEqual(session["visibility"]["via_stamp"], 16)
        self.assertFalse(session.get("gpu", {}).get("queue_fault"))
        for lang, words in (
            ("en", ("17 completed", "5 with visible samples")),
            ("es", (ES["seventeen_completed"], ES["five_visible_samples"])),
        ):
            out = str(session_report.graphics_fields(session, lang))
            for word in (*words, "103 bytes", "22 bytes"):
                self.assertIn(word, out)

    def test_malformed_and_legacy_events(self):
        for body in (
            "",
            _SAMPLE.replace("zero=12", "zero=23"),
            _SAMPLE.replace("via_stamp=16", "via_stamp=18"),
            _SAMPLE.strip() + " extra\n",
            "[preload] content_bytes ram=-1 sd=3\n",
        ):
            session = parsed(body)
            self.assertFalse(session["play_reads"])
            self.assertFalse(session["visibility"])
        self.assertFalse(session_report.graphics_fields({}, "en"))
