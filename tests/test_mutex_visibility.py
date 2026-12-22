"""Guest code can read Cafe mutex ownership and depth before releasing a lock."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "native/src"


def driver():
    thread = (SRC / "threads.cpp").read_text(encoding="utf-8")
    worker = (SRC / "hle/coreinit_threads.inc").read_text(encoding="utf-8")
    host = (ROOT / "native/tests/check_thread_services.cpp").read_text(encoding="utf-8")
    return (
        host[: host.index('#include "state.inc"')]
        + SCHEDULER
        + thread[thread.index("struct HMutex {"):thread.index("#ifdef NEXO_GENERIC\nnamespace cafe_deallocation {")]
        + thread[
            thread.index("template <typename T>\nstruct ObjTable") : thread.index(
                "// GHS C library locks"
            )
        ]
        + worker[: worker.index("HLE(coreinit, OSGetThreadAffinity)")]
        + CHECKS
    )


SCHEDULER = r"""
struct HMutex;
struct HostThread { uint32_t guest; std::vector<std::pair<HMutex*,uint32_t>> owned_mutexes; };
static thread_local HostThread* t_self;
namespace threads { uint32_t current_thread(){return t_self->guest;} }
enum { W_MUTEX, W_COND, W_SEMAPHORE };
static std::atomic<bool> in_wait{false};
template<class P>
static bool park_wait(std::unique_lock<std::mutex>& lk, std::condition_variable& cv,
                      P pred, int kind, uint32_t) {
    if (kind == W_COND) in_wait = true;
    bool ok = cv.wait_for(lk, 2s, pred);
    assert(ok);
    return ok;
}
"""

CHECKS = r"""
constexpr uint32_t lock_addr = mem::kMem2Start + 0x100;
constexpr uint32_t cond = lock_addr + 0x80;
HostThread owner{mem::kMem2Start+0x800}, other{mem::kMem2Start+0x1000};

static uint32_t invoke(HostThread& t,void(*api)(Cpu*),uint32_t a=lock_addr,uint32_t b=0) {
    t_self=&t;
    Cpu cpu{};
    cpu.thread=&t;
    cpu.r[3]=a;
    cpu.r[4]=b;
    api(&cpu);
    return cpu.r[3];
}
static int32_t depth(){return int32_t(ld32(lock_addr+0x20));}
static void check(uint32_t thread,int count) {
    assert(ld32(lock_addr+0x14)==lock_addr);
    assert(ld32(lock_addr+0x1C)==thread);
    assert(depth()==count);
}
int main() {
    std::memset(mem::ptr(lock_addr),0xa5,0x30);
    invoke(owner,OSInitMutex);
    assert(ld32(lock_addr)==0x6D557458);
    assert(ld32(lock_addr+0x2c)==0xa5a5a5a5);
    check(0,0);
    invoke(owner,OSLockMutex);
    check(owner.guest,1);
    invoke(owner,OSLockMutex);
    check(owner.guest,2);
    assert(invoke(owner,OSTryLockMutex)==1);
    check(owner.guest,3);
    assert(invoke(other,OSTryLockMutex)==0);
    check(owner.guest,3);
    invoke(other,OSUnlockMutex);
    check(owner.guest,3);
    invoke(owner,OSUnlockMutex);
    check(owner.guest,2);

    // A real waiter must see both fields cleared before it signals the owner.
    invoke(owner,OSInitCond,cond);
    std::thread signal([] {
        while (!in_wait) std::this_thread::yield();
        check(0,0);
        assert(invoke(other,OSTryLockMutex)==1);
        check(other.guest,1);
        invoke(other,OSUnlockMutex);
        check(0,0);
        invoke(other,OSSignalCond,cond);
    });
    invoke(owner,OSWaitCond,cond,lock_addr);
    signal.join();
    check(owner.guest,2);
    assert(owner.owned_mutexes.size()==1 && other.owned_mutexes.empty());

    // Middleware decides whether to unlock by loading the guest count.
    for (int i=0;i<2;++i) {
        if (depth()>0) invoke(owner,OSUnlockMutex);
        check(i==0 ? owner.guest : 0,1-i);
    }
    assert(invoke(other,OSTryLockMutex)==1);
    check(other.guest,1);
    invoke(other,OSUnlockMutex);
    check(0,0);
    assert(owner.owned_mutexes.empty() && other.owned_mutexes.empty());

    // GHS lock cookies use an internal table and have no guest OSMutex layout.
    constexpr uint32_t cookie = cond+0x100;
    std::memset(mem::ptr(cookie),0x6f,0x30);
    Cpu cpu{};
    cpu.thread=&other;
    mutex_lock(&cpu,cookie);
    for (unsigned i=0;i<0x30;i++) assert(ld8(cookie+i)==0x6f);
    mutex_unlock(cookie);
    for (unsigned i=0;i<0x30;i++) assert(ld8(cookie+i)==0x6f);
}
"""


class MutexVisibility(unittest.TestCase):
    def test_recursive_count_controls_release(self):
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
            raise RuntimeError("Host C++ compiler required for Cafe mutex tests")
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "mutex.cpp").write_text(driver(), encoding="utf-8")
            exe = work / "mutex.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O1",
                    "-static",
                    "-pthread",
                    "-I",
                    SRC,
                    "mutex.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
