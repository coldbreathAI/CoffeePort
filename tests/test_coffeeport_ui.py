"""Exercise real CoffeePort controls without modifying a user's library."""

import json
import os
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import QEventLoop, Qt, QTimer
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication, QMenu

from coffee_views import Action, BuildPanel
from core.build import store
from gui import Studio


class Desktop(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.settings = self.root / "settings.json"
        self.pref = {
            "lang": "es",
            "layout": "split",
            "output": str(self.root),
            "other": 42,
        }
        store(self.settings, self.pref)
        self.games = []
        for i in range(9):
            title = "Demo " + str(i)
            f = self.root / f"Mock-{i}"
            f.mkdir()
            self.games.append(
                (
                    f,
                    {
                        "title": title,
                        "title_id": f"00050000{i:08x}",
                        "bytes": 25,
                        "modules": [],
                        "kind": "base",
                        "version": 0,
                    },
                )
            )
        self.games[-1][1]["title"] = "Deliberately very long name " * 9
        stub = patch("gui.review.projects", side_effect=lambda output: iter(self.games))
        stub.start()
        self.addCleanup(stub.stop)
        self.win = self.new_window()

    def new_window(self):
        w = Studio(config=self.settings)
        self.addCleanup(w.deleteLater)
        self.addCleanup(w.close)
        w.setAttribute(Qt.WA_DontShowOnScreen, True)
        w.resize(1440, 900)
        w.show()
        self.settle()
        return w

    def settle(self):
        self.app.processEvents()
        self.app.processEvents()

    def test_theme_keeps_search_and_preferences(self):
        w = self.win
        self.assertEqual(w.theme, "system")
        w.home.list_button.click()
        w.find_project()
        q = w.library_view.query
        q.setText("Demo 2")
        self.settle()
        self.assertEqual(sum(r.isVisible() for r, _ in w.library_view.rows), 1)
        w.header.gear.click()
        for key in ("dark", "system", "light"):
            w.popup.options[key].click()
            self.settle()
            self.assertIs(w.library_view.query, q)
            self.assertTrue(w.popup.options[key].isChecked())
            self.assertEqual(q.text(), "Demo 2")
            self.assertEqual(w.theme, key)
        QTest.keyClick(w.popup.options["light"], Qt.Key_Escape)
        self.assertFalse(w.popup.isVisible())
        config = json.loads(self.settings.read_text("utf-8"))
        self.assertEqual(config, dict(self.pref, appearance="light"))
        w.close()
        other = self.new_window()
        self.assertEqual(
            (other.lang, other.layout_mode, other.theme), ("es", "split", "light")
        )

    def test_single_callbacks_and_navigation(self):
        w = self.win
        with patch.object(w, "choose") as choose:
            w.header.main.click()
            self.settle()
            menu = next(m for m in w.findChildren(QMenu) if m.isVisible())
            menu.actions()[0].trigger()
            menu.hide()
            choose.assert_called_once_with()
        w.home.select(2)
        w.home.open_button.click()
        self.assertEqual(w.selected, self.games[2])
        self.assertEqual(w.page, "detail")
        btn = next(b for b in w.centralWidget().findChildren(Action) if b.kind == "cta")
        with patch.object(w, "rebuild") as build:
            btn.click()
            build.assert_called_once_with(*self.games[2], resume=False)
        for page in ("files", "history", "build"):
            w.project_tab(page)
            self.settle()
            self.assertEqual(w.scroll.horizontalScrollBar().maximum(), 0)
        w.go_back()
        self.assertEqual(w.page, "library")
        w.library_view.grid.click()
        self.assertEqual(w.page, "home")

    def test_work_survives_appearance_change(self):
        started = threading.Event()
        end = threading.Event()

        def fake(src, out, mode, log, cancel, lang, game):
            started.set()
            for i in range(35):
                log(f"Test {i + 1}/35")
            # The GUI test owns the completion event, including on failure.
            # Do not let a slow theme repaint finish the fake job prematurely.
            end.wait()
            return []

        w = self.win
        with patch("gui.run_task", side_effect=fake):
            try:
                w.launch([self.root], "prepare")
                task = w.worker
                self.assertTrue(started.wait(2))
                self.settle()
                panel = w.centralWidget().findChild(BuildPanel)
                cursor = w.console.textCursor()
                cursor.select(cursor.SelectionType.Document)
                w.console.setTextCursor(cursor)
                saved = cursor.selectedText()
                self.assertTrue(saved)
                w.console.verticalScrollBar().setValue(0)
                w.open_appearance()
                w.popup.options["dark"].click()
                self.settle()
                self.assertIs(w.worker, task)
                self.assertIs(w.console, panel.log)
                self.assertEqual(w.console.textCursor().selectedText(), saved)
                self.assertEqual(w.console.verticalScrollBar().value(), 0)
                w.popup.hide()
                w.stopbtn.click()
                self.assertTrue(task.stop.is_set())
            finally:
                end.set()
                until = time.monotonic() + 5
                while w.worker and time.monotonic() < until:
                    loop = QEventLoop()
                    QTimer.singleShot(20, loop.quit)
                    loop.exec()
        self.assertEqual(w.page, "result")
        self.assertTrue(w.was_cancelled)

    def test_widths_empty_library_and_long_names(self):
        w = self.win
        for width, height in [(1440, 900), (1280, 720), (820, 525)]:
            w.resize(width, height)
            w.show_project(*self.games[-1])
            for key in ("build", "history", "files"):
                w.project_tab(key)
                self.settle()
                self.assertEqual(w.scroll.horizontalScrollBar().maximum(), 0)
                self.assertFalse(w.grab().isNull())
            for key in ("library", "pad", "logs", "settings"):
                w.navigate(key)
                self.settle()
                self.assertEqual(w.scroll.horizontalScrollBar().maximum(), 0)
        self.games.clear()
        w.navigate("home")
        self.assertEqual(w.home.projects, [])
        with patch.object(w, "new_project_menu") as choose:
            w.home.open_button.click()
            choose.assert_called_once()
