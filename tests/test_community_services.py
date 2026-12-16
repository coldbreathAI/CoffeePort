"""Local user, add-on catalog and offline connection behavior on the guest ABI."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WW = Path(
    os.environ.get(
        "NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"
    )
)


class CommunityServices(unittest.TestCase):
    def test_offline_guest_services(self):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for offline services")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "offline-services.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-O1",
                    "-I",
                    ROOT / "native/include",
                    ROOT / "native/tests/check_community_services.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
