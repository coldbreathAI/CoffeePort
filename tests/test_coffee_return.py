"""Exercise the native return shortcut without a mounted console or game files."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW


class ReturnToLauncher(unittest.TestCase):
    def test_controller_protocol_and_launcher_validation(self):
        host = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "return.exe"
            subprocess.run(
                [compiler, "-std=c++20", "-static", "-I", ROOT / "native/src",
                 ROOT / "native/test/coffee_return.cpp", "-o", exe],
                cwd=work, check=True, timeout=90,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)


if __name__ == "__main__":
    unittest.main()
