"""Construct synthetic modules in memory without using game files."""

import hashlib
import json
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from core.rpx import RPXError, compare_hle, inspect_rpx

if __package__:
    from .spanish import ES
else:
    from spanish import ES


def module(compress=False, code=b"\0" * 8):
    labels = [
        b"",
        b".shstrtab",
        b".symtab",
        b".strtab",
        b".fimport_lib_one",
        b".dimport_lib_one",
        b".fimport_gfx",
        b".bss",
        b".text",
    ]
    names = b"\0".join(labels) + b"\0"
    strings = b"\0Zed\0Alpha\0Data\0Draw\0Local\0"

    def symbol(name, section, kind):
        return struct.pack(">IIIBBH", strings.index(name + b"\0"), 0, 0, 0x10 | kind, 0, section)

    symbols = (
        bytes(16)
        + symbol(b"Zed", 4, 2)
        + symbol(b"Alpha", 4, 2)
        + symbol(b"Data", 5, 1)
        + symbol(b"Draw", 6, 2)
        + symbol(b"Alpha", 4, 2)
        + symbol(b"Local", 8, 2)
        + symbol(b"Local", 4, 3)
        + symbol(b"Local", 0xFFF1, 0)
    )
    payloads = [b"", names, symbols, strings, b"lib_one", b"lib_one", b"gfx", b"", code]
    kinds = [0, 3, 2, 3, 0x80000002, 0x80000002, 0x80000002, 8, 1]
    output = bytearray(
        struct.pack(
            ">16sHHIIIIIHHHHHH",
            b"\x7fELF\1\2\1\xca\xfe",
            0xFE01,
            20,
            1,
            0x02001000,
            0,
            52,
            0,
            52,
            0,
            0,
            40,
            len(labels),
            1,
        )
    )
    output.extend(bytes(40 * len(labels)))
    for i, raw in enumerate(payloads):
        packed = compress and i in (1, 2, 3, 8)
        if packed:
            raw = struct.pack(">I", len(raw)) + zlib.compress(raw)
        struct.pack_into(
            ">10I",
            output,
            52 + i * 40,
            names.index(labels[i] + b"\0"),
            kinds[i],
            0x08000000 if packed else 0,
            0,
            len(output) if raw else 0,
            64 * 1024 * 1024 if i == 7 else len(raw),
            3 if i == 2 else 0,
            0,
            0,
            16 if i == 2 else 0,
        )
        output.extend(raw)
    return output


def section_offset(blob, index):
    return struct.unpack_from(">I", blob, 52 + index * 40 + 16)[0]


class TestRPX(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def inspect(self, data, extension="rpx"):
        path = self.root / ("ejemplo." + extension)
        path.write_bytes(data)
        return inspect_rpx(path)

    def test_imports_compressed_and_uncompressed(self):
        for compressed, extension in ((True, "rpx"), (False, "rpl")):
            with self.subTest(compressed=compressed):
                data = module(compressed)
                report = self.inspect(data, extension)
                self.assertEqual(json.loads(json.dumps(report)), report)
                self.assertEqual(report["sha256"], hashlib.sha256(data).hexdigest())
                self.assertEqual(report["size"], len(data))
                self.assertEqual(report["entry"], 0x02001000)
                self.assertEqual(report["section_count"], 9)
                self.assertEqual(report["compressed_sections"], 4 if compressed else 0)
                self.assertEqual(report["imports"], {"gfx": ["Draw"], "lib_one": ["Alpha", "Data", "Zed"]})
                self.assertEqual(report["import_count"], 4)
                self.assertEqual(report["data_imports"], {"lib_one": ["Data"]})

    def test_multiblock_compressed_code(self):
        data = module(True, b"a" * (4 * 1024 * 1024))
        self.assertEqual(self.inspect(data)["import_count"], 4)
        data[-1] ^= 0xFF
        with self.assertRaises(RPXError):
            self.inspect(data)

    def test_invalid_headers_and_indices(self):
        for field, offset, value in (
            ("magic", 0, b"\0"),
            ("endian", 5, b"\1"),
            ("machine", 18, b"\0\x28"),
            ("type", 16, b"\0\1"),
            ("section stride", 46, b"\0\x14"),
            ("count", 48, b"\xff\xff"),
            ("name index", 50, b"\0\x10"),
            ("string offset", 92, b"\xff" * 4),
            ("overlap", 92 + 16, b"\0" * 4),
            ("out of file", 92 + 16, b"\xff" * 4),
            ("symbol table link", 132 + 24, b"\0\0\0\x08"),
            ("symbol alignment", 132 + 20, b"\0\0\0\x0f"),
        ):
            with self.subTest(field=field), self.assertRaises(RPXError):
                data = module()
                data[offset : offset + len(value)] = value
                self.inspect(data)

    def test_truncated(self):
        for count in (0, 20, 52, 360, -1):
            with self.subTest(count=count), self.assertRaises(RPXError):
                self.inspect(module()[:count])

    def test_invalid_symbol(self):
        for offset, value in ((0, b"\xff" * 4), (14, b"\0\xfa")):
            with self.subTest(offset=offset), self.assertRaises(RPXError):
                data = module()
                start = section_offset(data, 2) + 16 + offset
                data[start : start + len(value)] = value
                self.inspect(data)

    def test_compression_bounds(self):
        for size in (1, 0xFFFFFFFF, 0x04000001, 1000):
            with self.subTest(size=size), self.assertRaises(RPXError):
                data = module(True)
                struct.pack_into(">I", data, section_offset(data, 1), size)
                self.inspect(data)

    def test_compression_trailing_bytes_and_incomplete_stream(self):
        for count in (1, -1):
            with self.subTest(count=count), self.assertRaises(RPXError):
                data = module(True)
                struct.pack_into(">I", data, 52 + 8 * 40 + 20, len(data) - section_offset(data, 8) + count)
                self.inspect(data + b"x")

    def test_compare_hle(self):
        report = self.inspect(module())
        with self.assertRaises(RPXError):
            compare_hle(report, self.root)
        (self.root / "hle").mkdir()
        (self.root / "hle" / "test.cpp").write_text(
            """
        HLE(lib_one, Alpha) {}
        HLE(other, Zed) {}
        // HLE(lib_one, Zed) {}
        /*
        HLE(lib_one, Zed) {}
        */
        #define DISPLAY(name) HLE(gfx, name)
        DISPLAY(Draw) {}
        """,
            encoding="utf-8",
        )
        result = compare_hle(report, self.root)
        self.assertEqual(result["function_count"], 3)
        self.assertEqual(result["matched_count"], 2)
        self.assertEqual(result["unmatched_count"], 1)
        self.assertEqual(result["unmatched"], {"lib_one": ["Zed"]})
        self.assertEqual(result["data_imports"], {"lib_one": ["Data"]})
        self.assertIn(ES["no_guarantee"], result["note"])


if __name__ == "__main__":
    unittest.main()
