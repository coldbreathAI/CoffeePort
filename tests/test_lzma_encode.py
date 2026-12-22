"""Check guest encoder entry points with an independent Python/liblzma decoder."""

import lzma
import os
import random
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class LzmaEncode(unittest.TestCase):
    def test_roundtrip(self):
        ref = Path(os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"))
        host = next((ref.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            exe = folder / "encoder.exe"
            subprocess.run(
                [compiler, "-std=c++20", "-pthread", "-static", "-O2",
                 "-I", ROOT / "native/include", ROOT / "native/tests/check_lzma_encode.cpp",
                 *(ROOT / "native/src/hle" / f"sdk_{m}.cpp" for m in ("LzmaEnc", "Lzma2Enc", "LzFind")),
                 "-o", exe], cwd=work, check=True, timeout=100,
            )
            data = random.Random(434).randbytes(121000) + b"abccba" * 6500
            (folder / "input.bin").write_bytes(data)
            subprocess.run([exe], cwd=work, check=True, timeout=30)
            for name in ("simple", "once", "mem", "lzma1", "lzma2"):
                with self.subTest(name=name):
                    filters = [{"id": lzma.FILTER_LZMA2 if name == "lzma2" else lzma.FILTER_LZMA1,
                                "dict_size": 65536, "lc": 3, "lp": 0, "pb": 2}]
                    dec = lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=filters)
                    self.assertEqual(dec.decompress((folder / f"{name}.bin").read_bytes()), data)
                    if name in {"once", "mem", "lzma2"}:
                        self.assertTrue(dec.eof)
