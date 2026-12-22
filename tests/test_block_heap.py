"""Run Cafe block-heap imports with synthetic guest memory and the PPC ABI."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW


class BlockHeap(unittest.TestCase):
    def test_guest_block_allocator(self):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for Cafe block heaps")
        native = ROOT / "native"
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "block-heap.exe"
            ppc = (native / "include/ppc.h").read_text("utf-8")
            anchor = "typedef struct Cpu {"
            self.assertIn(anchor, ppc)
            exe.with_name("ppc.h").write_text(
                ppc.replace(
                    anchor,
                    "#undef PPC_MEM_BASE\n"
                    "alignas(8) static uint8_t test_base[0x30000];\n"
                    "#define PPC_MEM_BASE test_base\n" + anchor,
                ),
                encoding="utf-8",
            )
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O2",
                    "-static",
                    "-pthread",
                    "-I",
                    work,
                    "-I",
                    native / "src",
                    native / "tests/check_block_heap.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)
