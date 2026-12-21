"""Verify the frozen app identity without modifying the installed program."""

import shutil
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from xml.etree import ElementTree

from PIL import Image

from tools import brand, pack
from tools.setup import build


class WindowsBrand(unittest.TestCase):
    def test_icon_assets(self):
        ico = build.PROJECT / "tools/coffeeport.ico"
        self.assertEqual(ico.read_bytes(), brand.ico_bytes())
        with Image.open(ico) as image:
            self.assertEqual(image.ico.sizes(), {(n, n) for n in brand.SIZES})
            for n in brand.SIZES:
                tile = image.ico.getimage((n, n))
                self.assertEqual(tile.getpixel((0, 0))[3], 0)
                self.assertEqual(tile.getpixel((n // 2, n // 2))[3], 255)
        header = build.PROJECT / "native/launcher/brand.h"
        self.assertEqual(header.read_text("ascii"), brand.header())
        with tempfile.TemporaryDirectory() as work:
            jpg = Path(work) / "CoffeePort.jpg"
            brand.nro_icon(jpg)
            with Image.open(jpg) as console:
                self.assertEqual((console.format, console.mode), ("JPEG", "RGB"))
                self.assertEqual(console.size, (256, 256))
                self.assertNotIn("progressive", console.info)
                # The white rim and symbol must survive the console JPEG.
                for pos in ((5, 5), (128, 128), (185, 128)):
                    self.assertGreater(min(console.getpixel(pos)), 235)
                # Open space inside the U and the bottom edge show water.
                for pos in ((94, 122), (100, 235)):
                    red, green, blue = console.getpixel(pos)
                    self.assertLess(red, 110)
                    self.assertGreater(blue, green)
                    self.assertGreater(green - red, 45)

    def test_distribution(self):
        with tempfile.TemporaryDirectory() as work:
            target = Path(work)
            app = target / "CoffeePort"
            runtime = app / "_internal"
            for name in build.ASSET_FILES:
                asset = runtime / "coffee_assets" / name
                asset.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(build.ASSETS / name, asset)
            icon = runtime / "tools/coffeeport.ico"
            icon.parent.mkdir()
            icon.write_bytes(brand.ico_bytes())
            (app / "CoffeePort.exe").write_bytes(b"fixture")
            files = build.inventory(app)
            self.assertEqual([n for n in files if "/" not in n], ["CoffeePort.exe"])
            (app / "Nexo.exe").touch()
            with self.assertRaises(ValueError):
                build.inventory(app)
            with patch.object(pack, "CANDIDATE", target):
                metadata = pack.version_file(build.VERSION).read_text(encoding="utf-8")
            self.assertIn("'OriginalFilename', 'CoffeePort.exe'", metadata)
            self.assertIn("'InternalName', 'CoffeePort'", metadata)
            setup = ElementTree.parse(build.HERE / "setup.manifest")
            assembly = setup.find("{urn:schemas-microsoft-com:asm.v1}assemblyIdentity")
            self.assertEqual(assembly.attrib["name"], "CoffeePort.Setup")
