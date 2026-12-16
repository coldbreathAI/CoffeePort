"""Guest ABI tests for local identity, friend requests and unavailable devices."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class LocalCompat(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        reference = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host = next(
            (reference.parent / "Switch2-SDK/host").glob(
                "llvm-mingw-*/bin/clang++.exe"
            ),
            None,
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for local service tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.exe = Path(work.name) / "local-compat.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-static",
                "-O2",
                "-I",
                ROOT / "native/include",
                ROOT / "native/tests/check_local_compat.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work.name,
            check=True,
            timeout=90,
        )

    def check(self, mode):
        subprocess.run([self.exe, mode], cwd=self.exe.parent, check=True, timeout=10)

    def test_local_identity(self):
        self.check("identity")

    def test_friends_offline(self):
        self.check("friends")

    def test_disconnected_microphone(self):
        self.check("mic")

    def test_external_data(self):
        self.check("external")

    def test_resolver_callbacks(self):
        self.check("resolver")
