"""Test with a minimal ZArchive writer and no game data."""

import hashlib
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import wua

if __package__:
    from .spanish import ES
else:
    from spanish import ES

BLOCK = 65536
# ZstdCompressor().compress(bytes(65536))
ZERO_FRAME = bytes.fromhex("28b52ffd6000ff5500001000000100fb7f1d6001")


def _sign(archive):
    archive[-48:-16] = bytes(32)
    archive[-48:-16] = hashlib.sha256(archive).digest()
    return archive


def _encode(tree, frame=None):
    nodes = [(None, tree)]
    names, entries, raw = bytearray(), bytearray(), bytearray()
    for name, value in nodes:
        index = 0x7FFFFFFF
        if name is not None:
            index = len(names)
            data = name.encode()
            n = len(data)
            names.extend([n] if n < 128 else [128 | (n & 127), n >> 7])
            names.extend(data)
        if isinstance(value, dict):
            entries.extend(struct.pack(">IIII", index, len(nodes), len(value), 0))
            nodes.extend(value.items())
        else:
            entries.extend(struct.pack(">IIII", index | 0x80000000, len(raw), len(value), 0))
            raw.extend(value)
    raw.extend(bytes(-len(raw) % BLOCK))
    blocks, records = bytearray(), bytearray()
    for i in range(0, len(raw), BLOCK * 16):
        sizes = [0] * 16
        start = len(blocks)
        for j in range(16):
            pos = i + j * BLOCK
            if pos >= len(raw):
                break
            block = raw[pos : pos + BLOCK]
            if frame and not any(block):
                block = frame
            sizes[j] = len(block) - 1
            blocks.extend(block)
        records.extend(struct.pack(">Q16H", start, *sizes))
    out, footer = bytearray(), bytearray()
    for section in (blocks, records, names, entries, b"", b""):
        footer.extend(struct.pack(">QQ", len(out), len(section)))
        out.extend(section)
    return _sign(out + footer + bytes(32) + struct.pack(">QII", len(out) + 144, 0x61BF3A01, 0x169F52D6))


class WuaTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.src = Path(temp.name) / "my copy.wua"
        self.dest = self.src.parent / "games"
        self.events = []

    def _extract(self, data):
        self.src.write_bytes(data)
        wua.unpack(self.src, self.dest, log=self.events.append)

    def _reject(self, data, message):
        with self.assertRaisesRegex(RuntimeError, message):
            self._extract(data)
        self.assertFalse(self.dest.exists() and list(self.dest.iterdir()))
        self.assertEqual(self.src.read_bytes(), data)

    def test_multi_title(self):
        base = "0005000012345678_v0"
        update = "0005000e12345678_v1"
        dlc = "0005000c12345678_v2"
        archive = _encode(
            {
                base: {"code": {"main.rpx": b"base"}, "content": {}, "meta": {"meta.xml": b""}},
                update: {"code": {"main.rpx": b"update"}},
                dlc: {"content": {"01": {"extra": b"dlc"}}},
            }
        )
        self._extract(archive)
        self.assertEqual((self.dest / base / "code/main.rpx").read_bytes(), b"base")
        self.assertTrue((self.dest / base / "content").is_dir())
        self.assertEqual((self.dest / base / "meta/meta.xml").read_bytes(), b"")
        self.assertEqual((self.dest / update / "code/main.rpx").read_bytes(), b"update")
        self.assertEqual((self.dest / dlc / "content/01/extra").read_bytes(), b"dlc")
        self.assertEqual(self.src.read_bytes(), archive)

    def test_direct_layout_crosses_records(self):
        name = "\u00e1" * 75 + ".dat"
        data = bytes(range(251)) * 5000
        self.dest.mkdir()
        self._extract(_encode({"code": {"app.rpx": b"abc"}, "content": {name: data}, "meta": {}}))
        self.assertEqual((self.dest / "content" / name).read_bytes(), data)
        self.assertEqual((self.dest / "code/app.rpx").read_bytes(), b"abc")
        self.assertTrue((self.dest / "meta").is_dir())

    def test_mixed_zstd(self):
        blob = _encode({"a": bytes(BLOCK) + b"abc", "b": bytes(BLOCK)}, ZERO_FRAME)
        if not wua._zstd and not wua._stdlib_zstd:
            self._reject(blob, "zstandard")
            return
        self._extract(blob)
        self.assertEqual((self.dest / "a").read_bytes(), bytes(BLOCK) + b"abc")
        self.assertEqual((self.dest / "b").read_bytes(), bytes(BLOCK))

    def test_bad_zstd_cleanup(self):
        blob = _encode({"a": b"x" * BLOCK, "b": bytes(BLOCK)}, b"invalid")
        self._reject(blob, ES["block_or_zstd_pattern"])

    def test_integrity(self):
        original = _encode({"a": b"ok"})
        self._reject(original[:100], ES["truncated"])
        self._reject(original[2:], ES["size"])
        original[0] ^= 1
        self._reject(original, "SHA-256")

    def test_windows_names(self):
        for name in (
            "",
            "..",
            ".",
            "../x",
            "d\\x",
            "D:tmp",
            "a.txt:alt",
            "nul",
            "PrN.bin",
            "LPT¹",
            "COM1 .dat",
            "conin$",
            "test.",
            "test ",
            "a?",
            "a\0b",
            "x" * 256,
        ):
            with self.subTest(name=name):
                self._reject(_encode({name: b"bad"}), ES["name"])
        self._reject(_encode({"Game": b"1", "game": b"2"}), ES["duplicates"])

    def test_invalid_tables(self):
        archive = _encode({"content": {"a": b"ok"}})
        tree = struct.unpack_from(">Q", archive, -144 + 48)[0]
        for offset, value, message in (
            (-144 + 20, 0, ES["overlapping"]),
            (tree + 16 + 4, 1, ES["tree"]),
            (tree + 32, 0xFFFFFFF0, ES["table"]),
            (tree + 32 + 8, 0xFFFFFFFF, ES["out_of_bounds"]),
            (BLOCK + 4, 1, ES["block"]),
        ):
            with self.subTest(offset=offset):
                bad = archive.copy()
                struct.pack_into(">I", bad, offset, value)
                self._reject(_sign(bad), message)

    def test_existing_destination(self):
        self.dest.mkdir()
        file = self.dest / "data.bin"
        file.write_bytes(b"old")
        with self.assertRaisesRegex(RuntimeError, ES["empty_feminine"]):
            self._extract(_encode({"data.bin": b"new"}))
        self.assertEqual(file.read_bytes(), b"old")

    def test_insufficient_space(self):
        with patch.object(wua.shutil, "disk_usage") as usage:
            usage.return_value.free = 2
            self._reject(_encode({"data.bin": b"123"}), ES["insufficient"])


if __name__ == "__main__":
    unittest.main()
