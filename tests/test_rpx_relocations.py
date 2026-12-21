"""Use references to distinguish a linked SDK inventory from active imports."""

import struct
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest.mock import patch

from core.rpx import RPXError, compare_hle, inspect_rpx

if __package__:
    from .spanish import ES
    from .test_rpx import module, section_offset
else:
    from spanish import ES
    from test_rpx import module, section_offset


def relocated(*refs, compressed=False, link=2, target=8, stride=12, extra=b""):
    # Replace the empty .bss entry in our in-memory fixture with a RELA table.
    blob = module(compressed)
    entries = b"".join(struct.pack(">IIi", 0x02001000, (i << 8) | kind, 0) for i, kind in refs)
    data = entries + extra
    flags = 0
    if compressed:
        flags = 0x08000000
        data = struct.pack(">I", len(data)) + zlib.compress(data)
    struct.pack_into(
        ">10I", blob, 52 + 7 * 40, 0, 4, flags, 0, len(blob), len(data), link, target, 4, stride
    )
    return blob + data


class ActiveImports(unittest.TestCase):
    def inspect(self, data):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "fixture.rpx"
            path.write_bytes(data)
            return inspect_rpx(path)

    def test_only_used_symbols_and_data_slots(self):
        for packed in (True, False):
            with self.subTest(packed=packed):
                result = self.inspect(relocated((5, 10), (3, 6), (3, 4), (1, 0), compressed=packed))
                self.assertEqual(result["declared_import_count"], 4)
                self.assertEqual(result["import_count"], 2)
                self.assertEqual(result["imports"], {"lib_one": ["Alpha", "Data"]})
                self.assertEqual(result["data_imports"], {"lib_one": ["Data"]})
                self.assertEqual(compare_hle(result)["function_count"], 1)

    def test_no_evidence_does_not_prune(self):
        for blob in (module(), relocated(), relocated((0, 0), (1, 0))):
            result = self.inspect(blob)
            self.assertNotIn("declared_import_count", result)
            self.assertEqual(result["import_count"], 4)

    def test_section_relative_imports_are_retained(self):
        result = self.inspect(relocated((7, 1)))
        self.assertEqual(result["imports"], {"lib_one": ["Alpha", "Zed"]})
        self.assertEqual(result["data_imports"], {})

    def test_invalid_relocations(self):
        for kwargs in ({"link": 8}, {"link": 99}, {"target": 9}, {"stride": 8}, {"extra": b"x"}):
            with self.subTest(kwargs=kwargs), self.assertRaises(RPXError):
                self.inspect(relocated((2, 1), **kwargs))
        with self.assertRaisesRegex(RPXError, ES["nonexistent"]):
            self.inspect(relocated((9, 10)))
        with patch("core.rpx._MAX_RELOCATIONS", 1), self.assertRaisesRegex(RPXError, ES["too_many"]):
            self.inspect(relocated((4, 10), (3, 1), compressed=True))

    def test_discarded_names_are_still_checked(self):
        blob = relocated((4, 10))
        struct.pack_into(">I", blob, section_offset(blob, 2) + 16, 0xFFFFFFFF)
        with self.assertRaises(RPXError):
            self.inspect(blob)
