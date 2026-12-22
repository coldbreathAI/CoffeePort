"""Exercise PDM in guest memory with a synthetic title and clock."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class Diary(unittest.TestCase):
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
            raise RuntimeError("Host C++ compiler required for PDM tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.exe = Path(work.name) / "diary.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-pthread",
                "-static",
                "-O1",
                "-I",
                ROOT / "native/include",
                ROOT / "native/tests/check_diary.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work.name,
            check=True,
            timeout=90,
        )

    def check(self, mode):
        subprocess.run([self.exe, mode], cwd=self.exe.parent, check=True, timeout=10)

    def test_session_records_and_lifecycle(self):
        self.check("session")

    def test_slots_and_guest_buffer_bounds(self):
        self.check("bounds")

    def test_guest_clock_changes_and_saturation(self):
        self.check("clock")
