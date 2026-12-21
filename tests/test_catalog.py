"""Test recognition, metadata and TMD parsing with synthetic data."""

import hashlib
import struct
import tempfile
import unittest
from pathlib import Path

from core import catalog, packages

if __package__:
    from .spanish import ES
    from .test_rpx import module
else:
    from spanish import ES
    from test_rpx import module


_BASE = "00050000ABCD1234"
_UPDATE = "0005000EABCD1234"
_DLC = "0005000CABCD1234"


class Fixture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, name, data):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data.encode("utf-8") if isinstance(data, str) else data)
        return path

    def title(self, name, tid):
        root = self.root / name
        (root / "content").mkdir(parents=True)
        self.write(
            root / "meta/meta.xml",
            f"""<meta xmlns="urn:fixture">
          <title_id>{tid.lower()}</title_id><title_version>32</title_version>
          <longname_en>Sample</longname_en><longname_es>{ES["catalog_title_with_whitespace"]}</longname_es><product_code>TEST-0001</product_code>
          <region>00000004</region></meta>\0\0""",
        )
        if tid != _DLC:
            self.write(
                root / "code/app.xml",
                f"""<app><title_id>{tid}</title_id>
              <title_version>0020</title_version></app>""",
            )
        if tid == _BASE:
            self.write(root / "code/zmain.rpx", module(True))
            self.write(root / "code/a.rpl", module())
        return root


