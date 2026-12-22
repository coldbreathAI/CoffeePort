"""Synthetic guest records for launch information and offline data descriptors."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class GuestRecords(unittest.TestCase):
    def test_guest_value_objects(self):
        if sys.platform == "win32" and shutil.which("wsl.exe"):
            subprocess.run(
                ["wsl.exe", "--exec", "python3", "-B", "tests/test_guest_records.py"],
                cwd=ROOT,
                timeout=120,
                check=True,
            )
            return
        if sys.platform != "linux":
            self.skipTest("Linux or WSL required for the fixed Cafe guest mapping")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "records"
            subprocess.run(
                [
                    shutil.which("g++") or "clang++",
                    "-std=c++20",
                    "-O1",
                    "-pthread",
                    "-Inative/include",
                    "native/tests/check_guest_records.cpp",
                    "-lz",
                    "-o",
                    exe,
                ],
                cwd=ROOT,
                check=True,
                timeout=90,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)


if __name__ == "__main__":
    unittest.main()
