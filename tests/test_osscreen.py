"""Validate both CPU display paths through the GX2 submission boundary."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ScreenServices(unittest.TestCase):
    def test_guest_draw_and_flip(self):
        ref = Path(os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"))
        host = next((ref.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for screen tests")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "screen.exe"
            subprocess.run([
                compiler, "-std=c++20", "-static", "-O1", "-DNEXO_GENERIC=1",
                "-I", ROOT / "native/include", ROOT / "native/tests/check_osscreen.cpp",
                "-o", exe,
            ], cwd=work, check=True, timeout=60)
            subprocess.run([exe], cwd=work, check=True, timeout=10)
