"""Verify the final session lines even when _Exit bypasses stdio cleanup."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.spanish import ES

SRC = Path(__file__).resolve().parents[1] / "native/src"


def section(path, start, end=None):
    source = (SRC / path).read_text(encoding="utf-8")
    offset = source.index(start)
    return source[offset : source.index(end, offset) if end else None] + "\n"


def driver():
    return (
        f'#include "{SRC.as_posix()}/coffee_launch.h"\n#include "{SRC.as_posix()}/coffee_metrics.h"\n'
        + PREFIX
        + section(
            "platform/core_switch.cpp",
            "static std::mutex g_pending_mutex;",
            "static void log_writer_start",
        )
        + STUBS
        + section(
            "gfx/deko/coffee_boot.inc", "void buttons()", "constexpr const char* kStamp"
        )
        + "}\n"
        + section("gfx/deko/backend.cpp", "void run_main_loop()", "}  // namespace")
        + section(
            "hle/coreinit_misc.cpp",
            "#ifdef NEXO_GENERIC\n// Keep the final marker",
            "// ---------------------------------------------------------------- UC",
        )
        + section("hle/coreinit_misc.cpp", "HLE(coreinit, __PPCExit)")
        + "void returned() {\n"
        + section(
            "main.cpp", "        threads::run_main(mod,1,args);", "    }).detach();"
        )
        + "}\n"
        + MAIN
    )


PREFIX = r"""
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#define NEXO_GENERIC 1
namespace debugsrv { void log_tap(const char*, size_t) {} }
static std::atomic<bool> delayed{false}, draining{false};
static size_t test_write(const void* p,size_t size,size_t n,FILE* f) {
    if (delayed.exchange(false)) {
        draining = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
    }
    return std::fwrite(p,size,n,f);
}
#define fwrite test_write
"""

STUBS = r"""
#undef fwrite
#define LOG(text) g_log_pending.append(text "\n")
#define HLE(lib,fn) void handler_##fn(Cpu* c)
struct Cpu { uint32_t lr; int code; };
int arg(Cpu* c,int) { return c->code; }
void ret(Cpu* c,int value) { c->code=value; }
// A guest driver callback can clobber r3. The trace must retain the exit code.
namespace cafe_drivers { void finish(Cpu* c) { c->code=99; } }
int mod=0, args=0;
namespace threads { void run_main(int,int,int) {} }
bool active=false;
bool appletMainLoop() { return active; }
void poll_operation_mode() {}
namespace hostui { bool closing_requested(){return true;} }
namespace input { void update(){} void stop_rumble(){} }
namespace gx2::extra { void query_poll_ready(){} }
struct { uint64_t frame=420; } R;
namespace boot {
void finish_usage() {LOG("saved usage");}
int controller, HidNpadButton_B=1;
bool skip=false;
void padUpdate(int*){}
int padGetButtonsDown(int*){return HidNpadButton_B;}
"""

MAIN = r"""
int main(int argc,char** argv) {
    if (argc!=2) return 22;
    static char buf[8192];
    setvbuf(stderr,buf,_IOFBF,sizeof buf);
    std::string mode(argv[1]);
    Cpu guest{0x023AF010, 7};
    LOG("previous line");
    if (mode=="exit") handler_exit(&guest);
    if (mode=="immediate") handler__Exit(&guest);
    if (mode=="ppc") handler___PPCExit(&guest);
    if (mode=="return") returned();
    if (mode=="stop") run_main_loop();
    if (mode=="quit") { active=true; run_main_loop(); }
    if (mode=="boot") boot::buttons();
    if (mode=="skip") {
        active=true;
        boot::buttons();
        boot::buttons();
        if (!boot::skip) return 24;
        log_flush();
        std::_Exit(0);
    }
    if (mode=="drain") {
        delayed=true;
        std::thread(log_flush).detach();
        while (!draining) std::this_thread::yield();
        guest.code=0;
        handler__Exit(&guest);
    }
    return 23;
}
"""


class ExitTrace(unittest.TestCase):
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
            raise RuntimeError("Host C++ compiler required for exit tests")
        work = Path(cls.enterClassContext(tempfile.TemporaryDirectory()))
        cls.exe = work / "trace.exe"
        (work / "trace.cpp").write_text(driver(), encoding="utf-8")
        subprocess.run(
            [compiler, "-std=c++20", "-static", "-pthread", "trace.cpp", "-o", cls.exe],
            cwd=work,
            check=True,
            timeout=60,
        )

    def check_lines(self, mode, status, *lines):
        result = subprocess.run(
            [self.exe, mode], check=False, capture_output=True, timeout=5, text=True
        )
        self.assertEqual(result.returncode, status, result.stderr)
        self.assertEqual(result.stderr.splitlines(), ["previous line", *lines])

    def test_flush_before_exit(self):
        for mode, api in (
            ("exit", "exit"),
            ("immediate", "_Exit"),
            ("ppc", "__PPCExit"),
        ):
            with self.subTest(api=api):
                self.check_lines(
                    mode,
                    7,
                    f"[exit] reason=guest api={api} code=7 lr=023AF010",
                    f"[game] {api}(7)",
                )
        self.check_lines(
            "return",
            0,
            "[exit] reason=main-return host_code=0",
            ES["thread_end"],
        )
        self.check_lines(
            "drain",
            0,
            "[exit] reason=guest api=_Exit code=0 lr=023AF010",
            "[game] _Exit(0)",
        )

    def test_host_stop_and_boot_skip_are_distinct(self):
        for mode, reason in (("stop", "applet-stop"), ("quit", "host-quit")):
            self.check_lines(
                mode,
                0,
                "saved usage",
                f"[exit] reason={reason} phase=game host_code=0",
                "[boot] host loop ended at frame 420",
            )
        self.check_lines("boot", 0, "[exit] reason=applet-stop phase=boot host_code=0")
        self.check_lines("skip", 0, "[boot] preparation skip requested by input")
