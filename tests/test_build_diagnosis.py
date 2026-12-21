"""Project reports use the current failed stage and distinguish inventory from errors."""

import tempfile
import unittest
from pathlib import Path

from core import presentation, report
from core.build import store
from tests.spanish import ES


class Diagnosis(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.project = Path(area.name)
        self.port = {"status": "error", "message": ES["see_translator_log"]}
        self.data = {
            "title": "Sample",
            "title_id": "0005000011111111",
            "version": 0,
            "files": 4,
            "bytes": 1024,
            "modules": [
                {
                    "name": "Sample.rpx",
                    "imports": {"sample": ["opt", "a<b"], "empty": []},
                    "declared_import_count": 40,
                }
            ],
            "port": self.port,
        }
        (self.project / "traductor.log").write_bytes(
            b"private trace\n" * 1000
            + b"ValueError: RPX name length or aggregate name budget exceeds limit\r\n"
        )

    def page(self, lang):
        store(self.project / "manifest.json", self.data)
        return presentation.make_report(self.project / "Informe.html", lang).read_text(
            "utf-8"
        )

    def test_limit_with_collapsed_inventory(self):
        for lang, count, reason in [
            ("es", ES["two_imported_names"], ES["internal_limit"]),
            ("en", "Imported names · 2", "internal limit"),
        ]:
            page = self.page(lang)
            self.assertLess(page.index(reason), page.index(count))
            self.assertIn('href="traductor.log"', page)
            self.assertIn("a&lt;b", page)
            self.assertNotIn("empty · 0", page)
            self.assertNotIn("private trace", page)
            self.assertNotIn("<details open", page)
            self.assertNotIn("Functions to implement", page)
        self.assertIn(ES["internal_limit"], report.render(self.data, self.project))

    def test_wrong_stage_or_prior_failure_is_ignored(self):
        with (self.project / "traductor.log").open("a") as out:
            out.write("RuntimeError: <private details>\n")
        page = self.page("en")
        self.assertIn("PowerPC to C translation stopped", page)
        self.assertNotIn("private details", page)
        self.assertNotIn("internal limit", page)
        self.port["message"] = ES["see_compiler_log"]
        (self.project / "compilador.log").touch()
        page = self.page("en")
        self.assertIn("ARM64 compilation stopped", page)
        self.assertNotIn("traductor.log", page)
        self.assertFalse(report.build_failure(self.project, "../traductor.log"))

    def test_pending_names_are_separate(self):
        self.port.update(
            status="pending", issue="missing_imports", missing_imports=["imp_other_fn"]
        )
        page = self.page("en")
        self.assertLess(
            page.index("Functions to implement · 1"), page.index("Imported names · 2")
        )
        self.assertNotIn("internal limit", page)
        self.assertNotIn("<details open", page)
