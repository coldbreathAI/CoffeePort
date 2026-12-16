"""Verify Cafe event timeout units against both clocks without timing a sleep."""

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


def driver():
    source = (SRC / "threads.cpp").read_text(encoding="utf-8")
    host = (ROOT / "native/tests/check_thread_services.cpp").read_text(encoding="utf-8")
    return (
        section(host, "#include <algorithm>", '#include "state.inc"')
        + section(source, "namespace osthread {", "namespace threads {")
        + section(
            source, "template <typename T>\nstruct ObjTable", "// OSMutex: recursive"
        )
        + CLOCKS
        + section(source, "static std::chrono::nanoseconds ticks_to_ns(", "// --------")
        + section(source, "struct HEvent {", "// OSMessageQueue: messages")
        + CHECKS
    )


CLOCKS = r"""
using Clock = std::chrono::steady_clock;
namespace timebase {
constexpr uint64_t kTicksPerSec = 62156250;
uint64_t current = 123456;
uint64_t simulation_now() { return current; }
}
static Clock::time_point deadline_seen;
static uint64_t ticks_seen;
static unsigned parked;

// Keep the event API and waiter bookkeeping. Capture the scheduler's
// arguments, then simulate an immediate timeout.
template<class P>
bool park_wait(std::unique_lock<std::mutex>&, std::condition_variable&, P pred,
               uint8_t kind, uint32_t, const Clock::time_point* deadline,
               const uint64_t* simulation_deadline) {
    assert(!pred() && kind == W_EVENT && deadline && simulation_deadline);
    ++parked;
    deadline_seen = *deadline;
    ticks_seen = *simulation_deadline;
    return false;
}
"""

CHECKS = r"""
constexpr uint32_t event = mem::kMem2Start;
static uint32_t wait_for_ns(uint64_t ns) {
    // r4 is alignment padding, the signed 64-bit duration starts at r5.
    return call(OSWaitEventWithTimeout,
                {event, 0xDEADBEEF, uint32_t(ns >> 32), uint32_t(ns)}).r[3];
}
static void check(uint64_t ns, uint64_t ticks) {
    const unsigned before = parked;
    const auto start = Clock::now();
    assert(wait_for_ns(ns) == 0);
    const auto end = Clock::now();
    assert(parked == before + 1 && ticks_seen == timebase::current + ticks);
    const auto delay = std::chrono::nanoseconds(ns);
    assert(start + delay <= deadline_seen && deadline_seen <= end + delay);
    assert(g_events.get(event)->hostWaiters.empty());
}
int main() {
    call(OSInitEvent, {event, 1, 1});
    assert(wait_for_ns(0) == 1 && !parked); // consume an automatic event even on a poll
    check(0, 0);
    check(1000000, 62156);
    check(10000000, 621562);
    check(5000000000ULL, 310781250); // high word of r5:r6 is nonzero
    timebase::current = UINT64_MAX - 100;
    assert(wait_for_ns(INT64_MAX) == 0);
    assert(deadline_seen == Clock::time_point::max() && ticks_seen == UINT64_MAX);
}
"""


class EventTimeout(unittest.TestCase):
    def test_event_deadlines(self):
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
            raise RuntimeError("Host C++ compiler required for Cafe event tests")
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "event.cpp").write_text(driver(), encoding="utf-8")
            exe = work / "event.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O2",
                    "-static",
                    "-pthread",
                    "-I",
                    SRC,
                    "event.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
