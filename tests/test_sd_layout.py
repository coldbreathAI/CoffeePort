"""Verify the runtime, ZIP writer and per-game settings use one SD tree."""

import re
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from core import automatic, ports, presentation, review, sd_layout
from core.build import digest


class SDLayout(unittest.TestCase):
    def test_game_folders(self):
        dedicated = "New Super Mario Bros. U + New Super Luigi U"
        for kind, title, folder in (
            ("automatic", "Test™: Zoë / 熱 [00050000DEADBEEF]", "Test Zoë 熱"),
            ("integrated", dedicated, dedicated),
        ):
            with self.subTest(folder=folder), tempfile.TemporaryDirectory() as work:
                root = Path(work)
                expected = f"switch/CoffeePort/games/{folder}/"
                spec = {
                    "type": kind,
                    "folder": "00050000DEADBEEF",
                    "title": title,
                    "title_id": "00050000DEADBEEF",
                    "log_profile": "Test edition",
                    "region": 4,
                    "rpx": "sample.rpx",
                    "layouts": ["pip"],
                    "author": "Local",
                    "port_version": "1.0",
                }
                if spec["type"] == "automatic":
                    source = automatic.source(spec)
                    line = re.search(r"nexo_base_path\[\]=\{([0-9,]+)\}", source)
                    self.assertIsNotNone(line)
                    self.assertEqual(
                        bytes(map(int, line[1].split(","))),
                        ("sdmc:/" + expected.rstrip("/")).encode() + b"\0",
                    )
                for doc in ("ACTUALIZAR.txt", "LEEME.txt"):
                    (root / doc).write_text("Installation", encoding="utf-8")
                nro = root / (folder + ".nro")
                nro.write_bytes(b"fixture")
                game = root / "input"
                entries = {}
                for name in ("code/sample.rpx", "content/level", "meta/iconTex.tga"):
                    path = game / name
                    path.parent.mkdir(parents=True)
                    path.write_bytes(b"sample")
                    entries[name] = digest(path)
                full, update = ports.package(
                    root, game, entries, nro, spec, root, None, lambda: False
                )
                for package in (full, update):
                    self.assertTrue(package.name.startswith(folder + "-"))
                    self.assertTrue(sd_layout.archive_name(package.name))
                    with zipfile.ZipFile(package) as archive:
                        names = {"LEEME.txt", expected + nro.name}
                        if package == full:
                            names.update(expected + "game/" + name for name in entries)
                        self.assertEqual(set(archive.namelist()), names)
                        self.assertIn(expected, archive.read("LEEME.txt").decode())
                with patch.object(
                    review, "library_engines", return_value=[(root, spec)]
                ):
                    screen = review.screen_pack(root, spec["folder"], "pip")
                    with zipfile.ZipFile(screen) as archive:
                        self.assertEqual(
                            archive.namelist(), [expected + "coffeeport-screen.ini"]
                        )
                for lang in ("en", "es"):
                    note = presentation.install_note(
                        {"sd_prefix": expected, "update_zip": update.name}, lang
                    )
                    self.assertIn(expected, note)
                    self.assertIn(".nro", note)

    def test_title_normalization(self):
        for title, expected in (
            ("CON.txt", "_CON.txt"),
            ("LPT¹", "_LPT¹"),
            ("... A? / B ...", "A B"),
            ("Cafe\u0301™®", "Caf\u00e9"),
            ("熱" * 50, "熱" * 21),
            ("", "Game 00050000DEADBEEF"),
        ):
            spec = {"title": title, "title_id": "00050000deadbeef"}
            self.assertEqual(sd_layout.game_name(spec), expected)
            self.assertEqual(
                sd_layout.game_name(dict(spec, author="other", port_version="2.0")),
                expected,
            )

    def test_reject_invalid_names(self):
        for folder in ("", "..", None, 25):
            with (
                self.subTest(folder=folder),
                self.assertRaises((ValueError, TypeError)),
            ):
                sd_layout.prefix({"title": folder})
        for folder in ("", "..", "a/b", r"a\b", "sdmc:", "<invalid>", None):
            invalid = (
                f"switch/CoffeePort/games/{folder}/" if folder is not None else None
            )
            self.assertFalse(sd_layout.installed_path(invalid))
        for name in ("../a.zip", r"C:\a.zip", "bad/*.zip", "CON.zip", None):
            self.assertFalse(sd_layout.archive_name(name))