class CatalogTests(Fixture):
    def test_signatures_override_extensions(self):
        for expected, data in (
            ("WUA", bytes(150) + bytes.fromhex("61bf3a01169f52d6")),
            ("WUD", bytes(65536) + bytes.fromhex("cc549eb9")),
            ("WUX", b"WUX0" + struct.pack("<I", 0x1099D02E) + bytes(24)),
            ("ZIP", b"PK\x03\x04"),
            ("ZIP", b"PK\x05\x06"),
            ("7z", b"7z\xbc\xaf\x27\x1c"),
            ("RAR", b"Rar!\x1a\x07\x01\x00"),
            ("RPX", module(True)),
        ):
            with self.subTest(expected=expected):
                path = self.write("renamed.iso", data)
                self.assertEqual(catalog.sniff(path), expected)
                self.assertEqual(list(catalog.discover(path)), [(expected, path)])
        self.assertEqual(catalog.sniff(self.write("lib.RPL", module())), "RPL")
        with self.assertRaises(ValueError):
            catalog.sniff(self.write("truncated.wua", bytes.fromhex("61bf3a01169f52d6")))

    def test_nested_scan_stops_at_each_title_and_first_volume(self):
        base = self.title("library/retail/title", _BASE)
        self.write(base / "content/resources.zip", b"PK\x03\x04")
        volume = self.write("library/volumes/test.part01.rar", b"Rar!\x1a\x07")
        self.write("library/volumes/test.part02.rar", b"Rar!\x1a\x07")
        split = self.write("library/other/test.7z.001", b"7z\xbc\xaf\x27\x1c")
        self.write("library/other/test.7z.002", b"7z\xbc\xaf\x27\x1c")
        self.write("library/.cache/hidden.zip", b"PK\x03\x04")
        self.write("library/__MACOSX/other.zip", b"PK\x03\x04")
        ignored = self.write("library/output/saved.zip", b"PK\x03\x04").parent
        self.write("library/unrelated.iso", b"placeholder")
        found = list(catalog.discover(self.root, ignore=ignored))
        self.assertCountEqual(found, [(ES["folder"], base), ("RAR", volume), ("7z", split)])

    def test_base_update_and_dlc_are_identified_separately(self):
        roots = [self.title("base", _BASE), self.title("update", _UPDATE), self.title("extra", _DLC)]
        found = list(catalog.discover(self.root))
        self.assertCountEqual(found, [(ES["folder"], root) for root in roots])
        inspected = [catalog.inspect(path, fmt) for fmt, path in found]
        reports = {r["kind"]: r for r in inspected}
        self.assertEqual(
            {key: r["title_id"] for key, r in reports.items()},
            {"base": _BASE, "update": _UPDATE, "dlc": _DLC},
        )
        for name, result in reports.items():
            with self.subTest(name=name):
                self.assertEqual(result["version"], 32)
                self.assertEqual(result["title"], ES["catalog_title"])
                self.assertEqual(result["product_code"], "TEST-0001")
                self.assertEqual(result["region"], "00000004")
                if name != "base":
                    self.assertEqual(result["modules"], [])
                    self.assertTrue(result["warnings"])
        base = reports["base"]
        self.assertEqual(base["warnings"], [])
        self.assertEqual(base["format"], ES["folder"])
        self.assertEqual(base["files"], 4)
        self.assertEqual(base["bytes"], sum(f.stat().st_size for f in roots[0].rglob("*") if f.is_file()))
        self.assertEqual([m["name"] for m in base["modules"]], ["zmain.rpx", "a.rpl"])
        self.assertEqual(base["modules"][0]["hle"]["function_count"], 3)

    def test_selecting_a_title_component_resolves_the_game(self):
        root = self.title("base", _BASE)
        for subpath in (
            "code",
            "content",
            "meta",
            "code/app.xml",
            "meta/meta.xml",
            "code/zmain.rpx",
            "code/a.rpl",
        ):
            with self.subTest(subpath=subpath):
                self.assertEqual(list(catalog.discover(root / subpath)), [(ES["folder"], root)])

    def test_selecting_a_dlc_folder_without_code(self):
        root = self.title("extra", _DLC)
        self.write(root / "content/asset.zip", b"PK\x03\x04")
        for folder in ("content", "meta"):
            with self.subTest(folder=folder):
                self.assertEqual(list(catalog.discover(root / folder)), [(ES["folder"], root)])

    def test_fallback_title_prefers_main_module(self):
        root = self.title("base", _BASE)
        (root / "meta/meta.xml").unlink()
        result = catalog.inspect(root, ES["folder"])
        self.assertEqual(result["title"], "zmain")
        self.assertTrue(result["warnings"])

    def test_one_broken_archive_does_not_hide_other_titles(self):
        broken = self.write("library/0broken.wua", b"incomplete")
        valid = self.title("library/title", _BASE)
        warnings = []
        found = list(catalog.discover(self.root, warn=warnings.append))
        self.assertEqual(found, [(ES["folder"], valid)])
        self.assertTrue(any(broken.name in text for text in warnings))
        with self.assertRaises(ValueError):
            list(catalog.discover(broken))

    def test_loose_module_and_unknown_file(self):
        path = self.write("lib.rpl", module())
        result = catalog.inspect(path, "RPL")
        self.assertEqual((result["kind"], result["title"], result["files"]), ("module", "lib", 1))
        self.assertTrue(result["warnings"])
        with self.assertRaises(ValueError):
            list(catalog.discover(self.write("unknown.zip", "synthetic")))
        with self.assertRaises(ValueError):
            list(catalog.discover(self.root / "missing"))

    def test_conflicting_or_malformed_identifiers(self):
        game = self.title("base", _BASE)
        self.write(game / "code/app.xml", f"<app><title_id>{_UPDATE}</title_id></app>")
        with self.assertRaisesRegex(ValueError, ES["mismatch"]):
            catalog.inspect(game, ES["folder"])
        self.write(game / "code/app.xml", "<app/>")
        for tid in ("0011", "00050000ZBCD1234", _BASE + "FF"):
            with self.subTest(tid=tid), self.assertRaisesRegex(ValueError, ES["identifier"]):
                self.write(game / "meta/meta.xml", f"<meta><title_id>{tid}</title_id></meta>")
                catalog.inspect(game, ES["folder"])

    def test_update_with_base_metadata_stays_separate(self):
        root = self.title("patch", _BASE)
        self.write(
            root / "code/app.xml",
            f"<app><title_id>{_UPDATE}</title_id><title_version>0020</title_version>"
            "<app_type>0800001b</app_type><group_id>0000abcd</group_id></app>",
        )
        for tid, version, group in [
            (_BASE, 32, "0000ABCD"),
            ("00050000ABCD1235", 32, "0000ABCD"),
            (_BASE, 31, "0000ABCD"),
            (_BASE, 32, "0000ABCE"),
        ]:
            with self.subTest(tid=tid, version=version, group=group):
                self.write(
                    root / "meta/meta.xml",
                    f"<meta><title_id>{tid}</title_id><title_version>{version}</title_version>"
                    f"<group_id>{group}</group_id></meta>",
                )
                if (tid, version, group) == (_BASE, 32, "0000ABCD"):
                    result = catalog.inspect(root, "WUP")
                    self.assertEqual(result["title_id"], _UPDATE)
                    self.assertEqual(result["kind"], "update")
                    self.assertEqual(result["version"], 32)
                else:
                    with self.assertRaisesRegex(ValueError, ES["mismatch"]):
                        catalog.inspect(root, "WUP")

    def test_xml_and_missing_game_module(self):
        for text in ("<meta>", "<!DOCTYPE meta><meta/>", "a" * (4 * 1024**2 + 1)):
            with self.subTest(size=len(text)), self.assertRaises(ValueError):
                catalog.parse_xml(self.write("meta.xml", text))
        self.assertEqual(catalog.parse_xml(self.root / "missing.xml"), {})
        self.write("game/meta/meta.xml", f"<meta><title_id>{_BASE}</title_id></meta>")
        self.write("game/code/lib.rpl", module())
        with self.assertRaisesRegex(ValueError, "RPX"):
            catalog.inspect(self.root / "game", ES["folder"])


