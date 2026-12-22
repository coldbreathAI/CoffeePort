"""Synthetic Wii U binary shader archives. No game files or GPU required."""

import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import shader_native as native
from core import shader_prep as prep


def noop():
    pass


EXPORT = struct.pack("<II", 0, (0x28 << 23) | (1 << 21) | 0x688)


def binary(code=EXPORT, stage=1, mode=1):
    ps = bytearray(0x100)
    struct.pack_into("<II", ps, 37 * 4, 15, 1)
    struct.pack_into("<III", ps, 0xA4, len(code), len(ps), mode)
    body = bytes(ps) + code
    return struct.pack("<4I", len(body) + 16, stage, 0, len(body)) + body


def archive(*entries):
    name = b"example\0"
    data = b"".join(entries)
    section = struct.pack("<II", 8 + len(data), len(entries)) + data
    rest = name + section + struct.pack("<II", 8, 0)
    return struct.pack("<4s5I", b"BAHS", 8, 24 + len(rest), 1, 0, len(name)) + rest


def sarc(*entries, order=">"):
    base = 40 + 16 * len(entries)
    nodes, body = bytearray(), bytearray()
    for i, data in enumerate(entries):
        nodes += struct.pack(order + "4I", i, 0, len(body), len(body) + len(data))
        body += data
    return (
        struct.pack(
            order + "4sHHIIHH", b"SARC", 20, 0xFEFF, base + len(body), base, 0x100, 0
        )
        + struct.pack(order + "4sHHI", b"SFAT", 12, len(entries), 101)
        + nodes
        + struct.pack(order + "4sHH", b"SFNT", 8, 0)
        + body
    )


def yaz_header(size):
    return b"Yaz0" + struct.pack(">I", size) + bytes(8)


def yaz(data):
    return yaz_header(len(data)) + b"".join(
        b"\xff" + data[i : i + 8] for i in range(0, len(data), 8)
    )


