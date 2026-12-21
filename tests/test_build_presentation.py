"""Synthetic projects only. No account data, console logs or live workspace."""

import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import presentation, report
from core.build import store
from tests.spanish import ES


class ProjectView(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.workspace = Path(area.name)
        self.folder = (
            self.workspace / "Proyectos" / "0005000011111111-v0-abcdef012345-port02"
        )
        self.folder.mkdir(parents=True)
        self.data = {
            "title": "Sample",
            "title_id": "0005000011111111",
            "version": 0,
            "kind": "base",
            "format": "WUA",
            "files": 4,
            "bytes": 1048576,
            "modules": [{"name": "sample.rpx", "sha256": "a" * 64}],
            "translation": {"functions": 60, "arm64": True},
            "port": {
                "engine": "generic",
                "status": "pending",
                "issue": "missing_imports",
            },
        }
        self.port = self.data["port"]

    def html(self, lang):
        store(self.folder / "manifest.json", self.data)
        return presentation.make_report(self.folder / "Informe.html", lang).read_text(
            "utf-8"
        )

    def package(self):
        location = self.folder / "Switch2"
        location.mkdir()
        self.port.update(
            status="ready",
            issue="",
            zip="Switch2/Full.zip",
            update_zip="Switch2/Update.zip",
        )
        for key in ("zip", "update_zip"):
            (self.folder / self.port[key]).touch()

    def test_only_final_unresolved_imports_count(self):
        symbol = "imp_sample_Required"
        self.port["missing_imports"] = [symbol, symbol, 7, None, ""]
        self.data["modules"][0]["hle"] = {"unmatched": {"sample": ["incidental"]}}
        self.assertEqual(
            presentation.project_state(self.data, self.folder), "missing_imports"
        )
        for lang, text in (
            ("en", "one Wii U function"),
            ("es", ES["one_wii_u_function"]),
        ):
            page = self.html(lang)
            self.assertIn(text, page)
            self.assertEqual(page.count(symbol), 1)
            self.assertNotIn("incidental", page)
            self.assertNotRegex(page.casefold(), ES["package_or_profile_pattern"])

    def test_display_missing_symbols_as_text(self):
        self.port["missing_imports"] = ["imp_sample_Test", "<script>unsafe()</script>"]
        for page in [
            self.html("en"),
            self.html("es"),
            report.render(self.data, self.folder),
        ]:
            self.assertIn("&lt;script&gt;", page)
            self.assertNotIn("<script>", page)
            self.assertIn("imp_sample_Test", page)
        self.assertIn("2 Wii U functions", self.html("en"))
        self.assertIn(ES["two_wii_u_functions"], self.html("es"))

    def test_built_is_not_hardware_validation(self):
        self.package()
        for engine in ("generic", "specific"):
            self.port["engine"] = engine
            for lang, built, warning, mode in [
                ("es", ES["package_generated"], ES["testing_required"], ES["automatic"]),
                ("en", "Package built", "still need testing", "Automatic"),
            ]:
                page = self.html(lang)
                self.assertIn(built, page)
                self.assertIn(warning, page)
                self.assertEqual(mode in page, engine == "generic")
                self.assertIn("Switch2/Full.zip", page)
                self.assertIn("Switch2/Update.zip", page)
                self.assertNotRegex(
                    page.casefold(), ES["build_ready_pattern"]
                )
        self.assertIn(ES["testing_required"], report.render(self.data, self.folder))
        (self.folder / self.port["update_zip"]).unlink()
        self.assertIn("Only the full", self.html("en"))
        self.assertNotIn("Switch2/Update.zip", self.html("es"))
        (self.folder / self.port["zip"]).unlink()
        self.assertEqual(presentation.project_state(self.data, self.folder), "error")
        self.assertNotIn("Package built", self.html("en"))

    def test_error_and_addons_take_priority(self):
        self.port.update(status="error", missing_imports=["old_symbol"])
        self.assertEqual(presentation.project_state(self.data, self.folder), "error")
        self.assertNotIn("old_symbol", self.html("en"))
        for kind in ("dlc", "module", "update"):
            self.data["kind"] = kind
            self.assertEqual(presentation.project_state(self.data, self.folder), kind)

    def test_desktop_results_and_multiple_games(self):
        if sys.platform.startswith("linux") and not os.getenv("DISPLAY"):
            os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
        try:
            from gui import (
                QApplication,
                QComboBox,
                QLabel,
                QPushButton,
                Qt,
                Studio,
                review,
            )
        except ImportError as exc:
            self.skipTest(str(exc))
        app = QApplication.instance() or QApplication([])
        config = self.workspace / "settings.json"
        store(config, {"output": str(self.workspace)})
        window = Studio(config=config)
        self.addCleanup(window.close)
        window.setAttribute(Qt.WA_DontShowOnScreen, True)
        window.show()
        window.resize(820, 600)
        window.selected = (self.folder, self.data)
        window.navigate("detail")
        self.port["missing_imports"] = ["imp_sample_A", "imp_sample_B"]

        def contents():
            app.processEvents()
            app.processEvents()
            self.assertEqual(window.scroll.horizontalScrollBar().maximum(), 0)
            main = window.centralWidget()
            return "\n".join(
                x.text()
                for typ in (QLabel, QPushButton)
                for x in main.findChildren(typ)
            )

        for lang, missing, action in [
            ("en", "Missing functions", "Check again"),
            ("es", ES["missing_functions"], ES["check_again"]),
        ]:
            window.change_lang(lang)
            text = contents()
            self.assertIn(missing, text)
            self.assertIn(action, text)
            self.assertNotRegex(text.casefold(), ES["profile_or_experimental_pattern"])
        with patch("core.memory.resumable", return_value=True):
            for lang, action in [("en", "Resume port"), ("es", ES["continue_port"])]:
                window.change_lang(lang)
                self.assertIn(action, contents())
                btn = next(
                    b for b in window.centralWidget().findChildren(QPushButton)
                    if b.accessibleName() == action and b.objectName() == "primary"
                )
                with patch.object(window, "rebuild") as build:
                    btn.click()
                    build.assert_called_once_with(self.folder, self.data, resume=True)
        self.package()
        for lang, built in [("es", ES["package_generated"]), ("en", "Package built")]:
            window.change_lang(lang)
            self.assertIn(built, contents())
        games = [("A", "A"), ("Long title " * 16, "B")]
        with patch.object(review, "screen_games", return_value=games):
            window.navigate("pad")
            window.centralWidget().findChild(QComboBox).setCurrentIndex(1)
            window.set_layout("split")
            window.change_lang("es")
            contents()
            self.assertEqual(
                window.centralWidget().findChild(QComboBox).currentData(), "B"
            )
