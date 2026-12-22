"""Use synthetic crash reports and a temporary directory, never a game or card."""

import io
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core import session_report
from core.locales import spanish
from tests.test_coffee_game_dir import PRELUDE, SRC, WW


def parse(text):
    raw = ("[coffeeport] Example, CoffeePort 0.4.24, build Test\n" + text).encode()
    return session_report._parse(io.BytesIO(raw), "run.log", len(raw), lambda: False)


FAULT = (
    "[crash] CPU exception: data abort (bad memory access) "
    '(desc 0x1, esr 0x92000044) in thread "private label", frame 2645\n'
)
PC = "[crash] pc code+0x104, lr code+0xa00, sp 0xcafe, fault address 0xfedcba\n"
RENDER = "[crash] render thread: waiting\n"
GUEST = "[crash] guest thread 10000300: lr 030000bc, r1 10000200, r3 10001000, r4 00000000\n"


def compile_and_run(driver, directory):
    tool = next(
        (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
    )
    compiler = tool or shutil.which("clang++") or shutil.which("g++")
    path = Path(directory) / "crash.cpp"
    path.write_text(driver, encoding="utf-8")
    exe = path.with_suffix(".exe")
    subprocess.run(
        [compiler, "-std=c++20", "-static", "-I", SRC, path, "-o", exe],
        check=True,
        timeout=60,
        cwd=directory,
    )
    return subprocess.run(
        [exe],
        check=True,
        timeout=10,
        cwd=directory,
        text=True,
        capture_output=True,
    ).stdout


class CrashContext(unittest.TestCase):
    def test_cpu_fault_context(self):
        s = parse(FAULT + PC + RENDER + GUEST + "[crash] x0 deadbeef\n")
        self.assertEqual((s["status"], s["crash_frame"]), ("crash", 2645))
        self.assertEqual(
            s["crash_context"],
            {
                "kind": "data",
                "pc": "code+0x104",
                "lr": "code+0xa00",
                "guest_lr": "030000BC",
            },
        )
        for lang, reason in (
            ("en", "Invalid memory access"),
            ("es", spanish("reports", "session_report.cpu_data_abort")),
        ):
            fields = dict(session_report.graphics_fields(s, lang))
            self.assertIn(reason, fields.values())
            self.assertEqual(fields["ARM64 PC"], "code+0x104")
            self.assertEqual(fields["PowerPC LR"], "030000BC")
        for private in (
            "private label",
            "cafe",
            "fedcba",
            "10000300",
            "10001000",
            "deadbeef",
            "92000044",
        ):
            self.assertNotIn(private, json.dumps(s))

    def test_truncated_or_untrusted_blocks(self):
        for block in (
            "",
            PC.replace("code+0x104", "code+0x123456788"),
            "[other] stop\n" + RENDER + GUEST,
            GUEST,
            PC.replace("code+0x104", "0x1104").replace("code+0xa00", "0x1a00"),
        ):
            self.assertEqual(parse(FAULT + block)["crash_context"], {"kind": "data"})
        for block in (
            PC + RENDER + GUEST.replace("030000bc", "10000000"),
            PC + RENDER + GUEST.replace("030000bc", "030000bd"),
            PC + "[other] stop\n" + GUEST,
        ):
            self.assertNotIn("guest_lr", parse(FAULT + block)["crash_context"])
        self.assertNotIn("crash_context", parse(PC + RENDER + GUEST))
        abort = '[crash] abort() called in thread "GX2 render", frame 77\n'
        s = parse(FAULT + PC + abort)
        self.assertEqual(s["crash_context"], {"kind": "abort"})
        self.assertEqual(s["gpu"]["renderer_abort_frame"], 77)
        self.assertFalse(
            any("CPU" in key for key, _ in session_report.graphics_fields(s, "en"))
        )

    def test_cpu_exception_classes(self):
        for ec, kind in (
            (0x20, "instruction"),
            (0x21, "instruction"),
            (0x25, "data"),
            (0x22, "alignment"),
            (0x26, "alignment"),
            (0, "undefined"),
            (0x3C, "breakpoint"),
            (0x3F, "other"),
        ):
            s = parse(FAULT.replace("92000044", f"{ec << 26:08x}"))
            self.assertEqual(s["crash_context"], {"kind": kind})

    def test_session_log_collision(self):
        source = (SRC / "platform/main_switch.cpp").read_text(encoding="utf-8")
        first = source.index("static void start_session_logs(")
        logs = source[first : source.index("\n#ifdef NEXO_GENERIC", first)]
        driver = (
            PRELUDE
            + logs
            + r"""
int main() {
    struct stat st{};
    assert(!stat("coffeeport.log", &st));
    struct tm stamp{};
    localtime_r(&st.st_mtime, &stamp);
    for (int i = 0; i < 16; ++i) {
        char path[128]{};
        start_session_logs(stamp, path, sizeof path);
        assert(*path && !fs::exists(path));
        FILE* file = fopen(path, "w");
        assert(file);
        fprintf(file, "session %d", i);
        fclose(file);
        if (i == 1) fs::copy("logs", "first", fs::copy_options::recursive);
    }
}
"""
        )
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            folder = root / "logs"
            folder.mkdir()
            for i in range(10):
                (folder / f"coffeeport_2020-01-01_00-00-{i:02}.log").write_text("past")
            (root / "coffeeport.log").write_text("fallback")
            extra = folder / "coffeeport_personal.log"
            extra.write_text("unrelated")
            compile_and_run(driver, work)
            self.assertEqual(extra.read_text(), "unrelated")
            first = [p.read_text() for p in (root / "first").iterdir()]
            for name in ("fallback", "session 0", "session 1"):
                self.assertIn(name, first)
            content = [p.read_text() for p in sorted(folder.iterdir()) if p != extra]
            self.assertEqual(content, [f"session {i}" for i in range(6, 16)])

    def test_corrupt_frame_pointer(self):
        source = (SRC / "platform/main_switch.cpp").read_text(encoding="utf-8")
        first = source.index("static void crash_report(")
        handler = source[first : source.index("// abort() from", first)]
        driver = (
            r"""
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
using u32 = uint32_t;
struct Register { uint64_t x; };
struct ThreadExceptionDump {
    Register pc, lr, fp, sp, far, cpu_gprs[29];
    u32 esr, error_desc;
};
struct MemoryInfo { uint64_t addr, size; int perm; };
struct Cpu { u32 lr, r[32]; };
namespace threads { Cpu* current(){return nullptr;} u32 current_thread(){return 0;} }
namespace render { int frame_count(){return 10;} }
namespace host { std::string thread_label="test"; uint64_t executable_base(){return 0x10000;} }
namespace gx2 { std::atomic<const char*> g_render_stage{}; }
namespace switch_toolchain { const char* info(){return "test";} }
static char* fake_heap_end;
#define sbrk(n) nullptr
#define R_SUCCEEDED(result) ((result)==0)
constexpr int Perm_R = 1;
static uint64_t stack[4] = {UINT64_MAX-7, 0x10100};
static bool reported;
static int svcQueryMemory(MemoryInfo* mi, u32*, uint64_t address) {
    if (address == 0x10000) *mi = {address, 0x1000, Perm_R};
    else {
        assert(reported && address == reinterpret_cast<uint64_t>(stack));
        *mi = {address, sizeof stack, Perm_R};
    }
    return 0;
}
void log_crash_write(const char* buf, size_t n) {
    assert(!reported);
    reported = true;
    fwrite(buf, 1, n, stdout);
}
#define write(fd, ptr, n) fwrite(ptr, 1, n, stdout)
"""
            + handler
            + r"""
int main(){
    ThreadExceptionDump dump{};
    dump.esr = 0x92000044;
    dump.pc.x = 0x10104;
    dump.fp.x = dump.sp.x = reinterpret_cast<uint64_t>(stack);
    __libnx_exception_handler(&dump);
    __libnx_exception_handler(&dump);
}
"""
        )
        with tempfile.TemporaryDirectory() as work:
            log = compile_and_run(driver, work)
        self.assertEqual(log.count("[crash] CPU exception:"), 1)
        self.assertIn("[crash] frames: code+0x100\n", log)
        self.assertEqual(
            parse(log)["crash_context"], {"kind": "data", "pc": "code+0x104"}
        )
