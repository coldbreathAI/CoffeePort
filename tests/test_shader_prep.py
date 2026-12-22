import hashlib
import io
import struct
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest.mock import patch

from core import shader_prep as prep


def gfd(program=b"A" * 8, inputs=1, mode=0, index=0, end=True):
    head = struct.pack(">4s7I", b"Gfx2", 32, 7, 1, 2, 0, 0, 0)

    def block(kind, data, idx=0):
        return struct.pack(">4s7I", b"BLK{", 32, 1, 0, kind, len(data), 0, idx) + data

    words = [0] * 44
    words[4], words[41], words[43] = inputs, len(program), mode
    return (
        head
        + block(6, struct.pack(">44I", *words))
        + block(7, program, index)
        + (block(1, b"") if end else b"")
    )


def noop():
    pass


def literal_run(data):
    """Make a v0 LZO literal instruction for a synthetic block."""
    if len(data) <= 238:
        return bytes([len(data) + 17]) + data
    zeros, tail = divmod(len(data) - 19, 255)
    return bytes(zeros + 1) + bytes([tail + 1]) + data


def ue3_bank(raw):
    width = 32768
    table, payload = bytearray(), bytearray()
    for pos in range(0, len(raw), width):
        data = raw[pos : pos + width]
        encoded = literal_run(data) + b"\x11\0\0"
        table.extend(struct.pack(">II", len(encoded), len(data)))
        payload.extend(encoded)
    chunk = struct.pack(">4sIII", prep.UE3_MAGIC, width, len(payload), len(raw))
    chunk += table + payload
    prefix = prep.UE3_MAGIC + bytes(33) + struct.pack(">II", 2, 1)
    descriptor = struct.pack(">4I", len(prefix), len(raw), len(prefix) + 16, len(chunk))
    return prefix + descriptor + chunk


def output(*sources):
    return io.BytesIO(
        b"CGL1" + b"".join(struct.pack("<I", len(s)) + s for s in sources)
    )


