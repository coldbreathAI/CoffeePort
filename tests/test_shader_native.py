import os
import struct
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest.mock import patch

from core import presentation, report, shader_prep
from core import shader_native as sn
from tests.spanish import ES


def source(vs, src):
    raw = src.encode()
    packed = zlib.compress(raw)
    return (
        struct.pack(
            "<BBQII", 1, vs, shader_prep.glsl_hash(raw, vs), len(packed), len(raw)
        )
        + packed
    )


VS = source(
    True,
    """#version 450
#ifdef VULKAN
#define SET_POSITION(p) gl_Position = p
#endif
void main()
{
    SET_POSITION(vec4(1.0, 0.0, 0.5, 1.0));
}
""",
)
PS = source(
    False,
    """#version 450
layout(location = 0) out vec4 color;
void main()
{
    color = vec4(0.25, 0.75, 0.5, 1.0);
}
""",
)
SEED = b"WGS1" + VS + PS


class ShaderNative(unittest.TestCase):
    @unittest.skipUnless(os.name == "nt", "Portable Windows worker")
    def test_t239_both_stages(self):
        with tempfile.TemporaryDirectory() as work:
            logs = []
            blob, n = sn.compile_seed(SEED, Path(work), lambda: None, logs.append)
            self.assertEqual(n, 2, logs)
            self.assertEqual(list(Path(work).iterdir()), [])
            keys = next(sn.batches(SEED))[1]
            records = list(sn.checked(blob, keys))
            self.assertEqual([r[0] for r in records], [0, 4])
            for r in records:
                self.assertEqual(r[145:149], b"DKSH")
            for pos in (0, 8, 16, 17, 25, 16 + 145, 16 + 145 + 256):
                corrupt = bytearray(blob)
                corrupt[pos] = 77 if pos == 25 else corrupt[pos] ^ 1
                with self.assertRaises(ValueError):
                    list(sn.checked(corrupt, keys))
            for bad in (blob[:-1], blob + records[-1], blob + b"\0"):
                with self.assertRaises(ValueError):
                    list(sn.checked(bad, keys))

    @unittest.skipUnless(os.name == "nt", "Portable Windows worker")
    def test_bad_program_keeps_good_program_and_fallback(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            broken = source(False, "#version 450\nvoid main() { ??? }\n")
            seed = SEED + broken
            (folder / "coffee.wgs").write_bytes(seed)
            info = {}
            sn.embed(folder, info, lambda s: None, lambda: None)
            self.assertEqual(info["native"], 2)
            self.assertEqual((folder / "coffee.wgs").read_bytes(), seed)
            self.assertEqual(
                (folder / "coffee.wdk").stat().st_size, info["native_bytes"]
            )

    @unittest.skipUnless(os.name == "nt", "Portable Windows worker")
    def test_retry_failed_batch(self):
        original = sn.subprocess.Popen
        with (
            tempfile.TemporaryDirectory() as d,
            patch.object(sn.subprocess, "Popen") as run,
        ):
            failed = run.return_value.__enter__.return_value
            failed.poll.return_value = failed.returncode = 1

            def worker(*args, **kwargs):
                return (
                    run.return_value
                    if run.call_count == 1
                    else original(*args, **kwargs)
                )

            run.side_effect = worker
            stats = {}
            blob, n = sn.compile_seed(
                SEED, Path(d), lambda: None, lambda msg: None, stats=stats
            )
            self.assertEqual((run.call_count, n, stats), (3, 2, {"recovered": 2}))
            self.assertEqual(len(list(sn.checked(blob, next(sn.batches(SEED))[1]))), 2)
            self.assertEqual(list(Path(d).iterdir()), [])

    def test_three_failed_primary_batches_still_retry(self):
        from unittest.mock import MagicMock

        seed = b"WGS1" + b"".join(
            source(False, f"void main() {{ /* {i} */ }}") for i in range(384)
        )
        sizes = []

        def run(*args, cwd, **kwargs):
            proc = MagicMock()
            proc.__enter__.return_value = proc
            n = len(next(sn.batches((cwd / "input.wgs").read_bytes()))[1])
            sizes.append(n)
            proc.returncode = proc.poll.return_value = int(n > 64)
            if n <= 64:
                (cwd / "output.wdk").write_bytes(sn.HEADER)
            return proc

        with (
            tempfile.TemporaryDirectory() as d,
            patch.object(sn.subprocess, "Popen", side_effect=run),
            patch.object(
                sn, "checked", side_effect=lambda data, keys: (b"data" for _ in keys)
            ),
        ):
            stats = {}
            _, n = sn.compile_seed(
                seed, Path(d), lambda: None, lambda msg: None, stats=stats
            )
            self.assertEqual((n, stats["recovered"]), (384, 384))
            self.assertEqual(sizes, [128] * 3 + [64] * 6)

    def test_fallback_and_bounds(self):
        for bad in (
            b"WGS1\1",
            b"WGS2",
            SEED + VS,
            SEED[:-1],
            SEED[:18] + struct.pack("<I", 2**31) + SEED[22:],
        ):
            with self.assertRaises(ValueError):
                list(sn.batches(bad))
        with tempfile.TemporaryDirectory() as d, patch.object(sn, "HOST_SHA", "f" * 64):
            folder = Path(d)
            (folder / "coffee.wgs").write_bytes(SEED)
            info = {}
            sn.embed(folder, info, lambda s: None, lambda: None)
            self.assertEqual(info, {"native": 0, "native_bytes": 0})
            self.assertEqual((folder / "coffee.wgs").read_bytes(), SEED)
            self.assertEqual((folder / "coffee.wdk").read_bytes(), b"")
            self.assertIn("coffee_native_end:", (folder / "coffee.s").read_text())

    def test_cancel_terminates_batch(self):
        with (
            tempfile.TemporaryDirectory() as d,
            patch.object(sn.subprocess, "Popen") as start,
        ):
            proc = start.return_value.__enter__.return_value
            proc.poll.return_value = None
            calls = 0

            def check():
                nonlocal calls
                calls += 1
                if calls == 2:
                    raise InterruptedError

            with self.assertRaises(InterruptedError):
                sn.compile_seed(SEED, Path(d), check, lambda s: None)
            proc.terminate.assert_called_once()
            proc.wait.assert_called_once()
            self.assertEqual(list(Path(d).iterdir()), [])

    def test_report_distinguishes_sources_from_native_programs(self):
        old = {"scanned": True, "gfd": 128, "pixel": 12, "vertex": 8, "bytes": 2048}
        self.assertIsNone(report.native_count({"shader_sources": old}))
        for n, size in ((0, 0), (12, 16384), (20, 16384)):
            info = dict(old, native=n, native_bytes=size)
            self.assertEqual(report.native_count({"shader_sources": info}), n)
        for n, size in (
            (-1, 0),
            (21, 16384),
            (True, 4096),
            (1, 0),
            (10, 32 << 20),
            (1, "0"),
        ):
            info = dict(old, native=n, native_bytes=size)
            self.assertIsNone(report.native_count({"shader_sources": info}))
        for lang, text in (
            ("en", "12 compiled on PC"),
            ("es", ES["twelve_compiled_on_pc"]),
        ):
            out = presentation.short_progress("Shaders · PC 20/20 · DKSH 12", lang)
            self.assertIn(text, out)
            self.assertIn("20/20", out)
