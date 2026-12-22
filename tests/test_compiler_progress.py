"""Long ARM64 units report their elapsed time without claiming a completed object."""

import os
import threading
import unittest
from types import SimpleNamespace
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtWidgets import QApplication, QLabel, QPlainTextEdit, QProgressBar

from core import portable
from core.presentation import short_progress
from gui import Studio


class CompilerProgress(unittest.TestCase):
    def test_slow_last_unit(self):
        release = threading.Event()
        events = []
        names = ["code_000.c", "code_001.c"]

        def compile_one(name, _):
            if name == names[1]:
                self.assertTrue(release.wait(5))

        def log(text):
            events.append(text)
            if "1/2 · code_001.c" in text:
                release.set()

        with patch.object(portable.os, "cpu_count", return_value=2):
            portable._compile_units(
                names, ["a", "b"], compile_one, log, lambda: False, interval=0.01
            )
        self.assertIn("ARM64 · 1/2", events)
        self.assertRegex(events[-2], r"ARM64 · 1/2 · code_001\.c · \d+s · 1 active")
        self.assertEqual(events[-1], "ARM64 · 2/2")

    def test_cancel_does_not_dispatch_queued_units_or_claim_completion(self):
        cancelled = threading.Event()
        release = threading.Event()
        events = []
        started = []

        def compile_one(name, _):
            started.append(name)
            cancelled.set()
            self.assertTrue(release.wait(5))

        def log(text):
            events.append(text)
            release.set()

        with (
            patch.object(portable.os, "cpu_count", return_value=1),
            self.assertRaises(InterruptedError),
        ):
            portable._compile_units(
                ["code_001.c", "table.c"],
                ["a", "b"],
                compile_one,
                log,
                cancelled.is_set,
                interval=0.01,
            )
        self.assertEqual(started, ["code_001.c"])
        self.assertTrue(events)
        self.assertTrue(all("0/2" in line for line in events))

    def test_failed_object_is_never_counted(self):
        events = []

        def fail(*_):
            raise RuntimeError("unit failed")

        with self.assertRaisesRegex(RuntimeError, "unit failed"):
            portable._compile_units(
                ["table.c"], ["table.o"], fail, events.append, lambda: False
            )
        self.assertEqual(events, [])

    def test_counter_and_elapsed_time_on_real_widgets(self):
        app = QApplication.instance() or QApplication([])
        for language in ("en", "es"):
            ui = SimpleNamespace(
                worker=SimpleNamespace(stop=threading.Event()),
                bar=QProgressBar(),
                console=QPlainTextEdit(),
                step=QLabel(),
                last_message="",
                t=lambda en, es, lang=language: es if lang == "es" else en,
            )
            for second in (1200, 1205, 1210, 1260):
                text = short_progress(
                    f"ARM64 · 255/256 · code_021.c · {second}s · 1 active", language
                )
                Studio.progress(ui, text)
                app.processEvents()
                self.assertEqual((ui.bar.value(), ui.bar.maximum()), (255, 256))
                self.assertIn("code_021.c", ui.step.text())
                self.assertIn(f"{second // 60:02d}:{second % 60:02d}", ui.step.text())
                self.assertEqual("elapsed" in ui.step.text(), language == "en")
            self.assertEqual(ui.console.blockCount(), 2)
            for phase in ("archive", "verify"):
                text = short_progress("ARM64 · " + phase, language)
                self.assertIn("ARM64", text)
                self.assertNotIn(phase, text)
                Studio.progress(ui, text)
                self.assertEqual(ui.bar.maximum(), 0)
