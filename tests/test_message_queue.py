"""Verify Cafe message queues against guest memory and concurrent users."""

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
    return data[a:data.index(end, a)] + "\n"


def driver():
    thread = (SRC / "threads.cpp").read_text(encoding="utf-8")
    worker = (SRC / "hle/coreinit_threads.inc").read_text(encoding="utf-8")
    host = (ROOT / "native/tests/check_thread_services.cpp").read_text(encoding="utf-8")
    return (
        "#include <array>\n"
        + host[:host.index('#include "state.inc"')].replace(
            "struct Cpu {", "struct Cpu { bool main_thread = false;"
        )
        + section(thread, "template <typename T>\nstruct ObjTable", "// OSMutex: recursive")
        + section(thread, "struct SendStats {", "// Main-thread sampler:")
        + SCHEDULER
        + section(thread, "// OSMessageQueue. Receivers", "struct HSleep {")
        + section(worker, "HLE(coreinit, OSGetSystemMessageQueue)", "HLE(coreinit, OSCancelAlarms)")
        + (ROOT / "native/tests/check_message_queue.cpp").read_text(encoding="utf-8")
    )


SCHEDULER = r"""
namespace threads { static int core; int current_core() { return core; } }
namespace mem {
uint32_t runtime_alloc(uint32_t size, uint32_t alignment) {
    if (size == 0x1040 && alignment == 16) return kMem2Start + 0x9000 + threads::core * 0x1040;
    assert(size == 0x140 && alignment == 16);
    return kMem2Start + 0x8000;
}
}
namespace mainprof {
static int g_sends, g_send_full, g_send_full_ns;
static bool on(Cpu*) { return false; }
static void bump(int&, uint64_t = 1) {}
}
enum { W_MSG_SEND, W_MSG_RECV };
static bool g_trace_msg = false, g_sched_on = false;
template<class P>
static bool park_wait(std::unique_lock<std::mutex>& lk, std::condition_variable& cv,
                      P pred, int, uint32_t) {
    bool ok = cv.wait_for(lk, 5s, pred);
    assert(ok);
    return ok;
}
"""


class MessageQueue(unittest.TestCase):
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
            raise RuntimeError("Host C++ compiler required for Cafe queue tests")
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        work = Path(tmp.name)
        (work / "queue.cpp").write_text(driver(), encoding="utf-8")
        cls.exe = work / "queue.exe"
        subprocess.run(
            [compiler, "-std=c++20", "-O2", "-static", "-pthread", "-I", SRC,
             "queue.cpp", "-o", cls.exe],
            cwd=work, check=True, timeout=60,
        )

    def run_case(self, case):
        subprocess.run(
            [self.exe, case], check=True, timeout=15,
            env={**os.environ, "WWHD_DEFER_WAKES": "1"},
        )

    def test_guest_header_slots_priority_and_peek(self):
        self.run_case("layout")

    def test_system_and_user_queues_are_independent(self):
        self.run_case("system")

    def test_invalid_ranges_and_header_reuse(self):
        self.run_case("invalid")

    def test_waiters_and_reinitialization(self):
        self.run_case("blocking")

    def test_deferred_receiver(self):
        self.run_case("deferred")

    def test_concurrent_producers_consumers(self):
        self.run_case("concurrent")
