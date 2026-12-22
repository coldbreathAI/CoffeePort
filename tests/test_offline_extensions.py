"""Check offline post parameters and isolation of saves between applications."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class OfflineExtensions(unittest.TestCase):
    def test_guest_calls(self):
        reference = Path(
            os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD")
        )
        host = next(
            (reference.parent / "Switch2-SDK/host").glob(
                "llvm-mingw-*/bin/clang++.exe"
            ),
            None,
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for offline services")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "offline-extensions.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O1",
                    "-DNEXO_GENERIC=1",
                    "-pthread",
                    "-static",
                    "-ffunction-sections",
                    "-fdata-sections",
                    "-Wl,--gc-sections",
                    "-I",
                    ROOT / "native/include",
                    ROOT / "native/tests/check_offline_extensions.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=90,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
