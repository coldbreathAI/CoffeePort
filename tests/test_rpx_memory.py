"""Synthetic big-endian Wii U sections. No title files required."""

import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from core import rpx, rpx_memory
from tests.spanish import ES


def image(
    code=0x02000000,
    entry=None,
    payload=b"code",
    data=0x10000000,
    bss=0x200,
    extra=(),
    compressed=False,
):
    flags = 6
    if compressed:
        flags |= 0x08000000
        payload = struct.pack(">I", len(payload)) + zlib.compress(payload)
    sections = [
        (0, 0, 0, b""),
        (3, 2, 0xC0000000, b"\0"),  # high tables are translated, not mapped
        (1, flags, code, payload),
        (8, 3, data, bss),
        *extra,
    ]
    out = bytearray(
        struct.pack(
            ">16sHHIIIIIHHHHHH",
            b"\x7fELF\1\2\1\xca\xfe",
            0xFE01,
            20,
            1,
            code if entry is None else entry,
            0,
            52,
            0,
            52,
            0,
            0,
            40,
            len(sections),
            1,
        )
    )
    out.extend(bytes(40 * len(sections)))
    for i, (kind, flags, addr, body) in enumerate(sections):
        length = body if kind == 8 else len(body)
        struct.pack_into(
            ">10I",
            out,
            52 + i * 40,
            0,
            kind,
            flags,
            addr,
            0 if kind == 8 else len(out),
            length,
            0,
            0,
            4,
            0,
        )
        if kind != 8:
            out.extend(body)
    return out


class MemoryPlan(unittest.TestCase):
    def plan(self, **kwargs):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "module.rpx"
            path.write_bytes(image(**kwargs))
            return rpx_memory.plan(path)

    def test_existing_minimum_and_exact_boundary(self):
        self.assertEqual(self.plan(), 0x04000000)
        self.assertEqual(self.plan(code=0x03FFFFFC), 0x04000000)
        self.assertEqual(self.plan(code=0x04000000), 0x04010000)
        self.assertEqual(self.plan(code=0x0FFFFFFC), 0x10000000)

    def test_uses_uncompressed_size_and_counts_nobits(self):
        self.assertEqual(self.plan(code=0x03FFFFFC, compressed=True), 0x04000000)
        self.assertEqual(
            self.plan(code=0x03FFFFFC, payload=bytes(0x10008), compressed=True),
            0x04020000,
        )
        self.assertEqual(self.plan(extra=[(8, 3, 0x05601000, 0x1000)]), 0x05610000)

    def test_preserves_mem2_heap(self):
        self.assertEqual(self.plan(data=0x4FFFE000, bss=0xFFF), 0x04000000)
        for data, size in (
            (0x4FFFE000, 0x1000),
            (0x60000000, 4),
            (0x10000000, 0),
            (0x40000000, 0xFFFFFFFF),
        ):
            with self.subTest(data=data, size=size), self.assertRaises(rpx.RPXError):
                self.plan(data=data, bss=size)

    def test_rejects_straddling_or_unbacked_sections(self):
        for code in (0x01FFFFFC, 0x0FFFFFFC, 0x50000000, 0x60000000):
            with (
                self.subTest(code=code),
                self.assertRaisesRegex(rpx.RPXError, f"0x{code:08X}"),
            ):
                self.plan(code=code, payload=b"12345678")

    def test_entry_needs_a_full_aligned_instruction(self):
        for entry in (0x02000001, 0x02000004, 0x10000000):
            with (
                self.subTest(entry=entry),
                self.assertRaisesRegex(rpx.RPXError, ES["entry"]),
            ):
                self.plan(entry=entry, payload=b"1234567")

    def test_sections_may_touch_but_not_overlap(self):
        self.assertEqual(self.plan(extra=[(1, 3, 0x10000200, b"x")]), 0x04000000)
        with self.assertRaisesRegex(rpx.RPXError, ES["overlap"]):
            self.plan(extra=[(1, 3, 0x100001FF, b"x")])

    def test_compressed_header_must_fit_the_section(self):
        with self.assertRaisesRegex(rpx.RPXError, "zlib"):
            self.plan(extra=[(1, 0x08000002, 0x04000000, b"123")])
