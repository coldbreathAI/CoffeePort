"""Exercise the Deko timestamp queue and GX2 counter publication together."""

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


class QueryVisibilityTests(unittest.TestCase):
    def test_guest_observation(self):
        source = ROOT / "native/src"
        backend = (source / "gfx/deko/backend.cpp").read_text(encoding="utf-8")
        host_loop = backend.split("void run_main_loop()", 1)[1].split(
            "input::stop_rumble()", 1
        )[0]
        self.assertIn("gx2::extra::query_poll_ready();", host_loop)
        self.assertNotIn("dkQueueWaitIdle(", host_loop)
        services = (source / "gx2/generic_graphics.inc").read_text(encoding="utf-8")
        self.assertIn("extra::query_prepare(p);", services)
        self.assertIn("extra::read_samples(mem::ptr(p), delta, false)", services)
        self.assertIn("extra::read_samples(mem::ptr(p), delta, true)", services)
        self.assertIn("st64(dest, delta)", services)

    def test_timestamps_publish_visibility(self):
        source = ROOT / "native/src"
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for the query test")
        backend = (source / "gfx/deko/backend.cpp").read_text(encoding="utf-8")
        # The real GX2 timestamp functions, with a CPU substitute for the SDK.
        markers = backend.index("namespace gx2::display {")
        begin = backend.rindex("#ifdef NEXO_GENERIC", 0, markers)
        end = backend.index("#endif", markers) + len("#endif")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "query-test.exe"
            (Path(work) / "timestamp.inc").write_text(
                backend[begin:end] + "\n", encoding="utf-8"
            )
            command = [
                compiler,
                "-std=c++17",
                "-O2",
                "-static",
                "-I",
                source,
                "-I",
                work,
                ROOT / "native/tests/check_query_visibility.cpp",
                "-o",
                exe,
            ]
            subprocess.run(command, cwd=work, check=True, timeout=60)
            subprocess.run([exe], cwd=work, check=True, timeout=10)
        done = backend[backend.index('gfxdk::submit_commands("GX2DrawDone");') :]
        self.assertIn("gx2::extra::query_collect(true)", done.split("#endif", 1)[0])