class ShaderArchives(unittest.TestCase):
    def test_nested_pixel_candidates(self):
        body = archive(binary(stage=0), binary(), binary(mode=0), binary(stage=2))
        packed = yaz(sarc(b"other", sarc(yaz(body), order="<")))
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "Example.szs").write_bytes(packed)
            (root / "Extra.sharcfb").write_bytes(archive(binary()))
            counts = {}
            programs, pairs, gfd, skipped = prep.collect(root, noop, counts)
            self.assertEqual((len(programs), pairs, gfd, skipped), (2, {}, 0, 0))
            self.assertEqual(counts, {"sharcfb": 3})
            for record, mode in zip(programs, (1, 0)):
                self.assertEqual(struct.unpack_from("<II", record), (8, mode))
                self.assertEqual(record[8:172], binary()[16 : 16 + 164])
                self.assertEqual(record[172:], EXPORT)
            self.assertEqual((root / "Example.szs").read_bytes(), packed)
            self.assertEqual(len(list(root.iterdir())), 2)

    @unittest.skipUnless(os.name == "nt", "Windows shader workers")
    def test_archive_to_verified_pixel_dksh(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "content").mkdir()
            source = root / "content" / "Example.pack"
            source.write_bytes(sarc(yaz(archive(binary()))))
            logs = []
            info = prep.prepare(root, root, logs.append, noop)
            self.assertEqual(info["sharcfb"], 1)
            self.assertEqual(
                (info["pixel"], info["vertex"], info["gfd"]), (1, 0, 0), logs
            )
            native.embed(root, info, logs.append, noop)
            self.assertEqual(info["native"], 1, logs)
            jobs = next(native.batches((root / "coffee.wgs").read_bytes()))[1]
            (record,) = native.checked((root / "coffee.wdk").read_bytes(), jobs)
            self.assertEqual(record[0], 4)
            self.assertEqual(record[145:149], b"DKSH")

    def test_archive_limits_and_bad_offsets(self):
        raw = archive(binary())
        for i in range(len(raw)):
            self.assertFalse(prep.sharcfb_pixels(raw[:i], noop))
        base = 40 + 16
        for pos, value in (
            (0, 0),
            (4, 9),
            (8, 100),
            (12, 0),
            (16, 1),
            (20, 0xFFFFFFFF),
            (32, len(raw)),
            (36, 32769),
            (40, 4),
            (44, 2),
            (48, 0xFFFFFFFF),
            (52, 0xFFFFFFFF),
            (base + 8, 33),
            (base + 16, 33),
            (base + 0xA4, 0),
            (base + 0xA4, 7),
            (base + 0xA4, 0x40008),
            (base + 0xA8, 0),
            (base + 0xA8, 0xFD),
            (base + 0xA8, 0xFFFFFFFF),
            (base + 0xAC, 2),
        ):
            with self.subTest(pos=pos, value=value):
                data = bytearray(raw)
                struct.pack_into("<I", data, pos, value)
                self.assertFalse(prep.sharcfb_pixels(data, noop))
        invalid_tail = archive(binary(), bytes(16))
        self.assertFalse(prep.sharcfb_pixels(invalid_tail, noop))

    def test_bad_container_does_not_hide_next_file(self):
        body = archive(binary())
        raw = sarc(body, body)
        for pos in (0, 4, 6, 8, 12, 16, 20, 24, 26, 40, 44, 56, 60, 64, 68):
            with self.subTest(pos=pos):
                data = bytearray(raw)
                data[pos : pos + 2] = b"\xee\xee"
                self.assertFalse(prep.sarc_ranges(data, 2))
        overlap = bytearray(raw)
        struct.pack_into(">I", overlap, 56, len(body) - 1)
        self.assertFalse(prep.sarc_ranges(overlap, 2))
        self.assertFalse(prep.sarc_ranges(raw, 1))
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "0.szs").write_bytes(yaz(raw)[:-1])
            (root / "1.sarc").write_bytes(overlap)
            (root / "2.sarc").write_bytes(sarc(body))
            counts = {}
            self.assertEqual(len(prep.collect(root, noop, counts)[0]), 1)
            self.assertEqual(counts["sharcfb"], 1)

    def test_yaz0_overlap_and_rejection(self):
        for n, instruction in ((7, b"\x50\0"), (273, b"\0\0\xff")):
            raw = yaz_header(n + 1) + b"\x80A" + instruction
            self.assertEqual(prep.unpack_yaz0(raw, n + 1, noop), b"A" * (n + 1))
        for payload in (
            b"",
            b"\xff",
            b"\x80A\0",
            b"\x80A\0\0",
            b"\x80A\x10\1",
            b"\x80A\x50\0",
            b"\xffABCD!",
        ):
            with self.assertRaises(ValueError):
                prep.unpack_yaz0(yaz_header(4) + payload, 4, noop)
        with self.assertRaises(ValueError):
            prep.unpack_yaz0(yaz(b"A"), 999, noop)

    def test_budgets_and_cancellation(self):
        raw = archive(binary())
        packed = yaz(raw)
        with patch.object(prep, "MAX_EXPANDED", len(raw)):
            reader = prep.ArchiveReader(noop)
            self.assertEqual(len(list(reader.walk(packed))), 1)
            self.assertEqual(list(reader.walk(packed)), [])
        with (
            patch.object(prep, "MAX_YAZ_SECONDS", 0.1),
            patch.object(prep.time, "monotonic", side_effect=[0, 1, 2]),
        ):
            self.assertEqual(list(prep.ArchiveReader(noop).walk(packed)), [])
        with patch.object(prep, "MAX_ARCHIVE_MEMBERS", 1):
            self.assertEqual(list(prep.ArchiveReader(noop).walk(sarc(raw, raw))), [])
        nested = raw
        for _ in range(prep.MAX_ARCHIVE_DEPTH + 1):
            nested = sarc(nested)
        self.assertEqual(list(prep.ArchiveReader(noop).walk(nested)), [])
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "A.szs").write_bytes(packed)
            bank = root / "ShaderData"
            bank.mkdir()
            (bank / "Z.szs").write_bytes(yaz(archive(binary(mode=0))))
            with patch.object(prep, "MAX_CONTAINER_BYTES", len(packed)):
                programs, *_ = prep.collect(root, noop)
                self.assertEqual(
                    list(programs), prep.sharcfb_pixels(archive(binary(mode=0)), noop)
                )

        def cancel():
            raise InterruptedError()

        with self.assertRaises(InterruptedError):
            prep.unpack_yaz0(packed, len(raw), cancel)
        with self.assertRaises(InterruptedError):
            prep.sharcfb_pixels(raw, cancel)
