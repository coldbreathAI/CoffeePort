"""Audit release enrollment, build provenance and bilingual navigation."""

import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import Qt
from PySide6.QtWidgets import QApplication, QLabel, QPushButton

from core import knowledge, knowledge_stamp, memory, ports, tasks
from core.build import store
from gui import Studio
from tests.spanish import ES
from tools import learn


class CatalogTests(unittest.TestCase):
    def test_release_and_engine_scope(self):
        actual = knowledge.validate_release()
        self.assertEqual(actual, knowledge_stamp.ENGINES)
        for folder, spec in ports.engines():
            picture = knowledge.snapshot(spec, folder.name)
            # A neutral engine has no selected RPX. Only a matching executable
            # may inherit a repair derived from a particular return address.
            common = {r["id"] for r in spec["repairs"] if not r.get("rpx_sha256")}
            bound = {
                r["id"]: r["rpx_sha256"] for r in spec["repairs"] if r.get("rpx_sha256")
            }
            for digest in {spec.get("sha256"), *bound.values(), "0" * 64}:
                selected = knowledge.snapshot(dict(spec, sha256=digest), folder.name)
                matches = {key for key, sha in bound.items() if sha == digest}
                self.assertEqual(set(selected["rules"]), common | matches)
                self.assertEqual(set(selected["included"]) & bound.keys(), matches)
            if knowledge.scope(spec) == "auto":
                self.assertIn("preinit_completion", bound)
                self.assertNotIn("preinit_completion", picture["rules"])
            self.assertNotIn("game_data", picture["included"])
            self.assertIn("shader_prep", picture["included"])
            self.assertEqual(
                "light_map" in picture["included"], knowledge.scope(spec) == "mario"
            )
            self.assertEqual(
                "erreula_dynamic" in picture["included"],
                knowledge.scope(spec) == "auto",
            )
            self.assertIn(
                "Shaders".lower(), knowledge.describe(picture, "es")[0].lower()
            )

    def test_unverified_data_cannot_supply_a_new_solution(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "catalog.json"
            original = json.loads(knowledge.CATALOG.read_bytes())
            with patch.object(knowledge, "CATALOG", path):
                path.write_bytes(b"{}")
                self.assertRaises(ValueError, knowledge.load)
                original["entries"][0]["command"] = "invalid"
                store(path, original)
                self.assertRaises(ValueError, knowledge.load, sealed=False)

    def test_reject_untested_or_removed_fixes(self):
        entries = knowledge.load()
        engines = knowledge.validate_release()
        with patch.object(learn, "logic_hash", return_value="new"):
            self.assertRaises(ValueError, learn.check_history, entries, engines)
        self.assertRaises(
            ValueError, learn.check_history, entries, dict(engines, auto="new")
        )
        entries.pop("light_map")
        self.assertRaises(ValueError, learn.check_history, entries, engines)
        self.assertRaises(
            ValueError, learn.local_tests, {"tests.test_unknown.Case.test_missing"}
        )

    def test_catalog_translations_are_bound_to_entry_ids_and_the_seal(self):
        raw = knowledge.CATALOG.read_bytes()
        translated = knowledge.SPANISH_CATALOG.read_bytes()
        self.assertNotIn(b"\r", raw)
        self.assertNotIn(b"\r", translated)
        entries = knowledge.load()
        english = json.loads(raw)["entries"]
        spanish = json.loads(translated)["entries"]
        self.assertEqual(set(entries), set(spanish))
        for item in english:
            key = item["id"]
            self.assertEqual(set(spanish[key]), {"title", "detail"})
            for field in ("title", "detail"):
                self.assertIsInstance(item[field], str)
                self.assertEqual(
                    entries[key][field], {"en": item[field], "es": spanish[key][field]}
                )
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "catalog.json"
            with patch.object(knowledge, "SPANISH_CATALOG", path):
                data = json.loads(translated)
                data["entries"]["light_map"]["title"] = "Changed title"
                store(path, data)
                self.assertRaises(ValueError, knowledge.load)
                self.assertEqual(
                    knowledge.load(sealed=False)["light_map"]["title"]["es"],
                    "Changed title",
                )
                data["entries"]["unknown"] = data["entries"].pop("light_map")
                store(path, data)
                self.assertRaises(ValueError, knowledge.load, sealed=False)
                path.write_bytes(
                    translated.replace(b'"labels":', b'"labels": {}, "labels":')
                )
                self.assertRaises(ValueError, knowledge.load, sealed=False)

    def registration(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        entry = root / "entry.json"
        new = dict(knowledge.load()["repeat_guard"], id="test_new_entry")
        store(entry, new)
        originals = {}
        for module, name, filename in (
            (knowledge, "CATALOG", "catalog.json"),
            (knowledge, "SPANISH_CATALOG", "catalog.es.json"),
            (learn, "STAMP", "stamp.py"),
        ):
            path = root / filename
            originals[path] = getattr(module, name).read_bytes()
            path.write_bytes(originals[path])
            self.enterContext(patch.object(module, name, path))
        return entry, originals

    def test_registration_rolls_back_after_failing_tests(self):
        entry, originals = self.registration()

        def fail(entries):
            self.assertEqual(entries["test_new_entry"], json.loads(entry.read_bytes()))
            for path in (knowledge.CATALOG, knowledge.SPANISH_CATALOG):
                self.assertNotEqual(path.read_bytes(), originals[path])
                self.assertNotIn(b"\r", path.read_bytes())
            raise ValueError("test failed")

        with (
            patch.object(learn, "run_tests", side_effect=fail),
            self.assertRaisesRegex(ValueError, "test failed"),
        ):
            learn.process(True, entry)
        for path, before in originals.items():
            self.assertEqual(path.read_bytes(), before)

    def test_registration_rolls_back_if_writing_the_translation_fails(self):
        entry, originals = self.registration()
        write = learn.atomic_write

        def fail_translation(path, data):
            if path == knowledge.SPANISH_CATALOG:
                catalog = knowledge.CATALOG
                self.assertNotEqual(catalog.read_bytes(), originals[catalog])
                raise OSError("translation write failed")
            write(path, data)

        with (
            patch.object(learn, "atomic_write", side_effect=fail_translation),
            self.assertRaisesRegex(OSError, "translation write failed"),
        ):
            learn.process(True, entry)
        for path, before in originals.items():
            self.assertEqual(path.read_bytes(), before)

    def test_registration_rejects_an_incomplete_translation(self):
        entry, originals = self.registration()
        item = json.loads(entry.read_bytes())
        del item["detail"]["es"]
        store(entry, item)
        with self.assertRaisesRegex(ValueError, "English and Spanish"):
            learn.process(True, entry)
        for path, before in originals.items():
            self.assertEqual(path.read_bytes(), before)

    def test_same_service_for_different_games_without_exporting_private_data(self):
        import io

        from core import review, session_report

        kit = next(s for _, s in ports.engines() if s.get("type") == "automatic")
        rule = next(r for r in kit["repairs"] if r["id"] == "erreula_dynamic")
        symbol = rule["dynamic"].removesuffix(" (func)")
        for tid in ["0005000011111111", "0005000022222222"]:
            profile = f"Wii U {tid} v0"
            header = f"[nexo] {profile}, Nexo 0.4.1, build Test\n"
            signal = (
                header
                + f"[dynload] FindExport({symbol}, func) not implemented\n"
                + "FATAL: indirect branch to unknown address 00000000 (lr=02836334 ctr=00000000)\n"
                + '[crash] abort() called in thread "Game", frame 0\n'
            ).encode()
            s = session_report._parse(
                io.BytesIO(signal), "private.log", len(signal), lambda: False
            )
            self.assertEqual(
                review.inspect_sessions([s], dict(kit, log_profile=profile))["fixes"],
                ["erreula_dynamic"],
            )
            self.assertNotIn(tid, knowledge.CATALOG.read_text("utf-8"))
            self.assertNotIn(tid, knowledge.SPANISH_CATALOG.read_text("utf-8"))


class MemoryScreen(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def test_local_reports_and_navigation(self):
        with tempfile.TemporaryDirectory() as temp:
            p = Path(temp)
            settings = p / "settings.json"
            store(settings, {"lang": "es", "output": temp, "artwork": False})
            kit, spec = next(
                (k, s) for k, s in ports.engines() if knowledge.scope(s) == "mario"
            )
            log = p / "session.log"
            log.write_text(
                f"[nexo] {spec['log_profile']}, Nexo 0.1.1, build test\n[dk] unsupported GX2 surface format 0x823\n[game] exit(0)\n",
                encoding="utf-8",
            )
            tasks.run_task(log, p, "logs", lambda _: None, lambda: False, "es")
            self.assertEqual(memory.Journal(p).cases(p)[0]["category"], "available")
            w = Studio(config=settings)
            try:
                w.setAttribute(Qt.WA_DontShowOnScreen, True)
                w.resize(980, 710)
                w.show()
                w.navigate("logs")

                def click(text):
                    self.app.processEvents()
                    b = next(
                        b
                        for b in w.centralWidget().findChildren(QPushButton)
                        if b.text().strip() == text
                    )
                    b.click()
                    self.app.processEvents()

                click(ES["repair_history"])
                self.assertEqual(w.page, "knowledge")
                self.assertTrue(
                    any(
                        ES["dim_characters"] in l.text()
                        for l in w.centralWidget().findChildren(QLabel)
                    )
                )
                click(ES["repairs"])
                click(ES["all_changes"])
                click(ES["next"])
                self.assertEqual(w.memory_page, 1)
                w.change_lang("en")
                click("Previous")
                self.assertEqual(w.memory_page, 0)
                w.show_knowledge("engine", knowledge.snapshot(spec, kit.name))
                self.app.processEvents()
                self.assertEqual(w.scroll.horizontalScrollBar().maximum(), 0)
                self.assertEqual(w.memory_tab, "engine")
                w.go_back()
                self.assertEqual(w.page, "logs")
            finally:
                w.close()
                w.deleteLater()
