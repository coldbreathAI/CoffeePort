"""Test GX2 command ordering and host isolation with synthetic guest memory."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW


class StreamOutput(unittest.TestCase):
    def test_guest_commands(self):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for GX2 services")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "stream-output.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-O1",
                    "-DNEXO_GENERIC=1",
                    "-I",
                    ROOT / "native/include",
                    ROOT / "native/tests/check_stream_output.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
