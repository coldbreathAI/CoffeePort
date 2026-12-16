"""Exercise the production scheduler reports with sparse Cafe memory."""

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
    prefix = section(host, "#include <algorithm>", '#include "state.inc"')
    return (
        prefix.replace("HostThread* thread;", "HostThread* thread; uint32_t lr;")
        + HARNESS
        + section(source, "namespace osthread {", "namespace threads {")
        + section(source, "struct CoreSched {", "static threads::SchedulerTick g_tick")
        + section(source, "void report_sched() {", "void block_begin() {")
        + CHECKS
    )


HARNESS = r"""
#include <cstdarg>
static std::string report;
static void capture(const char* fmt, ...) {
    char text[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    report += text;
    report += '\n';
}
#undef LOG
#define LOG capture
namespace mem {
// ptr() in the harness rejects reads outside the mapped test window.
std::string read_cstr(uint32_t a) {
    std::string result;
    if (a) while (auto b = ld8(a++)) result.push_back(char(b));
    return result;
}
}
"""

CHECKS = r"""
static void dump_locked(std::mutex& mutex) {
    std::atomic<bool> ready{}, done{};
    std::thread holder([&] {
        std::lock_guard lock(mutex);
        ready = true;
        while (!done) std::this_thread::yield();
    });
    while (!ready) std::this_thread::yield();
    report.clear();
    dump_state();
    done = true;
    holder.join();
}

int main() {
    constexpr uint32_t base = mem::kMem2Start, name = base + 0x700, stack = base + 0x1000;
    HostThread t;
    t.guest = base;
    t.initialized = t.started = true;
    g_threads[base] = &t;
    t.cpu.r[1] = stack;
    t.cpu.lr = 0x02C6F30C;
    t.stack_bottom = stack;
    t.stack_top = stack + 0x100;
    t.stack_bounds_valid = true;
    st32(base + osthread::kName, name);
    std::memcpy(mem::ptr(name), "worker", 7);
    st32(stack, stack + 16);
    st32(stack + 20, 0x02001234);
    st32(stack + 16, 0x51000000); // hole above MEM2
    dump_state();
    assert(report.find("worker") != std::string::npos);
    assert(report.find("stack 02001234") != std::string::npos);

    // A mapped address can still belong to a different allocation.
    st32(stack + 16, t.stack_top);
    st32(t.stack_top + 4, 0xDEADC0DE);
    report.clear();
    dump_state();
    assert(report.find("DEADC0DE") == std::string::npos);
    t.stack_bounds_valid = false;
    st32(stack + 16, mem::kMem2End - 4); // no room for caller's LR
    dump_state();
    t.cpu.r[1] = 0x5FFFFFFC;
    dump_state();

    std::memset(mem::ptr(name), 'X', 700);
    report.clear();
    dump_state();
    assert(report.find(std::string(65, 'X')) == std::string::npos);
    assert(report.find("lr 02C6F30C") != std::string::npos);
    st32(base + osthread::kName, mem::kMem2End - 3);
    std::memcpy(mem::ptr(mem::kMem2End - 3), "end", 3);
    dump_state();
    st32(base + osthread::kName, 0xFFFF'FFF0);
    g_sched[1].owner = &t;
    g_sched[2].ready.push_back(&t);
    dump_state();
    dump_locked(g_sched[1].m);
    assert(report.find("core 1:") != std::string::npos);
    assert(report.find("core locked") != std::string::npos);
    dump_locked(g_threads_mutex);
    assert(report.find("thread list locked") != std::string::npos);
    assert(report.find("lr 02C6F30C") == std::string::npos);

    // A scheduler sample can arrive after the game freed the OSThread.
    t.exited = true;
    t.guest = 0x51000000;
    t.held_ns = 1000000000;
    report_sched();
}
"""


class WatchdogBounds(unittest.TestCase):
    def test_sparse_memory_and_busy_queues(self):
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
            raise RuntimeError("Host C++ compiler required for watchdog tests")
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "watchdog.cpp").write_text(driver(), encoding="utf-8")
            exe = work / "watchdog.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O2",
                    "-static",
                    "-pthread",
                    "-I",
                    SRC,
                    "watchdog.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
