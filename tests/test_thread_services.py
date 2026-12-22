"""Exercise the Cafe worker, event, atomic and FS APIs against synthetic memory."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "native/src"


def section(data, start, end):
    a = data.index(start)
    return data[a : data.index(end, a)] + "\n"


class ThreadServices(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ww = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host = next(
            (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for Cafe services tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        d = Path(work.name)
        thread = (SRC / "threads.cpp").read_text(encoding="utf-8")
        worker = (SRC / "hle/coreinit_threads.inc").read_text(encoding="utf-8")
        atomic = (SRC / "hle/coreinit_mem.cpp").read_text(encoding="utf-8")
        fs = (SRC / "hle/fs.cpp").read_text(encoding="utf-8")
        saves = (SRC / "hle/fs_save.inc").read_text(encoding="utf-8")
        (d / "io.inc").write_text(
            section(saves, "int32_t fs_error(", "std::string fold_save_name(")
            + section(fs, "int32_t read_file(", "int32_t flush_saves()")
            + section(fs, "HLE(coreinit, FSReadFile)", "HLE(coreinit, FSSetPosFile)"),
            encoding="utf-8",
        )
        (d / "state.inc").write_text(
            section(thread, "namespace osthread {", "namespace threads {")
            + section(thread, "static void wait_for_resume(", "// OSSuspendThread sets")
            + section(
                thread,
                "static HostThread* host_thread(",
                "// ---------------------------------------------------------------- save-state freeze",
            )
            + section(
                thread,
                "template <typename T>\nstruct ObjTable",
                "// OSMutex: recursive",
            ),
            encoding="utf-8",
        )
        (d / "execute.inc").write_text(
            section(
                thread,
                "uint32_t rv = 0;\n    // A thread resumed",
                "#ifdef _WIN32\nstatic DWORD WINAPI",
            ),
            encoding="utf-8",
        )
        (d / "services.inc").write_text(
            section(thread, "static void init_cpu(", "static void thread_dump_loop")
            + section(
                thread,
                "HLE(coreinit, OSCreateThread)",
                "HLE(coreinit, OSGetCurrentThread)",
            )
            + section(
                thread,
                "HLE(coreinit, OSSetThreadName)",
                "HLE(coreinit, OSBlockThreadsOnExit)",
            )
            + section(
                worker,
                "HLE(coreinit, OSGetThreadAffinity)",
                "HLE(coreinit, OSTestThreadCancel)",
            )
            + section(
                thread, "struct HEvent {", "HLE(coreinit, OSWaitEventWithTimeout)"
            )
            + section(
                atomic,
                "static std::mutex cafe_atomic64",
                "HLE(coreinit, OSCompareAndSwapAtomicEx64)",
            )
            + section(fs, "enum FSStatus", "struct OpenFile")
            + section(fs, "namespace fs_errors {", "}  // namespace fs_errors")
            + "}\n"
            + section(fs, "static void fs_result(", "HLE(coreinit, FSInit)")
            + section(fs, "HLE(coreinit, FSInitCmdBlock)", "HLE(coreinit, FSGetCwd)"),
            encoding="utf-8",
        )
        (d / "mutex.inc").write_text(
            section(thread, "static ObjTable<HMutex> g_mutexes", "// GHS C library locks"),
            encoding="utf-8",
        )
        cls.exe = d / "services.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O1",
                "-static",
                "-pthread",
                "-I",
                d,
                "-I",
                SRC,
                ROOT / "native/tests/check_thread_services.cpp",
                "-o",
                cls.exe,
            ],
            check=True,
            cwd=d,
            timeout=60,
        )

    def test_worker_reuse(self):
        subprocess.run([self.exe, "worker"], check=True, timeout=20)

    def test_worker_exit_unlocks_recursive_mutexes(self):
        subprocess.run([self.exe, "unlock"], check=True, timeout=20)

    def test_atomic64(self):
        subprocess.run([self.exe, "atomic"], check=True, timeout=20)

    def test_broadcast(self):
        subprocess.run([self.exe, "broadcast"], check=True, timeout=20)

    def test_fs_viewer(self):
        subprocess.run([self.exe, "fs"], check=True, timeout=20)
