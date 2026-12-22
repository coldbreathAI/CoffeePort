"""Verify local UDS and DLP behavior with synthetic guest memory."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class RadioProfile(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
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
        if not compiler:
            raise RuntimeError("Host C++ compiler required for local radio tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.exe = Path(work.name) / "radio_profile.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-pthread",
                "-static",
                "-O1",
                "-I",
                ROOT / "native/include",
                ROOT / "native/tests/check_radio_profile.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work.name,
            check=True,
            timeout=90,
        )

    def check(self, mode):
        subprocess.run([self.exe, mode], cwd=self.exe.parent, check=True, timeout=10)

    def test_network_overload_and_beacon(self):
        self.check("beacon")

    def test_guest_node_name(self):
        self.check("node")

    def test_dlp_client_status_bounds(self):
        self.check("clients")
