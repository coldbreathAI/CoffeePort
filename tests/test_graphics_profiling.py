"""Software-only GX2 profiling on a synthetic renderer timeline."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW


class GraphicsProfiling(unittest.TestCase):
    def test_marker_observer_and_unavailable_metrics(self):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for profiling checks")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "profiling.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-pthread",
                    "-O1",
                    "-I",
                    ROOT / "native/include",
                    ROOT / "native/tests/check_graphics_profiling.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)
