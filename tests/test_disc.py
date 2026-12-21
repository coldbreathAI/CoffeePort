"""Synthetic disc tests run without disc images or an installed reader."""

import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

from core.disc import expand_wux, unpack

if __package__:
    from .spanish import ES
else:
    from spanish import ES

_SECTOR = 512
_A, _B, _C = (bytes([x]) * _SECTOR for x in range(3))


def _wux(index, payload, logical=None):
    size = len(index) * _SECTOR if logical is None else logical
    header = struct.pack("<4sII4xQ8x", b"WUX0", 0x1099D02E, _SECTOR, size)
    data = header + struct.pack(f"<{len(index)}I", *index)
    return data + bytes(-len(data) % _SECTOR) + payload


def _entry(name, data=b"test", flags=0):
    return SimpleNamespace(
        path=name, is_dir=data is None, flags=flags, size=999 if data is None else len(data), data=data
    )


class Cancelled(Exception):
    pass


def _cancel(message):
    if "%" in message:
        raise Cancelled(ES["cancellation_requested"])


class DiscTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "source.wux"
        self.source.write_bytes(_wux([2, 0, 0, 1, 2, 2], _A + _B + _C))
        self.dest = self.root / "output.wud"
        self.folder = self.root / "game"
        self.log = Mock()

    def reader(self, entries, read=None):
        stream = io.BytesIO()
        gm = SimpleNamespace(
            entries=entries,
            wud=SimpleNamespace(f=stream),
            read_file=Mock(side_effect=read or (lambda e, f: f.write(e.data))),
        )
        module = SimpleNamespace(open_disc=Mock(return_value=([], gm, "mock")))
        modules = patch.dict(sys.modules, {"wudextract": module})
        modules.start()
        self.addCleanup(modules.stop)
        return module, gm

    def test_map_reorders_deduplicates_and_preserves_input(self):
        original = self.source.read_bytes()
        expand_wux(self.source, self.dest, self.log)
        self.assertEqual(self.dest.read_bytes(), _C + _A + _A + _B + _C + _C)
        self.assertEqual(self.source.read_bytes(), original)
        self.assertIn("100 %", self.log.call_args.args[0])

    def test_partial_sector_and_sector_alignment(self):
        index = [0] * 130 + [1]
        for padding in (b"", bytes(_SECTOR - 3)):
            with self.subTest(padding=len(padding)):
                self.source.write_bytes(_wux(index, _A + b"end" + padding, 130 * _SECTOR + 3))
                dest = self.root / f"{len(padding)}.wud"
                expand_wux(self.source, dest, self.log)
                self.assertEqual(dest.read_bytes(), _A * 130 + b"end")

    def test_bad_wux_never_creates_output(self):
        good = self.source.read_bytes()
        for data in (
            good[:29],
            b"WUD0" + good[4:],
            good[:4] + bytes(4) + good[8:],
            good[:8] + bytes(4) + good[12:],
            good[:8] + struct.pack("<I", 513) + good[12:],
            good[:16] + bytes(8) + good[24:],
            good[:16] + b"\xff" * 8 + good[24:],
            good[:-1],
            good[:512],
            _wux([0, 2], _A + _B),
            _wux([0, 0], _A[:125], _SECTOR + 125),
            _wux([1, 0], _A + b"end", _SECTOR + 3),
        ):
            with self.subTest(size=len(data)), self.assertRaises(RuntimeError):
                self.source.write_bytes(data)
                expand_wux(self.source, self.dest, self.log)
            self.assertFalse(self.dest.exists())

    def test_does_not_replace_destination(self):
        self.dest.write_bytes(b"keep")
        with self.assertRaises(RuntimeError):
            expand_wux(self.source, self.dest, self.log)
        self.assertEqual(self.dest.read_bytes(), b"keep")

    def test_late_destination_collisions(self):
        def claim(message):
            if "100 %" in message:
                self.dest.write_bytes(b"keep")

        with self.assertRaises((RuntimeError, FileExistsError)):
            expand_wux(self.source, self.dest, claim)
        self.assertEqual(self.dest.read_bytes(), b"keep")
        self.assertEqual(set(self.root.iterdir()), {self.source, self.dest})

    def test_cancelled_and_out_of_space(self):
        with self.assertRaises(Cancelled):
            expand_wux(self.source, self.dest, _cancel)
        with (
            patch("core.disc.shutil.disk_usage", return_value=SimpleNamespace(free=0)),
            self.assertRaisesRegex(RuntimeError, ES["space"]),
        ):
            expand_wux(self.source, self.dest, self.log)
        self.assertEqual(list(self.root.iterdir()), [self.source])

    def test_import_only_game_folders_and_close(self):
        module, gm = self.reader(
            [
                _entry("", None),
                _entry("code", None),
                _entry("code/test.rpx"),
                _entry("content/data/test", b"hello"),
                _entry("content/empty", None),
                _entry("meta/meta.xml", b"<meta/>"),
                _entry("other/file"),
                _entry("code/ignored", flags=0x80),
            ]
        )
        unpack(self.source, self.folder, self.log)
        module.open_disc.assert_called_once_with(str(self.source))
        self.assertEqual(gm.read_file.call_count, 3)
        self.assertTrue(gm.wud.f.closed)
        self.assertEqual({f.name for f in self.folder.iterdir()}, {"code", "content", "meta"})
        self.assertEqual((self.folder / "content/data/test").read_bytes(), b"hello")
        self.assertTrue((self.folder / "content/empty").is_dir())
        self.assertFalse((self.folder / "code/ignored").exists())
        self.assertFalse(self.dest.exists())

    def test_wud_reader_and_existing_output(self):
        self.dest.write_bytes(b"WUD sample")
        module, _ = self.reader([_entry("code/test.rpx")])
        self.folder.mkdir()
        unpack(self.dest, self.folder, self.log)
        with self.assertRaises(RuntimeError):
            unpack(self.dest, self.folder, self.log)
        module.open_disc.assert_called_once_with(str(self.dest))

    def test_missing_or_unconfigured_reader(self):
        for module in (None, SimpleNamespace(open_disc=Mock(side_effect=ValueError("private")))):
            with patch.dict(sys.modules, {"wudextract": module}):
                with self.assertRaisesRegex(RuntimeError, ES["already_extracted"]) as exc:
                    unpack(self.source, self.folder, self.log)
                self.assertNotIn("private", str(exc.exception))
        self.assertFalse(self.folder.exists())

    def test_windows_paths_rejected_before_first_file(self):
        for name in (
            "code/../file",
            "code/NUL.txt",
            "code/COM1",
            "meta/test.",
            "content/ name ",
            "meta/other:stream",
            "content/file\\escape",
            "/code/outside",
            "C:/code/outside",
            "code/Test.rpx",
            "code/test.rpx/data",
            "content/" + "a" * 256,
        ):
            _, gm = self.reader([_entry("code/test.rpx"), _entry(name)])
            with self.subTest(name=name), self.assertRaises(RuntimeError):
                unpack(self.source, self.folder, self.log)
            gm.read_file.assert_not_called()
            self.assertTrue(gm.wud.f.closed)
            self.assertEqual(list(self.folder.iterdir()), [])

    def test_bad_read_and_cancellation_roll_back(self):
        for data in (b"x", b"too much"):
            _, gm = self.reader([_entry("content/a")], lambda e, f, payload=data: f.write(payload))
            with self.assertRaises(RuntimeError):
                unpack(self.source, self.folder, self.log)
            self.assertTrue(gm.wud.f.closed)
            self.assertEqual(list(self.folder.iterdir()), [])
        _, gm = self.reader([_entry("content/a")])
        with self.assertRaises(Cancelled):
            unpack(self.source, self.folder, _cancel)
        self.assertTrue(gm.wud.f.closed)
        self.assertEqual(list(self.folder.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
