"""Exercise command submission and full-barrier accounting without a GPU."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class GpfifoBudgetTests(unittest.TestCase):
    def test_copy_burst_between_draws(self):
        deko = ROOT / "native/src/gfx/deko"
        sync = (deko / "gpu_sync.cpp").read_text(encoding="utf-8")
        header = (deko / "dk_sync.h").read_text(encoding="utf-8")
        backend = (deko / "backend.cpp").read_text(encoding="utf-8")
        ww = Path(os.environ.get(
            "NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"
        ))
        host_bin = os.environ.get("COFFEEPORT_HOST_BIN")
        compiler = (Path(host_bin) / "clang++.exe" if host_bin else next(
            (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )) or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for queue tests")

        def part(source, start, end):
            begin = source.index(start)
            return source[begin:source.index(end, begin)] + "\n"

        # Use the actual render-thread operations. Only the open-frame branch
        # of begin_commands is needed. The device and its fences are simulated.
        code = (
            part(header, "enum class SyncWhy", "// ---- frame")
            + part(sync, "uint64_t sync_epoch()", "void sync_frame_start()")
            + part(sync, "void sync_flush_pending()", "// ---- draws")
            + part(sync, "void sync_transfer_begin(", "void sync_upload_begin(")
            + part(backend, "void submit_commands(const char* why)", "namespace {")
            + part(backend, "void begin_commands() {", "    const uint64_t frame =")
            + "}\n"
        )
        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "queue_methods.inc").write_text(code, encoding="utf-8")
            exe = temp / "queue-test.exe"
            subprocess.run(
                [
                    compiler, "-std=c++20", "-static", "-O1", "-DNEXO_GENERIC=1",
                    "-I", temp, ROOT / "native/tests/check_gpfifo_budget.cpp", "-o", exe,
                ],
                cwd=temp, check=True, timeout=60,
            )
            subprocess.run([exe], cwd=temp, check=True, timeout=10)
