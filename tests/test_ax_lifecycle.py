"""Exercise the actual AX mixer and callbacks with synthetic memory and audio."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "native/src"


def driver():
    source = (SRC / "hle/ax.cpp").read_text(encoding="utf-8")
    return (
        PREFIX
        + source[source.index("namespace {") : source.index("// ---- save states")]
        + source[
            source.index("HLE(snd_core, AXInit)") : source.index(
                "HLE(snd_core, AXGetDeviceMode)"
            )
        ]
        + '#include "hle/ax_voice.inc"\n'
        + TESTS
    )


PREFIX = r"""
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include "audio_channels.h"
#include "audio_output_mode.h"
#define HLE(lib, fn) static void fn(Cpu* c)
#define NEXO_GENERIC 1
#define LOG(...)
using namespace std::chrono_literals;
struct Cpu { uint32_t r[32]{}; };
static uint32_t arg(Cpu* c, unsigned i) { return c->r[3+i]; }
static void ret(Cpu* c, uint32_t v) { c->r[3] = v; }
static uint32_t call(void (*api)(Cpu*), std::initializer_list<uint32_t> args = {}) {
    Cpu cpu{};
    std::copy(args.begin(), args.end(), cpu.r+3);
    api(&cpu);
    return cpu.r[3];
}
static uint32_t guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t> = {});
static void ax_stat(unsigned) {}
static void sound_trace_env() {}
template<class P> static void until(P ready) {
    const auto end = std::chrono::steady_clock::now() + 3s;
    while (!ready()) {
        assert(std::chrono::steady_clock::now() < end);
        std::this_thread::yield();
    }
}
namespace mem {
static uint8_t bytes[1<<20]{};
static uint32_t next = 256;
static uint8_t* ptr(uint32_t p) { assert(p && p < sizeof(bytes)); return bytes+p; }
static uint32_t runtime_alloc(uint32_t size, uint32_t align) {
    const uint32_t base = (next + align-1) & ~(align-1);
    next = base + size;
    assert(next <= sizeof(bytes));
    return base;
}
static uint32_t host_alloc(uint32_t size, uint32_t align) { return runtime_alloc(size, align); }
}
static void st16(uint32_t p, uint16_t x) { *mem::ptr(p)=x>>8; *mem::ptr(p+1)=x; }
static void st32(uint32_t p, uint32_t x) { st16(p,x>>16); st16(p+2,x); }
static uint16_t ld16(uint32_t p) { return (uint16_t(*mem::ptr(p))<<8) | *mem::ptr(p+1); }
static uint32_t ld32(uint32_t p) { return (uint32_t(ld16(p))<<16) | ld16(p+2); }
namespace audio {
static std::atomic<unsigned> pushed{}, flushed{}, opened{};
void init() { ++opened; }
void flush() { ++flushed; }
int channels() { return 2; }
bool gamepad_sounds() { return false; }
float gamepad_sounds_volume() { return 1.f; }
void stats(uint64_t& a, uint64_t& b) { a = b = 0; }
int target_frames() { return 3840; }
int buffered_frames() { return 3840; }
void push(const int16_t*, int n) { assert(n == 144); ++pushed; }
}
namespace game_clock { double rate() { return 1.0; } }
struct Done {};
namespace host {
static bool live = false, fail = false;
static std::thread worker;
static unsigned started = 0;
void set_thread_name(const char*) {}
bool start_thread(void (*fn)(), size_t stack) {
    assert(stack == 4u<<20);
    if (fail) return false;
    assert(++started == 1);
    if (live) worker = std::thread([fn]{ try { fn(); } catch (const Done&) {} });
    return true;
}
}
namespace threads {
static std::atomic<bool> stop{}, delay{}, waiting{};
static std::atomic<unsigned> inside{};
static Cpu cpu;
Cpu* make_service_cpu(const char*, uint32_t) { return &cpu; }
void set_service_core(int) {}
void service_begin() {
    if (stop) throw Done{};
    assert(++inside == 1);
}
void service_end() { assert(--inside == 0); }
bool ensure_core() {
    waiting = true;
    until([] { return !delay.load(); });
    waiting = false;
    return true;
}
void release_core() {}
}
"""

TESTS = r"""
static std::atomic<unsigned> resets{}, fresh{};
static uint32_t guest_call(Cpu*, uint32_t callback, std::initializer_list<uint32_t>) {
    if (callback == 10) {
        ++resets;
        call(AXQuit);
        assert(!call(AXIsInit));
        call(AXInit);
        call(AXRegisterAppFrameCallback, {20});
    } else if (callback == 20) {
        ++fresh;
    } else if (callback == 40) {
        call(AXQuit);
        call(AXInit);
        assert(call(AXAcquireVoice, {7, 0, 123}) == g_vpb_base);
    } else {
        assert(false && "obsolete callback survived a mixer restart");
    }
    return 0;
}
static void restart() {
    host::live = true;
    threads::delay = true;
    call(AXInit);
    until([] { return threads::waiting.load(); });
    const auto initial = mem::next;
    const uint32_t vpb = g_vpb_base;
    for (unsigned i = 0; i < 512; ++i) {
        call(AXRegisterAppFrameCallback, {99});
        call(AXRegisterAuxCallback, {0, 0, 0, 99, 123});
        call(AXRegisterDeviceFinalMixCallback, {1, 99});
        call(AXQuit);
        call(AXQuit);
        assert(!call(AXIsInit));
        call(AXInit);
        call(AXInit);
        assert(call(AXIsInit) && g_vpb_base == vpb && mem::next == initial);
    }
    assert(audio::flushed == 512 && audio::opened == 1 && host::started == 1);
    call(AXRegisterAppFrameCallback, {20});
    threads::delay = false;
    until([] { return fresh && audio::pushed; });
    call(AXQuit);
    until([] { return threads::inside == 0; });
    const auto paused = audio::pushed.load();
    std::this_thread::sleep_for(25ms);
    assert(audio::pushed == paused && !threads::inside);
    call(AXInit);
    until([&] { return audio::pushed > paused; });
    threads::stop = true;
    host::worker.join();
    assert(host::started == 1 && mem::next == initial);
}
static void callbacks() {
    Cpu cpu{};
    call(AXInit);
    for (unsigned stage = 0; stage < 3; ++stage) {
        call(AXQuit);
        call(AXInit);
        if (stage == 0) {
            call(AXRegisterAuxCallback, {0, 0, 0, 10, 0});
            call(AXRegisterAuxCallback, {0, 0, 1, 99, 0});
        } else if (stage == 1) {
            call(AXRegisterAppFrameCallback, {10});
            call(AXRegisterAppFrameCallback, {99});
        } else {
            call(AXRegisterDeviceFinalMixCallback, {0, 10});
        }
        call(AXRegisterDeviceFinalMixCallback, {1, 99});
        mix_frame(&cpu);
        assert(resets == stage+1 && audio::pushed == stage);
        mix_frame(&cpu);
        assert(fresh == stage+1 && audio::pushed == stage+1);
    }
}
static void voice_drop() {
    call(AXInit);
    call(AXSetMaxVoices, {1});
    assert(call(AXAcquireVoice, {1, 40, 0}) == g_vpb_base);
    assert(!call(AXAcquireVoice, {2, 0, 124}));
    assert(ld32(g_vpb_base + kVpbUser) == 123 && ld32(g_vpb_base + kVpbPriority) == 7);
}
static void retry() {
    host::fail = true;
    call(AXInit);
    assert(!call(AXIsInit));
    const uint32_t before = mem::next;
    host::fail = false;
    call(AXInit);
    assert(call(AXIsInit) && host::started == 1 && mem::next == before);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    if (!strcmp(argv[1], "restart")) restart();
    else if (!strcmp(argv[1], "callback")) callbacks();
    else if (!strcmp(argv[1], "drop")) voice_drop();
    else if (!strcmp(argv[1], "retry")) retry();
    else std::abort();
}
"""


class AxLifecycle(unittest.TestCase):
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
            raise RuntimeError("Host C++ compiler required for AX lifecycle tests")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        (work / "ax.cpp").write_text(driver(), encoding="utf-8")
        cls.exe = work / "ax.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O2",
                "-static",
                "-pthread",
                "-I",
                SRC,
                "ax.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=60,
        )

    def check(self, scenario):
        subprocess.run([self.exe, scenario], cwd=self.exe.parent, check=True, timeout=8)

    def test_rapid_restart_uses_one_mixer(self):
        self.check("restart")

    def test_callbacks_can_restart_without_submitting_an_obsolete_frame(self):
        self.check("callback")

    def test_voice_drop_cannot_replace_new_session_voice(self):
        self.check("drop")

    def test_failed_launch_can_retry(self):
        self.check("retry")
