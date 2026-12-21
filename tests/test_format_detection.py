"""Synthetic coverage for format detection and the desktop's multi-select queue."""

import bz2
import gzip
import json
import lzma
import os
import subprocess
import tarfile
import tempfile
import unittest
import zipfile
from importlib.util import find_spec
from pathlib import Path
from unittest.mock import patch

from core import archives, catalog, pipeline, volumes, wua

if __package__:
    from .spanish import ES
    from .test_formats3 import _quiet, _zip
    from .test_pipeline import demo, fixture
else:
    from spanish import ES
    from test_formats3 import _quiet, _zip
    from test_pipeline import demo, fixture


def _v7(data):
    info = tarfile.TarInfo("Example.wua")
    info.size = len(data)
    header = bytearray(info.tobuf(format=tarfile.USTAR_FORMAT))
    header[257:] = bytes(255)
    header[148:156] = b" " * 8
    header[148:156] = f"{sum(header):06o}\0 ".encode("ascii")
    return bytes(header) + data + bytes(-len(data) % 512 + 1024)


class FormatDetection(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.src = self.root / "library"
        self.src.mkdir()
        self.out = self.root / "output"

    def write(self, name, data):
        path = self.src / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def check_route(self, path, expected):
        reports = pipeline.process(path, self.out, "prepare", _quiet)
        self.assertEqual(len(reports), 2)
        for report in reports:
            data = json.loads(report.with_name("manifest.json").read_text("utf-8"))
            self.assertEqual(data["format"], expected)

    def test_empty_generic_directories_do_not_hide_sources(self):
        for name in ("code", "content", "meta"):
            (self.src / name).mkdir()
        a = self.write("Example.zarchive", fixture())
        b = self.write("content/other.wua", fixture())
        self.assertCountEqual(
            list(catalog.discover(self.src)), [("WUA", a), ("WUA", b)]
        )
        self.assertEqual(list(catalog.discover(self.src / "content")), [("WUA", b)])

    def test_incomplete_component_does_not_hide_library_or_sequels(self):
        incomplete = self.write("00000001.app", b"test")
        games = [self.write(f"Sample Part {n}.wua", fixture()) for n in (1, 2)]
        jobs = [(p, "prepare", None) for p in (incomplete, self.src)]
        self.assertEqual(list(catalog.grouped_selection(jobs)), jobs)
        self.assertCountEqual(
            list(catalog.discover(self.src)), [("WUA", p) for p in games]
        )

    def test_wide_metadata_and_namespaced_localized_title(self):
        self.write("code/main.rpx", demo())
        (self.src / "content").mkdir()
        sample = (
            '<?xml version="1.0" encoding="UTF-16"?>'
            '<meta xmlns="urn:demo"><title_id>0005000012345678</title_id>'
            "<longname_ko>테스트</longname_ko></meta>"
        )
        for codec in ("utf-16-le", "utf-16-be", "utf-16"):
            for padding in (b"", b"\0", bytes(64)):
                with self.subTest(codec=codec, padding=len(padding)):
                    self.write("meta/meta.xml", sample.encode(codec) + padding)
                    result = catalog.inspect(self.src, ES["folder"])
                    self.assertEqual(result["title"], "테스트")
                    self.assertEqual(result["title_id"], "0005000012345678")

    def test_wide_invalid_metadata_rejected(self):
        for codec in ("utf-16", "utf-16-le", "utf-16-be"):
            with (
                self.subTest(codec=codec),
                self.assertRaisesRegex(ValueError, ES["declarations"]),
            ):
                catalog.parse_xml(
                    self.write("meta.xml", "<!DOCTYPE a><a/>".encode(codec))
                )
        with self.assertRaisesRegex(ValueError, ES["interpret"]):
            catalog.parse_xml(
                self.write(
                    "meta.xml", b'<?xml version="1.0" encoding="no-such-codec"?><a/>'
                )
            )

    def test_multi_rpx_paths_and_direct_selection(self):
        secondary = self.write("code/a.rpx", demo())
        main = self.write("code/Main  File.rpx", demo())
        (self.src / "content").mkdir()
        for prefix in ("./", "./code/", "/code/", "/VOL/CODE/", "code\\"):
            with self.subTest(prefix=prefix):
                xml = f"<app><argstr>  '{prefix}main  file.rpx' --opt </argstr></app>"
                self.write("code/cos.xml", xml.encode("utf-16"))
                data = catalog.inspect(self.src, ES["folder"])
                self.assertEqual(data["main_module"], main.name)
                self.assertEqual(data["title"], main.stem)
                self.assertEqual(list(catalog.discover(main)), [(ES["folder"], self.src)])
                self.assertEqual(
                    list(catalog.discover(secondary)), [("RPX", secondary)]
                )
        self.write(
            "code/cos.xml", b"<app><argstr>'code/../code/Main  File.rpx'</argstr></app>"
        )
        self.assertEqual(list(catalog.discover(main)), [("RPX", main)])
        self.assertIsNone(catalog.inspect(self.src, ES["folder"])["main_module"])

    def test_compressed_old_tar_and_header_checksum(self):
        raw = _v7(fixture())
        self.assertEqual(catalog.sniff(self.write("example.tar", raw)), "TAR")
        broken = self.write("other.tar", b"!" + raw[1:])
        with self.assertRaises(ValueError):
            catalog.sniff(broken)
        for name in ("package.tlz", "package.tar.lzma"):
            with self.subTest(name=name):
                data = lzma.compress(raw, format=lzma.FORMAT_ALONE)
                path = self.write(name, data)
                self.check_route(path, ES["lzma_tar_wua_folder"])

    def test_lzma_alone_size_bounds_and_incomplete_inputs(self):
        data = lzma.compress(fixture(), format=lzma.FORMAT_ALONE)
        for broken in (
            data[:-1],
            data + b"x",
            data[:1] + (1 << 30).to_bytes(4, "little") + data[5:],
        ):
            with self.subTest(size=len(broken)), self.assertRaises(RuntimeError):
                archives.unpack(self.write("sample.lzma", broken), self.out, _quiet)
            self.assertFalse(self.out.exists() and any(self.out.iterdir()))
        path = self.write("valid.bin", data)
        with patch("core.archives._CHUNK", 127):
            self.check_route(path, ES["lzma_wua_folder"])

    def test_compressed_aliases_and_numbering(self):
        raw = fixture()
        examples = [
            ("one.wua.gzip.{}", gzip.compress(raw), "one.wua.gzip", "GZip"),
            ("two.wua.bzip2.part_{}", bz2.compress(raw), "two.wua.bzip2", "BZip2"),
            ("three_parte_{}.zarchive", raw, "three.zarchive", "WUA"),
            ("four.part-{}.img", raw, "four.img", "WUA"),
            (
                "five.wua.tlz.{}",
                lzma.compress(raw, format=lzma.FORMAT_ALONE),
                "five.wua.tlz",
                "LZMA",
            ),
        ]
        if wua._zstd and archives.find_sevenzip():
            examples.append(
                (
                    "six.wua.zstd.{}",
                    wua._zstd.ZstdCompressor().compress(raw),
                    "six.wua.zstd",
                    "Zstandard",
                )
            )
        expected = []
        for pattern, data, name, kind in examples:
            with self.subTest(pattern=pattern):
                a = self.write(pattern.format(0), data[:5])
                b = self.write(pattern.format(1), data[5:])
                self.assertEqual(volumes.identify(b).name.name, name)
                self.assertEqual(list(catalog.discover(b)), [(kind, a)])
                self.check_route(
                    b, ("" if kind == "WUA" else kind + " → ") + ES["wua_folder"]
                )
                expected.append((kind, a))
        self.assertCountEqual(list(catalog.discover(self.src)), expected)

    def test_unix_zip_root_and_duplicate_rejection(self):
        path = self.src / "sample.zip"
        with zipfile.ZipFile(path, "w") as archive:
            archive.writestr("./", b"")
            archive.writestr("././sample.wua", fixture())
        self.check_route(path, ES["zip_wua_folder"])
        for name in ("./../outside.wua", ".//outside.wua", "sample.wua"):
            with self.subTest(name=name):
                with zipfile.ZipFile(path, "w") as archive:
                    archive.writestr("./sample.wua", fixture())
                    archive.writestr(name, fixture())
                with self.assertRaises(RuntimeError):
                    archives.unpack(path, self.root / "bad", _quiet)
                self.assertFalse(any((self.root / "bad").iterdir()))

    def test_group_only_related_inputs_and_preserve_job_mode(self):
        raw = _zip(fixture())
        a = self.write("pack.zip.001", raw[:27])
        b = self.write("pack.zip.002", raw[27:])
        other = self.write("pack.zip", raw)
        package = self.write("package/title.tmd", b"test")
        data = self.write("package/00000001.app", b"test")
        rpx = self.write("game/code/main.rpx", demo())
        meta = self.write("game/meta/meta.xml", b"<meta/>")
        (self.src / "game/content").mkdir()
        jobs = [
            (p, "prepare", None)
            for p in (b, a, other, package, data, rpx, meta, self.src / "game")
        ]
        logs = ((self.src / "a.log", self.src / "b.log"), "logs", None)
        jobs.extend([(a, "port", None), logs])
        self.assertEqual(
            list(catalog.grouped_selection(jobs)), [jobs[n] for n in (0, 2, 3, 5, 8, 9)]
        )
        self.assertEqual(list(catalog.grouped_selection(jobs, lambda: True)), [])
        b.unlink()
        broken = self.write("pack.zip.003", b"data")
        self.assertEqual(
            list(catalog.grouped_selection([(broken, "port", None)])),
            [(broken, "port", None)],
        )

    @unittest.skipUnless(find_spec("PySide6"), "Requires Qt")
    def test_desktop_worker_runs_one_job_for_all_selected_parts(self):
        from PySide6.QtCore import QDir

        from gui import FORMATS, Worker

        data = fixture()
        a = self.write("sample.wua.0", data[:20])
        b = self.write("sample.wua.1", data[20:])
        for path in (a, b):
            self.assertTrue(QDir.match(FORMATS.split(), path.name))
        outputs, messages = [], []
        worker = Worker([(p, "prepare", None) for p in (b, a)], self.out, "en")
        worker.outcome.connect(outputs.append)
        worker.message.connect(messages.append)
        worker.run()
        self.assertTrue(messages[0].startswith("1/1"))
        self.assertEqual(len(outputs), 2)
        self.assertEqual({o["data"]["kind"] for o in outputs}, {"base", "dlc"})
        self.assertEqual({o["source"] for o in outputs}, {b})

    @unittest.skipUnless(archives.find_sevenzip(), "Requires 7-Zip")
    def test_mixed_volume_width_7z_uses_verified_parts(self):
        source = self.write("file.bin", os.urandom(5000))
        subprocess.run(
            [archives.find_sevenzip(), "a", "-v1024b", "set.7z", source.name],
            cwd=self.src,
            capture_output=True,
            check=True,
            stdin=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        second = (self.src / "set.7z.002").rename(self.src / "set.7z.02")
        archives.unpack(second, self.out, _quiet)
        self.assertEqual((self.out / "file.bin").read_bytes(), source.read_bytes())

    def test_gui_patterns_match_common_volumes_and_components(self):
        for name in (
            "game.wua.0",
            "game.wux.1",
            "game.wud.part4",
            "game.zip.002",
            "game.7z.001",
            "game.part2.rar",
            "game.r01",
            "game.z02",
            "game.zarchive",
            "game.zstd",
            "game.lzma",
            "game.bin",
            "title.tmd",
            "title.tik",
            "title.cert",
            "00000001.app",
            "cos.xml",
        ):
            with self.subTest(name=name):
                self.assertTrue(
                    any(Path(name).match(p) for p in catalog.INPUT_PATTERNS)
                )