def _tmd(records):
    tmd = bytearray(0xB04 + 48 * len(records))
    tmd[0x18C:0x194] = bytes.fromhex(_UPDATE)
    struct.pack_into(">HH", tmd, 0x1DC, 48, len(records))
    for i, record in enumerate(records):
        struct.pack_into(">IHHQ32s", tmd, 0xB04 + 48 * i, *record)
    return tmd


class PackageTests(Fixture):
    def setUp(self):
        super().setUp()
        self.package = self.root / "install/sample"
        h3 = bytes(range(40))
        self.records = [(0xAF, 0, 1, 21, bytes(32)), (0xBB, 1, 3, 64, hashlib.sha1(h3).digest())]
        self.tmd = self.write(self.package / "title.tmd", _tmd(self.records))
        self.ticket = self.write(self.package / "title.tik", b"fixture")
        self.first = self.write(self.package / "000000AF.APP", bytes(32))
        self.second = self.write(self.package / "000000bb.app", bytes(64))
        self.h3 = self.write(self.package / "000000bb.h3", h3)

    def test_selecting_any_package_component_and_padding(self):
        for path in (self.root, self.package, self.tmd, self.ticket, self.first, self.h3):
            with self.subTest(path=path):
                self.assertEqual(list(catalog.discover(path)), [("WUP", self.package)])
        for amount in (21, 32):
            self.first.write_bytes(bytes(amount))
            self.assertEqual(
                packages.check_package(self.package),
                {"title_id": _UPDATE, "version": 48, "contents": 2, "bytes": 85, "tables": 1},
            )

    def test_tmd_rejects_truncation_empty_tables_and_duplicate_id_or_index(self):
        first, second = self.records
        for raw in (
            bytes(8),
            _tmd([]),
            _tmd(self.records)[:-1],
            _tmd([first, (first[0], *second[1:])]),
            _tmd([first, (second[0], first[1], *second[2:])]),
        ):
            with self.subTest(size=len(raw)), self.assertRaises(ValueError):
                self.tmd.write_bytes(raw)
                packages.check_package(self.package)

    def test_incomplete_package(self):
        for path in (self.tmd, self.ticket, self.first, self.second, self.h3):
            data = path.read_bytes()
            path.unlink()
            with self.subTest(file=path.name), self.assertRaises(ValueError):
                packages.check_package(self.package)
            path.write_bytes(data)

    def test_size_and_h3_mismatch(self):
        for amount in (20, 22, 31, 33):
            with self.subTest(amount=amount), self.assertRaisesRegex(ValueError, ES["size"]):
                self.first.write_bytes(bytes(amount))
                packages.check_package(self.package)
        self.first.write_bytes(bytes(21))
        self.h3.write_bytes(bytes(40))
        with self.assertRaisesRegex(ValueError, "h3"):
            packages.check_package(self.package)


if __name__ == "__main__":
    unittest.main()
