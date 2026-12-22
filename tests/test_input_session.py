"""Check keyboard callback and daemon lifecycle across nested guest calls."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class InputSession(unittest.TestCase):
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
            raise RuntimeError("Host C++ compiler required for guest session tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.exe = Path(work.name) / "input_session.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-pthread",
                "-static",
                "-O1",
                "-I",
                ROOT / "native/include",
                ROOT / "native/tests/check_input_session.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work.name,
            check=True,
            timeout=90,
        )

    def check(self, mode):
        subprocess.run([self.exe, mode], cwd=self.exe.parent, check=True, timeout=10)

    def test_keyboard_query_generation(self):
        self.check("keyboard")

    def test_daemon_deferred_resume(self):
        self.check("daemon")
