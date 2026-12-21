"""Console exit markers, session outcome precedence and translated summaries."""

import io
import json
import tempfile
import unittest
from pathlib import Path

from core import presentation, session_report
from tests.spanish import ES

HEADER = "[nexo] Wii U 0005000000000000 v0, Nexo 0.4.14, build Jan 1 2026 10:00:00\n"
STOP = "[exit] reason=applet-stop phase=game host_code=0\n"
GUEST = "[exit] reason=guest api=_Exit code=-7 lr=023af010\n"
RETURN = "[exit] reason=main-return host_code=0\n"
SKIP = "[boot] preparation skip requested by input\n"
FRAME = "[boot] host loop ended at frame 4401\n"


def parse(body):
    data = (HEADER + body).encode()
    return session_report._parse(io.BytesIO(data), "run.log", len(data), lambda: False)


class ExitReport(unittest.TestCase):
    def test_exit_markers_localized(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "game.log"
            path.write_text(
                HEADER + SKIP + GUEST + "[game] _Exit(-7)\n", encoding="utf-8"
            )
            report = session_report.analyze(
                path, Path(work) / "reports", lambda _: None, lambda: False
            )
            session = json.loads(report.with_name("sesion.json").read_bytes())[
                "sessions"
            ][0]
            self.assertEqual(session["status"], "fatal")
            self.assertEqual(
                session["exit_detail"],
                {"reason": "guest", "api": "_Exit", "code": -7, "lr": "023AF010"},
            )
            for lang, label, skip in (
                ("es", ES["game_exit_code"], ES["using_controller"]),
                ("en", "Game exit code", "with the controller"),
            ):
                html = presentation.make_report(report, lang).read_text("utf-8")
                self.assertIn(label, html)
                self.assertIn(skip, html)
                self.assertIn("-7 · _Exit · LR 023AF010", html)
                self.assertEqual(html.count("023AF010"), 1)

    def test_host_stop_is_inconclusive_even_with_frames(self):
        for marker, english, spanish in (
            (STOP, "Console requested", ES["console_requested"]),
            (
                STOP.replace("applet-stop", "host-quit"),
                "Application requested",
                ES["app_requested"],
            ),
            ("", "Host loop ended", ES["loop_finished"]),
        ):
            s = parse("[dk] 30.0 fps\n" * 4 + marker + FRAME)
            self.assertEqual(s["status"], "unknown")
            self.assertEqual(s["exit_detail"]["frame"], 4401)
            self.assertFalse(s["startup_workers"])
            for lang, phrase in (("en", english), ("es", spanish)):
                text = str(session_report.graphics_fields(s, lang))
                self.assertIn(phrase, text)
                self.assertIn("4401", text)
        boot = parse(STOP.replace("phase=game", "phase=boot"))
        self.assertEqual(boot["status"], "unknown")
        self.assertIn("during startup", str(session_report.graphics_fields(boot, "en")))
        self.assertIn(
            ES["during_startup"], str(session_report.graphics_fields(boot, "es"))
        )
        self.assertFalse(parse(SKIP)["exit_detail"])

    def test_legacy_and_partial_sessions(self):
        for line in (
            RETURN,
            RETURN + ES["legacy_thread_end_line"],
            "[game] exit(0)\n",
            GUEST.replace("-7", "0"),
        ):
            self.assertEqual(parse(line)["status"], "exit")
        for line in (
            "[game] __PPCExit(-1), lr=023AB012\n",
            "[game] __PPCExit(7)\n",
            "[game] _Exit(-2)\n",
            GUEST + RETURN,
            GUEST + "[game] exit(0)\n",
        ):
            self.assertEqual(parse(line)["status"], "fatal")
        for line in (
            GUEST.replace("-7", "2147483648"),
            GUEST.replace("_Exit", "unknown"),
            GUEST.strip() + " private text\n",
            STOP.replace("game", "unknown"),
        ):
            self.assertFalse(parse(line)["exit_detail"])
            self.assertEqual(parse(line)["status"], "unknown")
        self.assertEqual(session_report.graphics_fields({}, "es"), [])

    def test_crash_and_fatal_signals_override_exit(self):
        for end in (STOP + FRAME, RETURN, GUEST, "[game] exit(0)\n"):
            for signal, expected in (
                ("[crash] abort() called in thread game, frame 2\n", "crash"),
                ("FATAL: std::terminate\n", "fatal"),
                ("FATAL: indirect branch to unknown address 02836388\n", "branch"),
                ("[gpu] driver abort result=3\n", "fatal"),
            ):
                self.assertEqual(parse(signal + end)["status"], expected)
                self.assertEqual(parse(end + signal)["status"], expected)