class Shaders(unittest.TestCase):
    def test_exact_record(self):
        (record,) = prep.pixel_records(gfd(mode=1))
        self.assertEqual(struct.unpack_from("<2I", record), (8, 1))
        self.assertEqual(record[172:], b"A" * 8)

    def test_incomplete_or_irrelevant_files_do_not_compile(self):
        data = gfd()
        for i in range(len(data)):
            self.assertFalse(prep.pixel_records(data[:i]))
        for bad in [
            data + b"x",
            gfd(mode=2),
            gfd(inputs=33),
            gfd(index=1),
            gfd(end=False),
            gfd(program=b"12"),
            data.replace(b"BLK{", b"????"),
            gfd(program=b""),
        ]:
            self.assertFalse(prep.pixel_records(bad))

    def test_deduplicate_and_cancel(self):
        with tempfile.TemporaryDirectory() as t:
            root = Path(t)
            for name in ("1.gsh", "2.GFD", "3.GSH", "4.bin"):
                (root / name).write_bytes(gfd())
            programs, pairs, found, skipped = prep.collect(root, noop)
            self.assertEqual((len(programs), len(pairs), found, skipped), (1, 1, 3, 0))

            def cancel():
                raise InterruptedError()

            with self.assertRaises(InterruptedError):
                prep.collect(root, cancel)

    def test_embedded_gfd_banks(self):
        # A bank can hold PS and VS frames in arbitrary order. A separate VS
        # is never combined with an unrelated PS just because it is adjacent.
        pixel = gfd()
        vertex = bytearray(pixel)
        struct.pack_into(">I", vertex, 32 + 16, 3)
        struct.pack_into(">I", vertex, 64 + 176 + 16, 5)
        pair = vertex[:-32] + gfd(program=b"B" * 8)[32:]
        bank = b"GSMB!" + b"".join(
            struct.pack(">I", len(p)) + p + b"\x7f"
            for p in (pixel, vertex, pixel, pair)
        )
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "ExampleShaderCache.BIN").write_bytes(bank)
            (root / "level.pack").write_bytes(b"pack" + gfd(program=b"C" * 8))
            programs, pairs, found, skipped = prep.collect(root, noop)
            self.assertEqual((found, skipped), (5, 1))
            self.assertEqual(set(pairs), {bytes(pair)})
            self.assertEqual(
                {p[172:] for p in programs}, {b"A" * 8, b"B" * 8, b"C" * 8}
            )
            # The existing strict standalone parser must still reject a tail.
            self.assertFalse(prep.pixel_records(pixel + b"x"))

    def test_invalid_embedded_frames_and_cancellation(self):
        data = bytearray(gfd())
        struct.pack_into(">I", data, 32 + 20, 0xFFFFFFFF)
        good = gfd(program=b"D" * 8)
        bank = b"prefix" + data + gfd(end=False) + good + gfd()[:-1]
        self.assertEqual(list(prep.embedded_gfd(bank, noop)), [(good, False)])
        malformed = gfd(inputs=40)
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "shaders.blob").write_bytes(b"\x00" + malformed + good)
            programs, pairs, found, skipped = prep.collect(root, noop)
            self.assertEqual((len(programs), len(pairs), found, skipped), (1, 0, 2, 1))
            self.assertEqual(list(programs), prep.pixel_records(good))

        def cancel():
            raise InterruptedError()

        with self.assertRaises(InterruptedError):
            list(prep.embedded_gfd(bank, cancel))

    def test_embedded_io_budget_and_priority(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            a, b = gfd(), gfd(program=b"B" * 8)
            (root / "first.dat").write_bytes(b"!" + a)
            (root / "lastShaderCache.bin").write_bytes(b"!" + b)
            (root / "plain.gsh").write_bytes(gfd(program=b"C" * 8))
            with patch.object(prep, "MAX_CONTAINER_BYTES", len(b) + 1):
                programs, _, found, _ = prep.collect(root, noop)
                self.assertEqual(found, 2)
                self.assertEqual([p[172:] for p in programs], [b"C" * 8, b"B" * 8])
            with patch.object(prep, "MAX_FILE", len(b)):
                self.assertEqual(prep.collect(root, noop)[2], 1)

    def test_lzo_back_references(self):
        eof = b"\x11\0\0"
        for prefix, token, match in [
            (b"AB", b"\x00\x00", b"BB"),
            (b"ABCD", b"\x6c\x00", b"ABCD"),
            (b"abc", b"\x80\x00", b"ccccc"),
            (b"ABCD", b"\x22\x0c\x00", b"ABCD"),
            (b"abc", b"\x20\x01\x00\x00", b"c" * 34),
            (b"xyz" + bytes(2046), b"\x00\x00", b"xyz"),
            (b"xyz" + bytes(16382), b"\x11\x04\x00", b"xyz"),
            (b"xyz" + bytes(32765), b"\x19\x00\x00", b"xyz"),
            (b"ab", b"\x41\x00z", b"bbbz"),
        ]:
            stream = literal_run(prefix) + token + eof
            expected = prefix + match
            self.assertEqual(prep.unpack_lzo1x(stream, len(expected)), expected)
        for broken in (
            b"",
            b"\x00",
            b"\x11\0",
            b"\x40\0",
            b"\x12AZ",
            b"\x12A" + eof + b"x",
        ):
            with self.assertRaises(ValueError):
                prep.unpack_lzo1x(broken, 1)
        with self.assertRaises(ValueError):
            prep.unpack_lzo1x(b"\x12A" + eof, 131073)
        with self.assertRaises(ValueError):
            prep.unpack_lzo1x(b"\x12A" + eof, 2)

    def test_lzo_banks_rank_repeated_sources(self):
        a, b, c = [gfd(program=bytes([i]) * 8) for i in range(3)]
        raw = bytes(32720) + a + b
        blob = ue3_bank(raw)
        self.assertEqual(prep.unpack_ue3(blob, prep.ue3_lzo_table(blob), noop), raw)
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "shaderbank-0.xxx").write_bytes(blob)
            (root / "shaderbank-1.xxx").write_bytes(ue3_bank(b"prefix" + b))
            (root / "global.bin").write_bytes(b"global" + c)
            with patch.object(prep, "MAX_RECORDS", 2):
                programs, pairs, found, skipped = prep.collect(root, noop)
                self.assertEqual((len(pairs), found, skipped), (0, 4, 1))
                self.assertEqual(
                    list(programs), prep.pixel_records(c) + prep.pixel_records(b)
                )
            with patch.object(prep, "MAX_EXPANDED", len(raw)):
                self.assertEqual(prep.collect(root, noop)[2], 3)
            with patch.object(prep, "MAX_PACKAGE", 100):
                self.assertEqual(prep.collect(root, noop)[2], 1)

    def test_lzo_malformed_archive_does_not_discard_valid_sources(self):
        blob = ue3_bank(b"prefix" + gfd())
        self.assertFalse(prep.ue3_lzo_table(blob[:-1]))
        chunks = prep.ue3_lzo_table(blob)
        for offset in (chunks[0][0] + 16, len(blob) - 1):
            damaged = bytearray(blob)
            damaged[offset] ^= 1
            with self.assertRaises(ValueError):
                prep.unpack_ue3(damaged, chunks, noop)
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "shaders-0.xxx").write_bytes(damaged)
            (root / "shaders-1.xxx").write_bytes(blob)
            programs, _, found, skipped = prep.collect(root, noop)
            self.assertEqual((len(programs), found, skipped), (1, 1, 0))

        def cancel():
            raise InterruptedError()

        with self.assertRaises(InterruptedError):
            prep.unpack_ue3(blob, chunks, cancel)

    def test_different_stage_hashes_and_packed_records(self):
        text = b"#version 460\nvoid main(){}\n"
        keys = []
        for vertex in (True, False):
            packed, n = prep.pack_sources(output(text, b"", text), 3, noop, vertex)
            self.assertEqual(n, 1)
            tag, v, key, length, raw = struct.unpack_from("<BBQII", packed, 4)
            self.assertEqual(
                (tag, v, length, raw), (1, int(vertex), len(packed) - 22, len(text))
            )
            self.assertEqual(zlib.decompress(packed[22:]), text)
            self.assertEqual(key, prep.glsl_hash(text, vertex))
            keys.append(key)
        self.assertNotEqual(*keys)

    def test_malformed_output(self):
        for blob in [
            b"",
            b"CGL1",
            b"CGL1\xff\xff\xff\xff",
            b"CGL1\x03\0\0\0x",
            output(b"abc").read(),
            output(b"void main()\0").read(),
        ]:
            with self.assertRaises(ValueError):
                prep.pack_sources(io.BytesIO(blob), 1, noop)

    def test_optional_seed_no_sources(self):
        with tempfile.TemporaryDirectory() as t:
            work = Path(t)
            with patch.object(prep, "translate") as host:
                prep.prepare(work, work, lambda msg: None, noop)
                host.assert_not_called()
            self.assertEqual((work / "coffee.wgs").read_bytes(), b"WGS1")
            self.assertIn("coffee_seed_end:", (work / "coffee.s").read_text())

    def test_failure_is_local_to_stage(self):
        with tempfile.TemporaryDirectory() as t:
            work = Path(t)
            (work / "content").mkdir()
            (work / "content/example.gsh").write_bytes(gfd())
            logs = []
            with patch.object(
                prep, "translate", side_effect=[(b"WGS1abc", 1), ValueError("test")]
            ):
                receipt = prep.prepare(work, work, logs.append, noop)
            self.assertEqual(
                receipt,
                {
                    "scanned": True,
                    "gfd": 1,
                    "pixel": 1,
                    "vertex": 0,
                    "bytes": 7,
                    "skipped": 1,
                },
            )
            self.assertEqual((work / "coffee.wgs").read_bytes(), b"WGS1abc")
            self.assertIn("PS 1", logs[-2])

    def test_output_limits(self):
        text = b"#version 460\nvoid main(){}"
        for settings in ({"limit": 0}, {"space": 10}):
            self.assertEqual(
                prep.pack_sources(output(text), 1, noop, **settings), (b"WGS1", 0)
            )

    def test_helper_is_the_verified_build(self):
        self.assertEqual(
            hashlib.sha256(prep.HOST.read_bytes()).hexdigest(), prep.HOST_SHA
        )
