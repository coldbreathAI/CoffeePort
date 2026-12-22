"""Run Cafe MP queues with real big-endian stores and synthetic callbacks."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW


class TaskQueue(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for MP tests")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        src = ROOT / "native/src"
        ppc = (ROOT / "native/include/ppc.h").read_text("utf-8")
        anchor = "typedef struct Cpu {"
        (work / "ppc.h").write_text(
            ppc.replace(anchor, "#undef PPC_MEM_BASE\n"
                        "alignas(8) static uint8_t test_base[0x20000];\n"
                        "#define PPC_MEM_BASE test_base\n" + anchor),
            encoding="utf-8",
        )
        cls.exe = work / "queue.exe"
        subprocess.run(
            [compiler, "-std=c++20", "-O2", "-static", "-pthread", "-I", work,
             "-I", src, "-I", src / "hle", ROOT / "native/tests/check_coreinit_mp.cpp",
             "-o", cls.exe],
            cwd=work, check=True, timeout=60,
        )

    def run_case(self, mode):
        subprocess.run([self.exe, mode], cwd=self.exe.parent, check=True, timeout=8)

    def test_guest_abi_and_replay(self):
        self.run_case("replay")

    def test_batch_stop_and_resume(self):
        self.run_case("batch")

    def test_concurrent_workers_and_wait(self):
        self.run_case("workers")

    def test_guest_worker_cancellation_and_long_timeout(self):
        self.run_case("cancellation")

    def test_bad_pointers_and_invalid_callbacks(self):
        self.run_case("invalid")
