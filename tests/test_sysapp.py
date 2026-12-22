"""Verify SysApp against the shared copy buffer and ProcUI implementation."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class SysAppTests(unittest.TestCase):
    def test_title_arguments_and_procui(self):
        ww = Path(os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"))
        host = next((ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for SysApp tests")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "sysapp.exe"
            subprocess.run(
                [
                    compiler, "-std=c++20", "-static", "-O1", "-pthread", "-DNEXO_GENERIC=1",
                    "-I", ROOT / "native/src",
                    "-I", ROOT / "native/include",
                    ROOT / "native/tests/check_sysapp.cpp", "-o", exe,
                ],
                cwd=work, check=True, timeout=90,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
