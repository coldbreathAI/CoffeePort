"""Translation must preserve the third coordinate of a declared volume texture."""

import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from core import shader_prep as prep


def volume_gfd(ty=3, slot=2):
    def block(kind, data):
        return struct.pack(">4s7I", b"BLK{", 32, 1, 0, kind, len(data), 0, 0) + data

    # TEX clause, export R1, one SAMPLE_LZ from resource 2 with R0.xyz.
    p = struct.pack(
        "<8I",
        2,
        1 << 23,
        1 << 15,
        (0x28 << 23) | (1 << 21) | 0x688,
        19 | (2 << 8),
        0xF0000001 | (0x688 << 9),
        (2 << 15) | (0x88 << 20),
        0,
    )
    h = bytearray(0xE8)
    struct.pack_into(">I", h, 8, 1)
    struct.pack_into(">I", h, 16, 1)
    struct.pack_into(">I", h, 0x94, 15)
    struct.pack_into(">I", h, 0x98, 1)
    struct.pack_into(">I", h, 0xA4, len(p))
    struct.pack_into(">II", h, 0xD0, 1, 0xD06000E8)
    h.extend(struct.pack(">III", 0xCA7000F4, ty, slot))
    h.extend(b"lut\0")
    h.extend(
        struct.pack(
            ">10I", 0x7D424C4B, 40, 0, 0xF8, 0xD0600000, 4, 0xD06000F4, 0, 0, 0xD06000F8
        )
    )
    return (
        struct.pack(">4s7I", b"Gfx2", 32, 7, 1, 2, 0, 0, 0)
        + block(6, h)
        + block(7, p)
        + block(1, b"")
    )


class VolumeShaderTests(unittest.TestCase):
    def test_pixel_volume_dimension(self):
        programs = [prep.pixel_records(volume_gfd(ty=k))[0] for k in (3, 1)]
        with tempfile.TemporaryDirectory() as work:
            packed, n = prep.translate(programs, Path(work), lambda: None)
        self.assertEqual(n, 2)
        at = 4
        for dim, coords in ((3, b"R0f.x,R0f.y,R0f.z"), (2, b"R0f.x,R0f.y")):
            tag, vertex, key, length, size = struct.unpack_from("<BBQII", packed, at)
            src = zlib.decompress(packed[at + 18 : at + 18 + length])
            self.assertEqual(
                (tag, vertex, key, size), (1, 0, prep.glsl_hash(src), len(src))
            )
            self.assertIn(f"sampler{dim}D textureUnitPS2".encode(), src)
            self.assertIn(
                f"textureLod(textureUnitPS2, vec{dim}(".encode() + coords + b")", src
            )
            at += 18 + length
        self.assertEqual(at, len(packed))

    def test_ignore_unusable_metadata(self):
        record = volume_gfd()
        for o, v in (
            (12, 0),
            (0x40 + 0xD0, 19),
            (0x40 + 0xD4, 0xD060FFF0),
            (0x40 + 0xE8, 0xCA700000),
            (0x40 + 0xF0, 18),
            (0x40 + 0xF8, 0),
            (0x40 + 0xF8 + 12, 0xFFFFFFFF),
        ):
            invalid = bytearray(record)
            struct.pack_into(">I", invalid, o, v)
            self.assertEqual(
                prep.pixel_records(invalid), prep.pixel_records(volume_gfd(ty=1))
            )
        for slot in (0, 1, 17):
            (input_record,) = prep.pixel_records(volume_gfd(slot=slot))
            self.assertEqual(struct.unpack_from("<I", input_record, 4)[0], 2 << slot)
