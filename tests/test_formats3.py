"""Synthetic archives only. No game files or proprietary system data are needed."""

import bz2
import gzip
import io
import json
import lzma
import os
import struct
import subprocess
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from core import archives, catalog, disc, packages, pipeline, volumes, wua

if __package__:
    from .spanish import ES
    from .test_catalog import _tmd
    from .test_disc import _A, _B, _wux
    from .test_pipeline import demo, fixture
else:
    from spanish import ES
    from test_catalog import _tmd
    from test_disc import _A, _B, _wux
    from test_pipeline import demo, fixture


def _zip(data):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as archive:
        archive.writestr("Package/Copy.wua", data)
    return buf.getvalue()


def _tar(data, kind=tarfile.REGTYPE, name="./Package/Copy.wua"):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as archive:
        folder = tarfile.TarInfo("./")
        folder.type = tarfile.DIRTYPE
        archive.addfile(folder)
        info = tarfile.TarInfo(name)
        info.type = kind
        info.size = len(data)
        archive.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def _quiet(message):
    pass


class VolumeTest(unittest.TestCase):
    def setUp(self):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.root = Path(td.name)
        self.source = self.root / "Test collection Ω"
        self.source.mkdir()
        self.out = self.root / "Generated projects"

    def split(self, pattern, data, offsets, start=1):
        self.assertTrue(offsets and len(data) > offsets[-1])
        paths = []
        first = 0
        for n, end in enumerate([*offsets, len(data)], start):
            path = self.source / pattern.format(n)
            path.write_bytes(data[first:end])
            first = end
            paths.append(path)
        return paths

    def test_seek_and_read_overlap(self):
        raw = bytes(range(256)) * 4096
        paths = self.split("sample.wud.{:03d}", raw, [7, 413, 1367, 100001, 900005])
        family = volumes.identify(paths[3])
        self.assertEqual(family.name.name, "sample.wud")
        self.assertEqual(family.parts, tuple(paths))
        with family.open() as stream:
            for offset in (0, 5, 7, 410, 413, 100010, 99990, 900002, 1200000):
                self.assertEqual(stream.seek(offset), offset)
                self.assertEqual(stream.read(128), raw[offset : offset + 128])
            self.assertEqual(stream.seek(-50, os.SEEK_END), len(raw) - 50)
            self.assertEqual(stream.seek(1, os.SEEK_CUR), len(raw) - 49)
            self.assertEqual(stream.read(), raw[-49:])
            stream.seek(0)
            self.assertEqual(stream.read(), raw)
        self.assertTrue(stream.closed)

    def test_last_wua_part_selected_and_footer_split(self):
        data = fixture()
        paths = self.split("Game.wua.{:03d}", data, [6, len(data) - 87, len(data) - 3])
        self.assertEqual(catalog.sniff(paths[-1]), "WUA")
        self.assertEqual(list(catalog.discover(self.source)), [("WUA", paths[0])])
        self.assertEqual(list(catalog.discover(paths[-1])), [("WUA", paths[0])])
        reports = pipeline.process(paths[-1], self.out, "prepare", _quiet)
        self.assertEqual(len(reports), 2)
        self.assertEqual(
            pipeline.process(paths[0], self.out, "prepare", _quiet), reports
        )
        self.assertEqual(b"".join(p.read_bytes() for p in paths), data)
        old = pipeline.stamp(paths[-1])
        paths[1].write_bytes(paths[1].read_bytes() + b"?")
        self.assertNotEqual(old, pipeline.stamp(paths[0]))

    def test_wux_numbering_and_reconstruction(self):
        data = _wux([1, 0, 1, 1, 0], _A + _B)
        for i, (pattern, start) in enumerate(
            [
                ("Sample.wux.{:03}", 1),
                ("Sample.wux.{}", 0),
                ("Sample_part{}.wux", 1),
                ("Sample.wux.part{}", 1),
                ("Sample.part{:02d}.wux", 1),
                ("Sample.wux_{:02}", 0),
            ]
        ):
            with self.subTest(pattern=pattern):
                parts = self.split(f"Group{i}" + pattern, data, [2, 34, 73, 691], start)
                out = self.out / str(i)
                [disc_image] = pipeline.process(parts[-1], out, "wud", _quiet)
                self.assertEqual(disc_image.name, f"Group{i}Sample.wud")
                self.assertEqual(disc_image.read_bytes(), _B + _A + _B + _B + _A)

    def test_vendor_sector_reader_accepts_split_stream(self):
        from wudextract import Wud

        data = _wux([1, 0, 1, 1, 0], _A + _B)
        for i, (source, expected) in enumerate(
            [(data, _B + _A + _B + _B + _A), (_B + _A, _B + _A)]
        ):
            parts = self.split(f"title{i}.wud." + "{:03d}", source, [24, 43, 623])
            family = volumes.identify(parts[-1])
            with family.open() as inp:
                reader = Wud(str(family.name), stream=inp)
                self.assertEqual(reader.read(11, len(expected) - 11), expected[11:])

    def test_ordinary_divided_wud_signature(self):
        data = bytes(65536) + bytes.fromhex("cc549eb9") + bytes(512)
        parts = self.split("Game_part{}.wud", data, [2, 16, 65538])
        self.assertEqual(list(catalog.discover(self.source)), [("WUD", parts[0])])
        with patch("wudextract.open_disc", side_effect=ValueError("test")) as stub:
            with self.assertRaisesRegex(RuntimeError, ES["already_extracted"]):
                disc.unpack(parts[-1], self.out, _quiet)
            self.assertEqual(stub.call_args.args[0], str(self.source / "Game.wud"))
            self.assertTrue(stub.call_args.kwargs["stream"].closed)
            self.assertFalse(self.out.exists())

    def test_missing_and_duplicate_parts_are_not_imported(self):
        parts = self.split("sample.wua.{:03d}", fixture(), [6, 112, 1024])
        parts[1].unlink()
        with self.assertRaisesRegex(ValueError, ES["second_part"]):
            list(catalog.discover(parts[0]))
        parts[1].write_bytes(b"pad")
        (self.source / "sample.wua.2").write_bytes(b"different")
        with self.assertRaisesRegex(ValueError, ES["duplicate"]):
            list(catalog.discover(parts[-1]))
        self.assertFalse(self.out.exists())

    def test_split_gaps_do_not_swallow_sibling(self):
        broken = self.split("Copy.part{}.wua", fixture(), [128, 512])
        broken[0].unlink()
        valid = self.source / "Copy.wua"
        valid.write_bytes(fixture())
        other = self.source / "Copy_.zip"
        other.write_bytes(_zip(fixture()))
        problems = []
        self.assertEqual(
            list(catalog.discover(self.source, warn=problems.append)),
            [("WUA", valid), ("ZIP", other)],
        )
        self.assertTrue(problems)
        self.assertEqual(archives.volumes(valid), (valid,))

    def test_original_and_split_share_name_but_not_members(self):
        single = self.source / "game.zip"
        data = _zip(fixture())
        single.write_bytes(data)
        parts = self.split("game.zip.{:03d}", data, [10, 200])
        self.assertEqual(archives.volumes(single), (single,))
        self.assertEqual(archives.volumes(parts[1]), tuple(parts))
        self.assertEqual(
            list(catalog.discover(self.source)), [("ZIP", single), ("ZIP", parts[0])]
        )

    def test_split_zip_joined_and_recursed(self):
        data = _zip(fixture())
        parts = self.split("disco.zip.{:03}", data, [2, 62, len(data) - 20])
        reports = pipeline.process(parts[-1], self.out, "prepare", _quiet)
        self.assertEqual(len(reports), 2)
        for report in reports:
            manifest = json.loads(
                report.with_name("manifest.json").read_text(encoding="utf-8")
            )
            self.assertEqual(manifest["format"], ES["zip_wua_folder"])

    @unittest.skipUnless(archives.find_sevenzip(), "Requires 7-Zip")
    def test_deflate64_zip_with_original_crc(self):
        source = self.source / "sample.wua"
        source.write_bytes(fixture())
        z = self.source / "test.zip"
        subprocess.run(
            [archives.find_sevenzip(), "a", "-tzip", "-mm=Deflate64", z, source.name],
            cwd=self.source,
            capture_output=True,
            check=True,
            stdin=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        with zipfile.ZipFile(z) as archive:
            self.assertEqual(archive.getinfo(source.name).compress_type, 9)
        events = []
        archives.unpack(z, self.out, events.append)
        self.assertEqual((self.out / "sample.wua").read_bytes(), fixture())
        self.assertTrue(any("7-Zip" in event for event in events))

    @unittest.skipUnless(archives.find_sevenzip(), "Requires 7-Zip")
    def test_user_selecting_second_7z_volume(self):
        source = self.source / "sample.bin"
        data = os.urandom(5801)
        source.write_bytes(data)
        subprocess.run(
            [archives.find_sevenzip(), "a", "-v1024b", "test.7z", source.name],
            cwd=self.source,
            capture_output=True,
            check=True,
            stdin=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        second = self.source / "test.7z.002"
        self.assertEqual(
            list(catalog.discover(second)), [("7z", self.source / "test.7z.001")]
        )
        archives.unpack(second, self.out, _quiet)
        self.assertEqual((self.out / "sample.bin").read_bytes(), data)

    def test_changed_volume_is_rejected(self):
        pieces = self.split("Copy.zip.{:03d}", _zip(fixture()), [125, 250])

        def modify(_):
            st = pieces[1].stat()
            os.utime(pieces[1], ns=(st.st_atime_ns, st.st_mtime_ns + 10000000))

        with self.assertRaisesRegex(RuntimeError, ES["changed"]):
            archives.unpack(pieces[0], self.out, modify)
        self.assertFalse(any(self.out.iterdir()))

    @unittest.skipUnless(archives.find_sevenzip(), "Requires 7-Zip")
    def test_pkzip_span_with_final_volume(self):
        # A ZIP local header and some data on the first disk, directory on disk two.
        data = bytearray(_zip(fixture()))
        central = data.index(b"PK\x01\x02")
        end = data.index(b"PK\x05\x06", central)
        stop = 4000
        struct.pack_into("<I", data, central + 42, 4)
        struct.pack_into("<HH", data, end + 4, 1, 1)
        struct.pack_into("<I", data, end + 16, central - stop)
        first = self.source / "Foo.z01"
        first.write_bytes(b"PK\x07\x08" + data[:stop])
        last = self.source / "Foo.zip"
        last.write_bytes(data[stop:])
        self.assertEqual(list(catalog.discover(first)), [("ZIP", last)])
        self.assertEqual(list(catalog.discover(self.source)), [("ZIP", last)])
        archives.unpack(first, self.out, _quiet)
        self.assertEqual((self.out / "Package/Copy.wua").read_bytes(), fixture())

    def test_rar_legacy_parts(self):
        names = [
            "game.rar",
            "game.r00",
            "game.r01",
            "game.part1.rar",
            "game.part2.rar",
        ]
        files = [self.source / n for n in names]
        for f in files:
            f.write_bytes(b"Rar!\x1a\x07")
        self.assertEqual(archives.volumes(files[1]), tuple(files[:3]))
        self.assertEqual(archives.volumes(files[-1]), tuple(files[3:]))
        self.assertCountEqual(
            list(catalog.discover(self.source)), [("RAR", files[0]), ("RAR", files[3])]
        )

    def test_tar_and_compressed_wrappers(self):
        raw = _tar(fixture())
        for ext, kind, encode in [
            ("tar", "", ""),
            ("tar.gz", "GZip", gzip.compress),
            ("tbz2", "BZip2", bz2.compress),
            ("txz", "XZ", lzma.compress),
        ]:
            with self.subTest(ext=ext):
                path = self.source / ("Game." + ext)
                path.write_bytes(encode(raw) if encode else raw)
                reports = pipeline.process(path, self.out / ext, "prepare", _quiet)
                self.assertEqual(len(reports), 2)
                for report in reports:
                    manifest = json.loads(
                        report.with_name("manifest.json").read_text(encoding="utf-8")
                    )
                    route = (kind + " → " if kind else "") + ES["tar_wua_folder"]
                    self.assertEqual(manifest["format"], route)

    @unittest.skipUnless(
        archives.find_sevenzip() and wua._zstd, "Requires 7-Zip and zstandard"
    )
    def test_zstd_integrity(self):
        path = self.source / "test.wua.zst"
        raw = wua._zstd.ZstdCompressor().compress(fixture())
        path.write_bytes(raw)
        self.assertEqual(catalog.sniff(path), "Zstandard")
        archives.unpack(path, self.out, _quiet)
        self.assertEqual((self.out / "test.wua").read_bytes(), fixture())
        path.write_bytes(raw[:-2])
        bad = self.root / "truncated"
        with self.assertRaises(RuntimeError):
            archives.unpack(path, bad, _quiet)
        self.assertFalse(any(bad.iterdir()))

    def test_nested_split_wrapper_by_content(self):
        data = gzip.compress(_zip(fixture()))
        files = self.split("My files.iso.{}", data, [5, 60])
        reports = pipeline.process(files[-1], self.out, "prepare", _quiet)
        self.assertEqual(len(reports), 2)

    def test_tar_links_and_invalid_paths(self):
        for kind, name in [
            (tarfile.REGTYPE, "../f"),
            (tarfile.LNKTYPE, "f"),
            (tarfile.SYMTYPE, "fk"),
            (tarfile.REGTYPE, "./C:/a"),
        ]:
            with self.subTest(name=name):
                path = self.source / "links.tar"
                path.write_bytes(_tar(b"", kind, name))
                with self.assertRaises(RuntimeError):
                    archives.unpack(path, self.out, _quiet)
                self.assertFalse(any(self.out.iterdir()))

    def test_cancelled_and_truncated_streams_leave_no_output(self):
        path = self.source / "game.wua.gz"
        data = gzip.compress(fixture())
        path.write_bytes(data)

        def cancel(_):
            raise InterruptedError

        with self.assertRaises(InterruptedError):
            archives.unpack(path, self.out, cancel)
        self.assertFalse(any(self.out.iterdir()))
        path.write_bytes(data[:-2])
        with self.assertRaises(RuntimeError):
            archives.unpack(path, self.out, _quiet)
        self.assertFalse(any(self.out.iterdir()))

    def test_spurious_zip_parts_and_mixed_extensions(self):
        ghost = self.source / "game.z03"
        ghost.write_bytes(b"junk")
        self.assertRaises(ValueError, lambda: list(catalog.discover(ghost)))
        single = self.source / "game.7z"
        single.write_bytes(b"7z\xbc\xaf\x27\x1c")
        self.assertEqual(list(catalog.discover(self.source)), [("7z", single)])

    def multi(self):
        code = self.source / "code"
        code.mkdir()
        (self.source / "content").mkdir()
        (code / "boot.rpx").write_bytes(demo())
        (code / "Second Game.rpx").write_bytes(demo() + b"\0")
        return code

    def test_multi_rpx_explicit_cos(self):
        code = self.multi()
        (code / "cos.xml").write_text(
            '<app><argstr>"/vol/code/Second Game.rpx" -p test</argstr></app>',
            encoding="utf-8",
        )
        [report] = pipeline.process(self.source, self.out, "c", _quiet)
        info = json.loads(report.with_name("manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(info["main_module"], "Second Game.rpx")
        main = next(m for m in info["modules"] if m["name"] == info["main_module"])
        self.assertEqual(info["translation"]["sha256"], main["sha256"])
        self.assertNotEqual(info["translation"]["sha256"], info["modules"][0]["sha256"])

    def test_multi_rpx_ambiguous_disabled(self):
        code = self.multi()
        for field in (
            "<argstr>../boot.rpx</argstr>",
            "<argstr>mystery.rpx</argstr>",
            "<argstr>boot.rpx</argstr><argstr>Second Game.rpx</argstr>",
            "<argstr>",
        ):
            (code / "cos.xml").write_text(f"<app>{field}</app>", encoding="utf-8")
            data = catalog.inspect(self.source, ES["folder"])
            self.assertIsNone(data["main_module"])
        [report] = pipeline.process(self.source, self.out, "c", _quiet)
        info = json.loads(report.with_name("manifest.json").read_text(encoding="utf-8"))
        self.assertNotIn("translation", info)
        self.assertTrue(any(ES["multiple_rpx"] in msg for msg in info["warnings"]))

    def test_conflicting_versions_can_never_match_a_profile(self):
        code = self.multi()
        (code / "app.xml").write_text(
            "<app><title_version>0000</title_version></app>", encoding="utf-8"
        )
        (self.source / "meta").mkdir()
        meta = self.source / "meta/meta.xml"
        meta.write_text(
            "<app><title_version>42</title_version></app>", encoding="utf-8"
        )
        data = catalog.inspect(self.source, ES["folder"])
        self.assertIsNone(data["version"])
        self.assertTrue(any(ES["mismatch"] in msg for msg in data["warnings"]))
        meta.write_text(
            "<app><title_version>0</title_version><title_version>5</title_version></app>",
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "title_version"):
            catalog.inspect(self.source, ES["folder"])

    def test_unknown_extensions_recognized_by_content(self):
        path = self.source / "Demo.bin"
        path.write_bytes(demo())
        (self.source / "metadata").write_text("different", encoding="utf-8")
        self.assertEqual(list(catalog.discover(self.source)), [("RPX", path)])
        [report] = pipeline.process(path, self.out, "c", _quiet)
        data = json.loads(report.with_name("manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(data["translation"]["functions"], 1)

    def test_title_named_files_do_not_hide_valid_archive(self):
        for f in ("code", "content", "meta", "title.tmd"):
            (self.source / f).write_text("not a folder", encoding="utf-8")
        z = self.source / "Game.wup"
        z.write_bytes(_zip(fixture()))
        self.assertEqual(list(catalog.discover(self.source)), [("ZIP", z)])

    def test_empty_ticket_rejected_before_launch(self):
        (self.source / "title.tmd").write_bytes(_tmd([(1, 0, 1, 16, bytes(32))]))
        (self.source / "00000001.app").write_bytes(bytes(16))
        (self.source / "title.tik").write_bytes(b"")
        with (
            patch("core.packages.subprocess.Popen", side_effect=AssertionError),
            self.assertRaisesRegex(ValueError, "title.tik"),
        ):
            packages.convert(self.source, self.out, "converter.exe", _quiet)
