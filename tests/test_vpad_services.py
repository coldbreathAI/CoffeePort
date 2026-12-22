"""Exercise the actual GamePad guest ABI, physical motion and input history."""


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


class VpadServices(unittest.TestCase):
    def test_gamepad(self):
        self.run_driver("check_vpad_services.cpp")

    def test_process_and_motor(self):
        self.run_driver("check_pad_process.cpp")

    def run_driver(self, source):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for GamePad tests")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "gamepad.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-O1",
                    "-I",
                    ROOT / "native/include",
                    "-DNEXO_GENERIC=1",
                    ROOT / "native/tests" / source,
                    ROOT / "native/src/motion/fusion.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
