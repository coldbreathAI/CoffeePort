"""Exercise Cafe register images, clock, sync and memory without title data."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core import jump_context
from tests.test_thread_services import ROOT, SRC, section


def fixtures(out):
    def read(name):
        return (SRC / name).read_text(encoding="utf-8")

    ppc = read("../include/ppc.h")
    anchor = "typedef struct Cpu {"
    assert anchor in ppc
    (out / "ppc.h").write_text(
        ppc.replace(anchor, "#undef PPC_MEM_BASE\n"
                           "alignas(16) static uint8_t test_base[0xc00000];\n"
                           "#define PPC_MEM_BASE test_base\n" + anchor),
        encoding="utf-8",
    )
    mem = read("hle/coreinit_mem.cpp")
    thread = read("threads.cpp")
    worker = read("hle/coreinit_threads.inc")
    misc = read("hle/coreinit_misc.cpp")
    lc = read("hle/coreinit_lc.inc")
    (out / "services.inc").write_text(
        section(read("runtime.h"), "namespace mem {", "void init();")
        + "inline uint8_t* ptr(uint32_t p) { return PPC_MEM_BASE + p; }\n"
        + "struct AllocRec { uint32_t addr, size; uint64_t tag; };\n"
        + "namespace host { uintptr_t executable_base() { return 0; } }\n"
        + "static std::atomic<uint32_t> g_runtime_top{0x90000};\n"
        + section(read("core.cpp"), "static std::mutex g_alloc_log_m", "static std::atomic<uint32_t> g_host_top")
        + "uint32_t runtime_alloc(uint32_t, uint32_t = 16);\n"
        + "uint32_t runtime_top() { return g_runtime_top.load(); } }\n"
        + section(read("runtime.h"), "inline uint32_t arg(", "// ---- logging")
        + '#include "rpx_preinit.h"\n#include "coreinit_generic_range.inc"\n'
        + lc
        + section(thread, "HLE(coreinit, OSGetTime)", "HLE(coreinit, OSGetSystemTime)")
        + section(mem, "namespace {\n\n// Negative alignments", "#ifdef WWHD_WRITE_WATCH")
        + section(thread, "HLE(coreinit, OSDisableInterrupts)", "HLE(coreinit, OSMemoryBarrier)")
        + section(thread, "struct HMutex {", "#ifdef NEXO_GENERIC\nnamespace cafe_deallocation {")
        + section(thread, "static ObjTable<HMutex> g_mutexes", "HLE(coreinit, OSLockMutex)")
        + section(thread, "HLE(coreinit, OSInitEvent)", "static void signal_event(")
        + section(thread, "HLE(coreinit, OSInitThreadQueue)", "HLE(coreinit, OSSleepThread)")
        + section(thread, "struct Alarm {", "static std::mutex g_alarm_mutex")
        + section(thread, "namespace cafe_alarms {", "#endif")
        + section(thread, "static void arm_alarm_locked(", "// ---------------------------------------------------------------- time API")
        + '#include "coreinit_alarms.inc"\n'
        + section(worker, "namespace cafe_sync {", "static void take_semaphore(") + "}\n"
        + section(worker, "HLE(coreinit, OSInitSemaphore)", "HLE(coreinit, OSGetSemaphoreCount)")
        + section(worker, "HLE(coreinit, OSInitCond)", "HLE(coreinit, OSGetThreadAffinity)")
        + section(worker, "HLE(coreinit, OSTestThreadCancel)", "HLE(coreinit, OSCancelThread)")
        + worker[worker.index("namespace cafe_calendar {"):]
        + '#include "coreinit_coroutine.inc"\n#include "coreinit_services.inc"\n',
        encoding="utf-8",
    )
    (out / "extensions.inc").write_text(
        section(thread, "namespace cafe_scheduler {", "#endif")
        + '#include "coreinit_context.inc"\n#include "coreinit_control.inc"\n#include "coreinit_transfer.inc"\n'
        + '#include "coreinit_interrupts.inc"\n'
        + section(misc, "struct GuestArgs {", "static void report(")
        + '#include "coreinit_reports.inc"\n'
        + section(misc, "HLE(coreinit, bspGetHardwareVersion)", "#ifndef NEXO_GENERIC")
        + section(misc, "static std::mutex g_dyn_mutex", "// Called only under g_dyn_mutex")
        + section(misc, "static void normalize_module", "static void record_lookup")
        + "#endif\n"
        + section(misc, "HLE(coreinit, OSDynLoad_Acquire)", "HLE(coreinit, OSDynLoad_FindExport)")
        + '#include "coreinit_loader.inc"\n',
        encoding="utf-8",
    )


class CafeServices(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        reference = Path(os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"))
        compiler = (
            next((reference.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
            or shutil.which("clang++") or shutil.which("g++")
        )
        if not compiler:
            raise RuntimeError("Host C++ compiler required for Cafe services tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        out = Path(work.name)
        fixtures(out)
        cls.exe = out / "check.exe"
        generated = out / "translated"
        generated.mkdir()
        unit = generated / "code_001.c"
        shutil.copyfile(ROOT / "native/tests/check_coreinit_resume.c", unit)
        if jump_context.adapt(
            generated, None, os_context=True, monitor=True, indirect=jump_context.OS_LOADS | jump_context.OS_SAVES,
            wrappers={0x0200A000: "OSSaveCoroutine"},
        ) != [unit.name]:
            raise RuntimeError("The continuation fixture was not translated")
        obj = generated / "code_001.o"
        subprocess.run(
            [compiler, "-x", "c", "-std=gnu11", "-O2", "-fexceptions",
             "-I", ROOT / "vendor/include", "-c", unit, "-o", obj],
            check=True, timeout=60, cwd=out,
        )
        subprocess.run(
            [compiler, "-std=c++20", "-O2", "-static", "-pthread", "-I", out,
             "-I", SRC, "-I", SRC / "hle", ROOT / "native/tests/check_coreinit_services.cpp",
             SRC / "hle/os_time.cpp", obj, "-o", cls.exe],
            check=True, timeout=60, cwd=out,
        )

    def run_case(self, name):
        subprocess.run([self.exe, name], check=True, timeout=15)

    def test_stackful_coroutines(self):
        self.run_case("coroutine")

    def test_fibers_and_core(self):
        self.run_case("fiber")

    def test_clocks_and_sync(self):
        self.run_case("sync")

    def test_calendar_posix_seconds_and_ticks(self):
        self.run_case("calendar")

    def test_isolated_clock_clipboard_stack_and_cache(self):
        self.run_case("isolated")

    def test_guest_handle_tables(self):
        self.run_case("handles")

    def test_guest_tls_lifetime(self):
        self.run_case("tls")

    def test_guest_register_images(self):
        self.run_case("registers")

    def test_live_context_and_coroutine_continuations(self):
        self.run_case("resume")

    def test_indirect_context_calls_and_tail_wrapper(self):
        self.run_case("indirect")

    def test_guest_user_performance_counters(self):
        self.run_case("monitor")

    def test_guest_counter_basic_blocks(self):
        self.run_case("monitor_blocks")

    def test_guest_powerpc_accessors(self):
        self.run_case("ppc")

    def test_guest_alarm_queue(self):
        self.run_case("queue")

    def test_virtual_interrupt_controllers(self):
        self.run_case("interrupts")

    def test_spin_locks(self):
        self.run_case("spin")

    def test_memory_ranges(self):
        self.run_case("memory")

    def test_guest_dma_and_fixed_memory_map(self):
        self.run_case("address")

    def test_move_guest_pages_and_preserve_data(self):
        self.run_case("vm")

    def test_virtual_pool_exhaustion_and_stale_reservation(self):
        self.run_case("vm_pressure")

    def test_stack_usage_and_preemption(self):
        self.run_case("control")

    def test_guest_scheduler_lock_ownership(self):
        self.run_case("scheduler")

    def test_guest_exception_callback_slots(self):
        self.run_case("exceptions")

    def test_reports_and_panic_handler(self):
        self.run_case("reporting")

    def test_guest_lists(self):
        self.run_case("list")

    def test_unit_heaps_and_allocators(self):
        self.run_case("unit")

    def test_expanded_heaps_and_frame_marks(self):
        self.run_case("heaps")

    def test_ipc_fifo(self):
        self.run_case("ipc")

    def test_current_context_and_fast_wait(self):
        self.run_case("context")

    def test_transfer_data_and_frames(self):
        self.run_case("transfer")

    def test_runtime_modules(self):
        self.run_case("modules")
