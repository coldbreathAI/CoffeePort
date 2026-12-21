"""Batch imports must preserve valid games when a previous run is incomplete."""

import json
import tempfile
import unittest
from pathlib import Path

from core import build, catalog, library, pipeline, presentation, session_report

if __package__:
    from .spanish import ES
    from .test_pipeline import demo, fixture
else:
    from spanish import ES
    from test_pipeline import demo, fixture


class ImportRecovery(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / "library"
        self.src.mkdir()
        self.out = self.root / "workspace"
        self.logs = []

    def prepare(self, source):
        return pipeline.process(source, self.out, "prepare", self.logs.append)

    def test_incomplete_cached_state_keeps_other_games_in_batch(self):
        first = self.src / "first.wua"
        first.write_bytes(fixture())
        self.prepare(first)
        state = next((self.out / "Datos").glob("*/estado.json"))
        other = self.src / "second.rpx"
        other.write_bytes(demo())
        token = json.loads(state.read_text(encoding="utf-8"))["input"]
        for invalid in ({}, {"input": token}, None, []):
            with self.subTest(state=invalid):
                state.write_text(json.dumps(invalid), encoding="utf-8")
                self.logs.clear()
                [report] = self.prepare(self.src)
                self.assertIn("second.rpx", report.read_text(encoding="utf-8"))
                self.assertTrue(any(ES["incomplete"] in line for line in self.logs))
                self.assertEqual(json.loads(state.read_text(encoding="utf-8")), invalid)

    def test_incomplete_manifest_does_not_break_library(self):
        first = self.src / "standalone.rpx"
        first.write_bytes(demo())
        [report] = self.prepare(first)
        damaged = self.out / "Proyectos" / "0005000012345678-v0-012345abcdef"
        damaged.mkdir()
        (damaged / "Informe.html").write_text("old", encoding="utf-8")
        incomplete = {
            "title": "Incomplete",
            "title_id": "0005000012345678",
            "kind": "base",
            "version": 0,
        }
        for fields in ({}, {"bytes": "bad"}, {"bytes": None}):
            with self.subTest(fields=fields):
                manifest = damaged / "manifest.json"
                manifest.write_text(json.dumps(incomplete | fields), encoding="utf-8")
                library.update(self.out)
                groups = json.loads(
                    (self.out / "Biblioteca.json").read_text(encoding="utf-8")
                )
                self.assertEqual(list(groups), [report.parent.name])

    def test_bad_previous_translation_does_not_stop_sibling(self):
        first = self.src / "first.rpx"
        first.write_bytes(demo())
        [report] = self.prepare(first)
        manifest = report.with_name("manifest.json")
        original = json.loads(manifest.read_text(encoding="utf-8"))
        second = self.src / "second.rpx"
        second.write_bytes(demo())
        for invalid in ([], original | {"translation": "damaged"}):
            with self.subTest(data_type=type(invalid).__name__):
                build.store(manifest, invalid)
                [other] = self.prepare(self.src)
                self.assertIn("second.rpx", other.read_text(encoding="utf-8"))
                self.assertEqual(build.read(manifest), invalid)

    def test_invalid_cached_code_is_not_reported_as_verified(self):
        code = self.out / "Codigo"
        code.mkdir(parents=True)
        source = code / "table.c"
        source.write_text("void f(void) {}\n", encoding="utf-8")
        record = {
            "sha256": "test",
            "title_id": "module",
            "integrity": {source.name: build.digest(source)},
        }
        for invalid in (
            [],
            record,
            record | {"files": 1},
            record | {"files": 1, "integrity": [source.name]},
        ):
            with self.subTest(record=invalid):
                build.store(code / "translation.json", invalid)
                self.logs.clear()
                with self.assertRaisesRegex(RuntimeError, ES["saved_code"]):
                    build.generate_c(
                        self.src / "sample.rpx",
                        self.out,
                        "module",
                        "test",
                        self.logs.append,
                        lambda: False,
                    )
                self.assertFalse(any(ES["verified"] in msg for msg in self.logs))

    def test_invalid_cached_library_is_not_reported_as_verified(self):
        code = self.out / "Codigo"
        code.mkdir(parents=True)
        library_file = code / "libgamecode.a"
        library_file.write_bytes(b"fixture")
        meta = {"sha256": build.digest(library_file), "functions": 1, "objects": 1}
        for invalid in (None, {}, meta, meta | {"pending": "imp_gx2_missing"}):
            with self.subTest(record=invalid):
                build.store(code / "arm64.json", invalid)
                self.logs.clear()
                with self.assertRaisesRegex(RuntimeError, ES["saved_library"]):
                    build.arm64(
                        self.out, {"functions": 1}, self.logs.append, lambda: False
                    )
                self.assertFalse(any(ES["verified_feminine"] in msg for msg in self.logs))

    def test_subfolder_selection_protects_entire_game_before_creating_output(self):
        for folder in ("code", "content", "meta"):
            (self.src / folder).mkdir()
        (self.src / "code/main.rpx").write_bytes(demo())
        for folder in ("code", "content", "meta"):
            with self.subTest(folder=folder):
                output = self.src / f"out-{folder}"
                with self.assertRaises((ValueError, RuntimeError)):
                    pipeline.process(
                        self.src / folder, output, "prepare", self.logs.append
                    )
                self.assertFalse(output.exists())

    def test_repeated_single_inputs_are_coalesced_by_mode(self):
        for name, data in (("disk.wua", fixture()), ("standalone.rpx", demo())):
            with self.subTest(name=name):
                path = self.src / name
                path.write_bytes(data)
                first, second = (path, "prepare", None), (path, "port", None)
                jobs = [first, first, second, first, second]
                self.assertEqual(list(catalog.grouped_selection(jobs)), [first, second])

    def test_desktop_report_brand_preserves_runtime_log_identity(self):
        source = self.src / "sample.rpx"
        source.write_bytes(demo())
        [report] = self.prepare(source)
        log = self.src / "sample.log"
        log.write_text("[nexo] Demo, Nexo 0.1.3, build QA\n", encoding="utf-8")
        sessions = session_report.analyze(
            log, self.out, self.logs.append, lambda: False
        )
        self.assertIn("CoffeePort 0.1.3", sessions.read_text(encoding="utf-8"))
        self.assertNotIn("Nexo", sessions.read_text(encoding="utf-8"))
        for item in (report, sessions):
            localized = [presentation.make_report(item, lang) for lang in ("es", "en")]
            for path in (item, self.out / "Biblioteca.html", *localized):
                self.assertIn("CoffeePort", path.read_text(encoding="utf-8"))
