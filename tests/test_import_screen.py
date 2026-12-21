"""Verify the compact import flow in isolation, using no games or online requests."""

import os
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import Qt
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication

from core import artwork, build, identity
from gui import Studio, Worker


class ImportScreen(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.config = self.root / "settings.json"
        self.game = self.root / "source"
        self.game.mkdir()
        self.out = self.root / "new output"
        build.store(
            self.config,
            {
                "output": str(self.root / "Workspace"),
                "destination": str(self.out),
                "artwork": False,
            },
        )
        self.w = Studio(config=self.config)
        self.w.setAttribute(Qt.WA_DontShowOnScreen, True)
        self.w.show()
        self.addCleanup(self.w.deleteLater)
        self.addCleanup(self.w.close)
        self.app.processEvents()

    def test_clean_nonmaximized_window_and_size_changes(self):
        w = self.w
        self.assertEqual(w.lang, "en")
        self.assertFalse(w.isMaximized() or w.isFullScreen())
        self.assertFalse(w.home.create.isEnabled())
        self.assertEqual(w.projects(), [])
        for size in [(820, 525), (1040, 680), (940, 595)]:
            w.resize(*size)
            self.app.processEvents()
            QTest.qWait(20)
            self.assertEqual(w.scroll.verticalScrollBar().maximum(), 0)
            self.assertEqual(w.scroll.horizontalScrollBar().maximum(), 0)
        self.assertFalse(self.out.exists())

    def test_pick_edit_change_language_and_destination_without_running(self):
        w = self.w
        with patch("gui.QFileDialog.getExistingDirectory", return_value=str(self.game)):
            w.home.folder_button.click()
        self.assertIsNone(w.worker)
        self.assertTrue(w.home.create.isEnabled())
        w.home.author.setText("Zoë")
        w.home.version.setText("1.2-a")
        w.change_lang("es")
        w.set_theme("light")
        with patch(
            "gui.QFileDialog.getExistingDirectory", return_value=str(self.root / "other")
        ):
            w.home.browse.click()
        with patch.object(w, "launch") as launch:
            w.home.create.click()
            launch.assert_called_once_with([self.game], "port")
        self.assertEqual(
            (w.home.author.text(), w.home.version.text()), ("Zoë", "1.2-a")
        )
        self.assertEqual(w.destination, (self.root / "other").resolve())
        self.assertEqual(w.output, self.root / "Workspace")
        self.assertNotIn(str(self.game), self.config.read_text("utf8"))
        w.clear_sources()
        self.assertFalse(w.home.create.isEnabled())

    def test_identity_validation_does_not_start_or_write_to_source(self):
        w = self.w
        w.stage([self.game])
        w.home.version.setText("../../bad")
        with patch.object(w, "warn") as warn:
            w.home.create.click()
            warn.assert_called_once()
        self.assertIsNone(w.worker)
        self.assertEqual(w.pending, [self.game])
        self.assertFalse(self.out.exists())

    def test_nested_output_rejected_before_writing(self):
        self.w.destination = self.game / "exports"
        self.w.stage([self.game])
        with patch.object(self.w, "warn") as warn:
            self.w.home.create.click()
            warn.assert_called_once()
        self.assertFalse(self.w.destination.exists())
        self.assertIsNone(self.w.worker)

    def test_worker_identity_and_failed_export_keep_valid_package(self):
        job = Worker(
            [(self.game, "port", None)], self.root, "en", "Author Ω", "1.0", self.out
        )
        outputs = []
        job.outcome.connect(outputs.append)

        def run(*args):
            self.assertEqual(
                identity.resolve({"release": "orig"}),
                {"author": "Author Ω", "version": "1.0"},
            )
            return [{"kind": "game", "data": {"port": {"status": "ready"}}}]

        with (
            patch("gui.run_task", side_effect=run),
            patch("gui.delivery.publish", side_effect=OSError("full")),
        ):
            job.run()
        self.assertEqual(outputs[0]["kind"], "game")
        self.assertIn("full", outputs[0]["export_error"])
        self.assertEqual(identity.resolve({"release": "orig"})["version"], "orig")

    def test_missing_source_can_be_reselected(self):
        self.w.stage([self.root / "removed"])
        with patch.object(self.w, "warn") as warn:
            self.w.home.create.click()
            warn.assert_called_once()
        self.assertIsNone(self.w.worker)
        self.w.clear_sources()
        self.assertFalse(self.w.home.create.isEnabled())

    def test_slow_artwork_never_blocks_navigation_or_replaces_the_next_title(self):
        old = threading.Event()
        release = threading.Event()
        current = self.root / "next"
        current.mkdir()

        def mock_art(source, lang, online, cancelled, **options):
            if source == self.game:
                old.set()
                release.wait(5)
                return artwork.Artwork(title="Previous selection")
            return artwork.Artwork(title="Current selection")

        with patch("coffee_home.artwork.detect", side_effect=mock_art):
            try:
                self.w.stage([self.game])
                self.assertTrue(old.wait(2))
                self.w.stage([current])
                for _ in range(20):
                    QTest.qWait(20)
                    if self.w.home.drop.title.text() == "Current selection":
                        break
                self.assertFalse(release.is_set())
                self.assertEqual(self.w.home.drop.title.text(), "Current selection")
            finally:
                release.set()
            QTest.qWait(120)
            self.assertEqual(self.w.home.drop.title.text(), "Current selection")
