"""WUHB fixtures contain a synthetic one-instruction RPX and invented data only."""

import gzip
import json
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import catalog, pipeline, presentation, wuhb

if __package__:
    from .spanish import ES
    from .test_pipeline import demo
else:
    from spanish import ES
    from test_pipeline import demo


N = 0xFFFFFFFF


def _quiet(_):
    pass


def _bundle(*, content=True, root_padding=True, meta=None):
    # Hard-coded offsets and independently calculated bucket lists ensure the
    # fixture does not simply reproduce errors in the reader's hashing code.
    def directory(parent, sibling, child, file, link, name):
        return (
            struct.pack(">6I", parent, sibling, child, file, link, len(name))
            + name
            + bytes(-len(name) % 4)
        )

    data = bytearray(512)

    def file(parent, sibling, link, name, payload):
        data.extend(bytes(-len(data) % 16))
        offset = len(data) - 512
        data.extend(payload)
        return (
            struct.pack(
                ">IIQQII", parent, sibling, offset, len(payload), link, len(name)
            )
            + name
            + bytes(-len(name) % 4)
        )

    if meta is None:
        meta = "[menu]\nlongname=Sample Ω <sample>\nshortname=Example\nauthor=Test\n".encode()
    dirs = directory(0, N, 24, N, N, b"")
    dirs += directory(0, 52, N, 0, N if content else 0, b"code")
    dirs += directory(0, 80 if content else N, N, 40, 24 if content else N, b"meta")
    files = file(24, N, N, b"root.rpx", demo())
    files += file(52, N, N if content else 0, b"meta.ini", meta)
    if content:
        dirs += directory(0, N, 112, N, N, b"content")
        dirs += directory(80, N, N, 80, 80, b"assets")
        files += file(112, 124, N, b"asset.bin", b"0123456789")
        files += file(112, N, 0, b"empty.bin", b"")
        dh = struct.pack(">7I", N, 0, N, 52, N, N, 112)
        fh = struct.pack(">5I", N, N, 80, 124, 40)
    else:
        dh = struct.pack(">5I", N, N, N, 52, 24)
        fh = struct.pack(">3I", N, N, 40)
    if root_padding:
        dirs += bytes(24)
    data.extend(bytes(-len(data) % 4))
    tables = []
    for table in (dh, dirs, fh, files):
        tables.extend((len(data), len(table)))
        data.extend(table)
    struct.pack_into(">4sI9Q", data, 0, b"WUHB", 80, *tables, 512)
    return data


class BundleTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.bundle = self.root / "Test.wuhb"
        self.out = self.root / "Extracted"
        self.data = _bundle()
        self.dh, _, self.dt, _, self.fh, _, self.ft, _, _ = struct.unpack_from(
            ">9Q", self.data, 8
        )

    def reject(self, data, message=None):
        self.bundle.write_bytes(data)
        with self.assertRaises((ValueError, RuntimeError)) as caught:
            wuhb.unpack(self.bundle, self.out, _quiet)
        if message:
            self.assertRegex(str(caught.exception), message)
        self.assertFalse(self.out.exists() and any(self.out.iterdir()))
        self.assertEqual(self.bundle.read_bytes(), data)

    def test_cli_inspection_is_a_partial_result_not_a_failure(self):
        import nexo

        self.bundle.write_bytes(self.data)
        for lang, text in (
            ("en", "No NRO was created"),
            ("es", ES["no_nro"]),
        ):
            log = self.root / (lang + ".txt")
            args = [
                str(self.bundle),
                "--output",
                str(self.out),
                "--mode",
                "port",
                "--language",
                lang,
                "--log",
                str(log),
            ]
            with patch("sys.stdout", None):
                self.assertEqual(nexo.main(args), 2)
            self.assertIn(text, log.read_text(encoding="utf-8"))
            self.assertFalse(list(self.out.rglob("*.nro")))

    def test_extract_tree_and_metadata(self):
        self.bundle.write_bytes(self.data)
        self.assertEqual(list(catalog.discover(self.root)), [("WUHB", self.bundle)])
        self.assertIn("*.wuhb", catalog.INPUT_PATTERNS)
        wuhb.unpack(self.bundle, self.out, _quiet)
        self.assertEqual((self.out / "code/root.rpx").read_bytes(), demo())
        self.assertEqual(
            (self.out / "content/assets/asset.bin").read_bytes(), b"0123456789"
        )
        self.assertEqual((self.out / "content/assets/empty.bin").stat().st_size, 0)
        self.assertEqual(self.bundle.read_bytes(), self.data)
        info = catalog.inspect(self.out, ES["folder"])
        self.assertEqual(info["kind"], "homebrew")
        self.assertEqual(info["title"], "Sample Ω <sample>")
        self.assertEqual(info["title_id"], "")
        self.assertEqual(info["main_module"], "root.rpx")

    def test_optional_content_and_unpadded_dir_table(self):
        self.bundle.write_bytes(
            _bundle(
                content=False, root_padding=False, meta=b"[menu]\nshortname=Short\n"
            )
        )
        wuhb.unpack(self.bundle, self.out, _quiet)
        self.assertEqual(wuhb.title(self.out), "Short")
        self.assertFalse((self.out / "content").exists())
        self.assertEqual(list(catalog.discover(self.out)), [(ES["folder"], self.out)])
        self.assertNotIn(
            ES["missing_content_folder"],
            catalog.inspect(self.out, ES["folder"])["warnings"],
        )

    def test_import_default_is_inspection_only_with_localized_reports(self):
        self.bundle.write_bytes(self.data)
        with (
            patch("core.pipeline.generate_c", side_effect=AssertionError),
            patch("core.ports.build_port", side_effect=AssertionError),
            patch("core.ports.find_profile", side_effect=AssertionError),
        ):
            [report] = pipeline.process(self.bundle, self.out, "port", _quiet)
        data = json.loads(report.with_name("manifest.json").read_text("utf-8"))
        self.assertEqual(data["format"], ES["wuhb_folder"])
        self.assertEqual(data["kind"], "homebrew")
        self.assertNotIn("port", data)
        self.assertNotIn("translation", data)
        self.assertFalse(list(self.out.rglob("*.nro")))
        original = report.read_text("utf-8")
        self.assertIn(ES["wuhb_analyzed"], original)
        self.assertNotIn(ES["playable_port_pending"], original)
        self.assertNotIn("<sample>", original)
        for language, phrase in (("en", "does not create"), ("es", ES["does_not_generate"])):
            text = presentation.make_report(report, language).read_text("utf-8")
            self.assertIn(phrase, text)
            self.assertIn("NRO", text)
            self.assertNotIn("<sample>", text)

    def test_split_at_header_and_index_or_gzip_wrapper(self):
        a = self.root / "Test.wuhb.000"
        b = self.root / "Test.wuhb.001"
        c = self.root / "Test.wuhb.002"
        a.write_bytes(self.data[:3])
        b.write_bytes(self.data[3 : self.ft + 3])
        c.write_bytes(self.data[self.ft + 3 :])
        self.assertEqual(list(catalog.discover(c)), [("WUHB", a)])
        [report] = pipeline.process(c, self.out, "prepare", _quiet)
        self.assertIn("WUHB", report.read_text("utf-8"))
        compressed = self.root / "app.bin"
        compressed.write_bytes(gzip.compress(self.data))
        [report] = pipeline.process(compressed, self.root / "nested", "prepare", _quiet)
        self.assertIn(ES["gzip_wuhb_folder"], report.read_text("utf-8"))

    def test_invalid_headers_and_table_boundaries(self):
        self.bundle.write_bytes(b"WUHB")
        with self.assertRaisesRegex(ValueError, "WUHB"):
            catalog.sniff(self.bundle)
        for payload in (
            self.data[:79],
            self.data[:-1],
            self.data + bytes(4),
            b"FAIL" + self.data[4:],
        ):
            self.reject(payload)
        for address, fmt, value in (
            (4, ">I", 84),
            (8, ">Q", 0),
            (16, ">Q", 2),
            (24, ">Q", self.dh),
            (32, ">Q", 2**64 - 1),
            (64, ">Q", 0),
            (72, ">Q", 0),
        ):
            with self.subTest(address=address):
                data = self.data.copy()
                struct.pack_into(fmt, data, address, value)
                self.reject(data)

    def test_hash_tree_and_record_integrity(self):
        for address, value in (
            (self.dh + 4, N),
            (self.fh + 8, 81),
            (self.dt + 52 + 16, 52),
            (self.ft + 124 + 24, 124),
            (self.dt + 24 + 4, 24),
            (self.ft + 80 + 4, 80),
            (self.dt + 80 + 8, N),
            (self.dt + 112 + 12, 0),
            (self.dt + 112 + 12, N),
            (self.ft + 80 + 28, N),
            (self.dt + 24 + 20, 0),
        ):
            with self.subTest(address=address, value=value):
                data = self.data.copy()
                struct.pack_into(">I", data, address, value)
                self.reject(data)

    def test_data_overlaps_truncation_and_invalid_rpx(self):
        for address, value in (
            (self.ft + 40 + 8, 0),
            (self.ft + 16, 2**64 - 1),
            (self.ft + 80 + 8, 7),
            (self.ft + 8, self.dh),
        ):
            with self.subTest(address=address):
                data = self.data.copy()
                struct.pack_into(">Q", data, address, value)
                self.reject(data)
        data = self.data.copy()
        data[512:516] = b"FAIL"
        self.reject(data, "ELF")
        data = self.data.copy()
        data[self.ft + 32 : self.ft + 40] = b"main.rpx"
        struct.pack_into(">I", data, self.ft + 124 + 24, N)
        struct.pack_into(">I", data, self.fh + 16, 0)
        struct.pack_into(">I", data, self.ft + 24, 40)
        self.reject(data, "root.rpx")

    def test_bad_paths_and_collisions(self):
        for name in (
            b"../oo.bin",
            b"bad\\x.bin",
            b"nul.x.bin",
            b"asset\x00bin",
            b"\xffsset.bin",
        ):
            with self.subTest(name=name):
                self.reject(self.data.replace(b"asset.bin", name))
        data = self.data.replace(b"empty.bin", b"ASSET.bin")
        struct.pack_into(">II", data, self.fh + 8, 124, 0)
        struct.pack_into(">I", data, self.ft + 124 + 24, 80)
        self.reject(data, ES["duplicates_feminine"])

    def test_cancellation_and_changed_copy_leave_no_partial_data(self):
        self.bundle.write_bytes(self.data)

        def cancel(_):
            raise InterruptedError

        with self.assertRaises(InterruptedError):
            wuhb.unpack(self.bundle, self.out, cancel)
        self.assertFalse(any(self.out.iterdir()))
        with (
            patch("core.volumes.Volumes.snapshot", side_effect=[(1,), (2,)]),
            self.assertRaisesRegex(ValueError, ES["changed"]),
        ):
            wuhb.unpack(self.bundle, self.out, _quiet)
        self.assertFalse(any(self.out.iterdir()))
        existing = self.out / "keep"
        existing.write_bytes(b"original")
        with self.assertRaisesRegex(ValueError, ES["empty_feminine"]):
            wuhb.unpack(self.bundle, self.out, _quiet)
        self.assertEqual(existing.read_bytes(), b"original")
