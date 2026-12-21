"""Progress must describe real work even with a long tail of small game files."""

import errno
import tempfile
import unittest
import zipfile
from itertools import count
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

from core import delivery, pipeline, ports, presentation, report
from core.build import digest, store
from core.presentation import ZIP_STAGES, ZipMeter, short_progress, zip_step
from tests.spanish import ES


class ZipProgress(unittest.TestCase):
    def test_shader_sources_remain_distinct_from_console_compilation(self):
        message = "Shaders · GFD 780 · PS 479 · VS 722 · SD +2616315 B"
        for lang in ("en", "es"):
            result = short_progress(message, lang)
            for value in ("780", "479", "722"):
                self.assertIn(value, result)
            self.assertNotIn("100%", result)
            self.assertNotIn("compiled", result)
            self.assertIn("GFD", result)
            self.assertNotIn("files" if lang == "en" else ES["files"], result)

    def test_shader_receipt(self):
        full, update = self.package()
        details = dict(self.spec, release="1", name="Example", functions=8, imports=12)
        shaders = {
            "scanned": True,
            "gfd": 720,
            "pixel": 315,
            "vertex": 0,
            "bytes": 12345,
        }
        receipt = {
            "full": full.name,
            "update": update.name,
            "nro_sha256": digest(self.nro),
            "shader_sources": shaders,
        }
        port = ports.result(self.stage, details, receipt)
        self.assertEqual(report.shader_summary(port), (720, 315, 0))
        data = {
            "kind": "base",
            "title": "Example",
            "title_id": "0005000011111111",
            "version": 0,
            "files": 5,
            "bytes": 5400000,
            "port": port,
            "modules": [],
            "warnings": [],
            "format": "Folders",
        }
        path = pipeline.publish(self.dest, data)
        self.assertIn(ES["graphics_preparation"], path.read_text("utf-8"))
        for lang, label in (("en", "Pixel sources"), ("es", ES["pixel_sources"])):
            page = presentation.make_report(path, lang).read_text("utf-8")
            self.assertIn(label, page)
            self.assertIn("315", page)
        for changes in ({"scanned": False}, {"gfd": -1}, {"pixel": 4097}, {"bytes": 4}):
            self.assertIsNone(
                report.shader_summary({"shader_sources": shaders | changes})
            )
        self.assertIsNone(report.shader_summary({}))

    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.root = Path(area.name)
        self.log = []
        self.game = self.root / "game"
        self.dest = self.root / "project"
        self.stage = self.dest / "Switch2"
        self.stage.mkdir(parents=True)
        self.spec = {
            "folder": "Test",
            "title": "Test",
            "author": "Local",
            "port_version": "1",
        }
        self.nro = self.root / "Test.nro"
        self.nro.write_bytes(b"demo" * 2048)
        for name in ("LEEME.txt", "ACTUALIZAR.txt"):
            (self.root / name).write_text("Example", encoding="utf-8")
        for name, body in (
            ("code/test.rpx", b"sample"),
            ("meta/iconTex.tga", b"icon"),
            ("content/a", b"x" * (5 << 20)),
            ("content/b", b""),
            ("content/c", b"last"),
        ):
            f = self.game / name
            f.parent.mkdir(exist_ok=True, parents=True)
            f.write_bytes(body)

    def package(self, stop=lambda: False):
        pipeline.verify_files(self.game, self.dest, self.log.append, stop)
        self.entries = ports.inventory(self.dest / "Archivos.sha256", self.game)
        return ports.package(
            self.stage,
            self.game,
            self.entries,
            self.nro,
            self.spec,
            self.root,
            self.log.append,
            stop,
        )

    def events(self, phase):
        return [s for s in self.log if s.startswith(ZIP_STAGES[phase][1] + " · ")]

    def test_completed_file_counts_for_both_archives_and_languages(self):
        # All files fit before the old 512 MiB reporting threshold.
        with patch.object(presentation, "time", SimpleNamespace(monotonic=lambda: 1)):
            full, update = self.package()
        for phase in (
            "source",
            "write_full",
            "verify_full",
            "write_update",
            "verify_update",
        ):
            first, last = self.events(phase)
            for idx, lang in enumerate(("en", "es")):
                self.assertEqual(
                    zip_step(short_progress(first, lang)), (ZIP_STAGES[phase][idx], 0)
                )
                text = short_progress(last, lang)
                self.assertEqual(zip_step(text), (ZIP_STAGES[phase][idx], 1000))
                if phase.endswith("update"):
                    self.assertNotIn("5/5", text)
                else:
                    self.assertTrue(
                        text.endswith(("Game files 5/5", ES["game_files_complete"]))
                    )
        for path, size in ((full, 7), (update, 2)):
            with zipfile.ZipFile(path) as z:
                self.assertEqual(len(z.namelist()), size)
                self.assertEqual(
                    z.getinfo("switch/CoffeePort/games/Test/Test.nro").compress_type,
                    zipfile.ZIP_DEFLATED,
                )
                self.assertIsNone(z.testzip())

    def test_ratio_tracks_large_files_before_they_close(self):
        with patch.object(
            presentation, "time", SimpleNamespace(monotonic=count().__next__)
        ):
            self.package()
        for phase in ("source", "write_full", "verify_full"):
            messages = self.events(phase)
            values = [zip_step(s)[1] for s in messages]
            self.assertEqual(values, sorted(values))
            self.assertTrue(any(390 <= v <= 410 for v in values))
            self.assertEqual(values.count(1000), 1)
            self.assertEqual(sum(m.endswith("5/5") for m in messages), 1)
            self.assertTrue(
                next(m for m in messages if zip_step(m)[1] >= 390).endswith("1/5")
            )

    def test_small_tail_does_not_spam_console_or_miss_last_file(self):
        with patch.object(presentation, "time", SimpleNamespace(monotonic=lambda: 10)):
            meter = ZipMeter(self.log.append, "write_full", 8 * (1 << 30) + 2631, 4462)
            meter.advance(8 << 30)
            for _ in range(1831):
                meter.file_done()
            for _ in range(2631):
                meter.advance(1)
                meter.file_done()
            meter.finish()
        self.assertEqual(len(self.log), 2)
        self.assertTrue(short_progress(self.log[-1], "en").endswith("4462/4462"))
        self.assertIn("100%", self.log[-1])

    def test_failed_or_cancelled_verification_has_no_false_completion(self):
        full, _ = self.package()
        changed = dict(self.entries)
        changed["meta/iconTex.tga"] = "0" * 64
        prefix = "switch/CoffeePort/games/Test/"
        help_text = ports.package_help(self.root / "LEEME.txt", self.spec)
        for entries, error, cancel in (
            (changed, RuntimeError, lambda: False),
            (self.entries, InterruptedError, lambda: True),
        ):
            self.log.clear()
            with self.assertRaises(error):
                ports.verify_zip(
                    full, self.nro, prefix, entries, help_text, cancel, self.log.append
                )
            self.assertTrue(self.log)
            self.assertFalse(any("100%" in s or s.endswith("5/5") for s in self.log))

    def test_destination_copy_and_checksum_have_separate_counters(self):
        full, update = self.package()
        result = {
            "kind": "game",
            "path": self.dest / "Informe.html",
            "data": {
                "title": "Demo",
                "title_id": "0005000000111122",
                "port": {
                    "status": "ready",
                    "zip": str(full),
                    "update_zip": str(update),
                },
            },
        }
        store(
            self.stage / "compilacion.json",
            {"full_sha256": digest(full), "update_sha256": digest(update)},
        )
        with patch.object(
            delivery.os, "link", side_effect=OSError(errno.EXDEV, "EXDEV")
        ):
            exported = delivery.publish(result, self.root / "out", log=self.log.append)
        for source, target in zip((full, update), exported, strict=True):
            self.assertEqual(digest(source), digest(target))
        for phase in ("copy_full", "export_full", "copy_update", "export_update"):
            self.assertEqual(zip_step(self.events(phase)[-1])[1], 1000)
        self.log.clear()
        self.assertNotEqual(
            delivery.zip_digest(
                full, lambda: False, self.log.append, "hash_full", "f" * 64
            ),
            "f" * 64,
        )
        self.assertFalse(any("100%" in s for s in self.log))

    def test_desktop_uses_bytes_not_the_file_index(self):
        from gui import Studio

        for lang in ("en", "es"):
            ui = SimpleNamespace(
                worker=SimpleNamespace(stop=SimpleNamespace(is_set=lambda: False)),
                bar=Mock(),
                console=Mock(),
                step=Mock(),
                last_message="",
            )
            with patch.object(
                presentation, "time", SimpleNamespace(monotonic=count().__next__)
            ):
                meter = ZipMeter(
                    lambda s, w=ui, language=lang: Studio.progress(
                        w, short_progress(s, language)
                    ),
                    "write_full",
                    1000,
                    1,
                )
                meter.advance(875)
                ui.bar.setRange.assert_called_with(0, 1000)
                ui.bar.setValue.assert_called_with(875)
                self.assertTrue(ui.last_message.endswith("0/1"))
                for _ in range(125):
                    meter.advance(1)
                meter.file_done()
                meter.finish()
            ui.bar.setValue.assert_called_with(1000)
            self.assertTrue(ui.last_message.endswith("1/1"))
            self.assertLessEqual(ui.console.appendPlainText.call_count, 5)
