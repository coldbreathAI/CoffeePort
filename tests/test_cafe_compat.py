"""Cafe lifecycle and storage regression tests, independent of title data."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_thread_services import ROOT, SRC, section


def extract(work):
    def source(name):
        return (SRC / name).read_text(encoding="utf-8")

    host = source("../tests/check_thread_services.cpp")
    thread = source("threads.cpp")
    worker = source("hle/coreinit_threads.inc")
    terminator = source("hle/coreinit_deallocator.inc")
    fs = source("hle/fs.cpp")
    misc = source("hle/coreinit_misc.cpp")
    mem = source("hle/coreinit_mem.cpp")
    gx2 = source("gx2/gx2_core.cpp")
    lc = source("hle/coreinit_lc.inc")
    (work / "state.inc").write_text(
        section(host, "#include <algorithm>", '#include "state.inc"')
        + section(thread, "namespace osthread {", "namespace threads {")
        + section(
            thread,
            "static HostThread* host_thread(",
            "// -------------------------------------------",
        )
        + section(host, '#include "rpx_preinit.h"', "static bool fail_start;").replace(
            "runtime_alloc(uint32_t, uint32_t) { std::abort(); }",
            "runtime_alloc(uint32_t n, uint32_t) { static uint32_t p = kMem2Start + 0x1000; "
            "p += n; assert(p <= kMem2End); return p - n; }",
        ),
        encoding="utf-8",
    )
    (work / "thread.inc").write_text(
        section(thread, "static void init_cpu(", "static void thread_dump_loop")
        + section(
            worker, "HLE(coreinit, OSRunThread)", "HLE(coreinit, OSSuspendThread)"
        )
        + section(thread, "HLE(coreinit, OSExitThread)", "HLE(coreinit, OSGetCurrentThread)")
        + section(worker, "HLE(coreinit, OSDetachThread)", "HLE(coreinit, OSSetThreadPriority)")
        + section(worker, "HLE(coreinit, OSGetDefaultThread)", "HLE(coreinit, OSGetSystemMessageQueue)")
        + section(terminator, "namespace cafe_deallocation {", "static void worker()")
        + "static void start() {} }\n"
        + terminator[terminator.index("HLE(coreinit, OSSetThreadDeallocator)"):]
        + section(host, "static void* execute(", '#include "execute.inc"')
        + section(
            thread,
            "uint32_t rv = 0;\n    // A thread resumed",
            "#ifdef _WIN32\nstatic DWORD WINAPI",
        ),
        encoding="utf-8",
    )
    (work / "files.inc").write_text(
        section(fs, "enum FSStatus", "struct OpenDir")
        + section(fs, "static constexpr int64_t kFsUnixEpoch", "#endif")
        + section(fs, "void fill_stat(", "int32_t open_file("),
        encoding="utf-8",
    )
    (work / "apis.inc").write_text(
        section(fs, "namespace fs_errors {", "}  // namespace fs_errors")
        + "}\n"
        + section(fs, "HLE(coreinit, FSIsEof)", "#endif")
        + source("hle/guest_menu.h") + "\n"
        + section(misc, "HLE(coreinit, OSEnableHomeButtonMenu)", "#else")
        + section(lc, "namespace cafe_lc {", "static void copy(")
        + "}\n"
        + section(mem, "HLE(coreinit, LCGetMaxSize)", "// Cafe aligns")
        + section(
            source("gx2/generic_draw_api.inc"),
            "namespace gx2::events {",
            "HLE(gx2, GX2GetMainCoreId)",
        )
        + section(gx2, "HLE(gx2, GX2WaitForFlip)", "HLE(gx2, GX2GetSwapInterval)"),
        encoding="utf-8",
    )


class CafeCompat(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ww = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        compiler = (
            next(
                (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"),
                None,
            )
            or shutil.which("clang++")
            or shutil.which("g++")
        )
        if not compiler:
            raise RuntimeError(
                "Host C++ compiler required for Cafe compatibility tests"
            )
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        extract(work)
        cls.exe = work / "compat.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O2",
                "-static",
                "-pthread",
                "-I",
                SRC,
                "-I",
                work,
                ROOT / "native/tests/check_cafe_compat.cpp",
                SRC / "hle/os_time.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=90,
        )

    def run_case(self, mode):
        subprocess.run([self.exe, mode], cwd=self.exe.parent, check=True, timeout=15)

    def test_file_services(self):
        self.run_case("files")

    def test_thread_cleanup(self):
        self.run_case("threads")

    def test_thread_deallocation_after_join_and_detach(self):
        self.run_case("deallocate")

    def test_flip_wait(self):
        self.run_case("flip")

    def test_system_state(self):
        self.run_case("system")
