"""Verify the guest keyboard queue without accessing a physical keyboard."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class KeyboardQueue(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        reference = Path(
            os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD")
        )
        host = next(
            (reference.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"),
            None,
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for keyboard queue tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.exe = Path(work.name) / "keyboard-queue.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-pthread",
                "-static",
                "-O2",
                "-DNEXO_GENERIC=1",
                "-I",
                ROOT / "native/include",
                ROOT / "native/tests/check_keyboard_queue.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work.name,
            check=True,
            timeout=60,
        )

    def check(self, case):
        subprocess.run([self.exe, case], cwd=self.exe.parent, check=True, timeout=10)

    def test_init_mode_and_clear(self):
        self.check("modes")

    def test_pending_removal_and_lookahead(self):
        self.check("mixed")

    def test_direct_text_fifo(self):
        self.check("text")

    def test_invalid_ranges_and_overlaps(self):
        self.check("ranges")

    def test_ready_prefix_and_plain_mode(self):
        self.check("prefix")
