"""Keep repository documentation separate from localized distribution assets."""

import tempfile
import unittest
from pathlib import Path

from core.edition import VERSION
from native.package_guides import GUIDES, RESOURCES, runtime_guide
from tests.spanish import ES
from tools.pack import stage_guides


class PackagedGuides(unittest.TestCase):
    def test_desktop_preserves_installed_filenames_and_versions(self):
        with tempfile.TemporaryDirectory() as tmp:
            dist = Path(tmp)
            stage_guides(dist)
            guides = {"README.txt", "LEEME.txt", "FORMATOS.txt"}
            self.assertEqual(
                {p.name for p in dist.iterdir()}, guides | {"TERCEROS.txt"}
            )
            for name in guides:
                self.assertIn(VERSION, (dist / name).read_text("utf-8").splitlines()[0])
            formats = (dist / "FORMATOS.txt").read_text("utf-8")
            for locale in ("en", "es"):
                source = RESOURCES / locale / "formats.txt"
                self.assertIn(source.read_text("utf-8"), formats)
            self.assertEqual(
                (dist / "TERCEROS.txt").read_bytes(),
                (RESOURCES / "THIRD_PARTY_NOTICES.txt").read_bytes(),
            )

    def test_runtime_keeps_both_locales_and_windows_newlines(self):
        for scope in ("automatic", "dedicated"):
            for name in GUIDES:
                with self.subTest(scope=scope, name=name):
                    data = runtime_guide(scope, name)
                    self.assertNotIn(b"\n", data.replace(b"\r\n", b""))
                    text = data.decode("utf-8")
                    self.assertEqual(text.count("Max preload"), 1)
                    self.assertEqual(text.count(ES["maximum_preload"]), 1)
                    self.assertLess(
                        text.index("Max preload"), text.index(ES["maximum_preload"])
                    )

    def test_english_resources_have_no_mixed_navigation(self):
        for source in (RESOURCES / "en").glob("*.txt"):
            with self.subTest(name=source.name):
                self.assertNotRegex(
                    source.read_text("utf-8"),
                    ES["guide_language_pattern"],
                )
