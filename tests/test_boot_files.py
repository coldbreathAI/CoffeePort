"""Check the real boot index and the C++ SD streaming path on a small fixture."""

import hashlib
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from core import boot_files

ROOT = Path(__file__).resolve().parents[1]
WW = Path(
    os.environ.get(
        "NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"
    )
)


class Startup(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.game = self.work / "game"
        self.data = {
            "code/game.rpx": b"RPX",
            "content/tiny.dat": bytes([1, 0, 2, 3, 4]),
            "content/movie.bin": b"v" * (1024 * 1024 + 1),
            "meta/empty": b"",
        }
        self.entries = {}
        for name, value in self.data.items():
            f = self.game / name
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(value)
            self.entries[name] = hashlib.sha256(value).hexdigest()

    def test_inventory_and_hashes(self):
        (self.work / "coffee.s").write_text(".global coffee_seed_end\n")
        boot_files.embed(self.game, self.entries, self.work, lambda: None, print)
        index = (self.work / "coffee.files").read_bytes()
        self.assertIn("coffee_files_start:", (self.work / "coffee.s").read_text())
        self.assertEqual(
            struct.unpack_from("<4sIQ", index),
            (b"CFI1", 4, sum(map(len, self.data.values()))),
        )
        self.assertEqual(index[16:48], hashlib.sha256(index[:16] + index[48:]).digest())
        self.assertNotIn(str(self.game).encode(), index)
        off = 48
        for name, data in self.data.items():
            n, size, digest = boot_files.ENTRY.unpack_from(index, off)
            off += 38
            self.assertEqual(
                (n, index[off : off + size].decode(), digest),
                (len(data), name, hashlib.sha256(data).digest()),
            )
            off += size
        self.assertEqual(off, len(index))

    def test_read_only_game_tree(self):
        for name in (
            "content/../save/test",
            "content/.",
            "save/data",
            "/content/a",
            "code//x",
            "content/g:",
            "meta/..",
        ):
            with self.subTest(name=name), self.assertRaises(ValueError):
                boot_files.pack(self.game, {name: "a" * 64}, lambda: None)

    def test_stream_verify_cached_reads_skip_and_corruption(self):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        sums = {
            key: bytes([sum(data) & 255]).hex() + "00" * 31
            for key, data in self.data.items()
        }
        (self.work / "coffee.files").write_bytes(
            boot_files.pack(self.game, sums, lambda: None)
        )
        exe = self.work / "check-boot.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++17",
                "-O2",
                "-static",
                "-I",
                ROOT / "native/src",
                ROOT / "native/tests/check_boot_files.cpp",
                "-o",
                exe,
            ],
            cwd=self.work,
            check=True,
            timeout=60,
        )
        subprocess.run([exe], cwd=self.work, check=True, timeout=20)
