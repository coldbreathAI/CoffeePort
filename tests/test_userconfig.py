"""Verify UserConfig against synthetic guest memory without any host settings."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class UserConfig(unittest.TestCase):
    def test_guest_settings_bounds_types_handles_and_callbacks(self):
        ww = Path(
            os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD")
        )
        host = next(
            (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for UserConfig tests")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "userconfig.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-O1",
                    "-pthread",
                    "-DNEXO_GENERIC=1",
                    "-I",
                    ROOT / "native/src",
                    "-I",
                    ROOT / "native/include",
                    ROOT / "native/tests/check_userconfig.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=90,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
