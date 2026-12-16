"""Run the real generic FS worker and save service with an isolated guest mapping."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def check_worker():
    # The guest harness reserves a fixed Linux mapping with MAP_FIXED_NOREPLACE.
    # Its save and content trees live under the temporary directory as well.
    compiler = shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        raise RuntimeError("Host C++ compiler required for Cafe async FS tests")
    with tempfile.TemporaryDirectory() as work:
        exe = Path(work) / "async-test"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O1",
                "-DNEXO_GENERIC=1",
                "-pthread",
                "-ffunction-sections",
                "-fdata-sections",
                "-Wl,--gc-sections",
                "-Inative/include",
                "-Inative/src",
                "native/test/fs_async.cpp",
                "native/src/hle/fs.cpp",
                "native/src/hle/os_time.cpp",
                "-o",
                exe,
            ],
            cwd=ROOT,
            check=True,
            timeout=90,
        )
        subprocess.run([exe], cwd=work, check=True, timeout=15)


class AsyncBlocks(unittest.TestCase):
    def test_exclusion_callback_resubmit_and_result(self):
        if sys.platform == "linux":
            check_worker()
        elif sys.platform == "win32" and shutil.which("wsl.exe"):
            subprocess.run(
                [
                    "wsl.exe",
                    "--exec",
                    "python3",
                    "-B",
                    "tests/test_async_blocks.py",
                    "--host",
                ],
                cwd=ROOT,
                check=True,
                timeout=120,
            )
        else:
            self.skipTest("Linux or WSL required for the fixed Cafe guest mapping")


if __name__ == "__main__":
    if sys.argv[1:] == ["--host"] and sys.platform == "linux":
        check_worker()
    else:
        unittest.main()
