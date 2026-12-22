"""Reproduce the two suspend handoffs and Switch worker stack reclamation."""

import io
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core import session_report

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "native/src"


def section(data, start, end):
    a = data.index(start)
    return data[a : data.index(end, a)] + "\n"


def driver():
    thread = (SRC / "threads.cpp").read_text(encoding="utf-8")
    worker = (SRC / "hle/coreinit_threads.inc").read_text(encoding="utf-8")
    host = (ROOT / "native/tests/check_thread_services.cpp").read_text(encoding="utf-8")
    # Reuse the Cafe synthetic memory and register harness. Set __SWITCH__
    # only after the system headers so the Switch scheduling paths run on PC.
    prefix = section(host, "#include <algorithm>", '#include "state.inc"')
    prefix = prefix.replace(
        "HostThread* thread;",
        "HostThread* thread; uint32_t lr; volatile uint8_t preempt;",
    )
    scheduler = section(
        thread, "static const bool g_sched_on", "// scheduler tick: requests"
    )
    # Stop exactly between the function-entry check and the old preempt
    # clear. The hook exists only in this temporary host translation unit.
    entry = scheduler.index('extern "C" void ppc_preempt(Cpu* c)')
    boundary = scheduler.index("CoreSched& k = g_sched[t->held_core];", entry)
    scheduler = scheduler[:boundary] + "pause_before_clear();\n" + scheduler[boundary:]
    return (
        prefix
        + PLATFORM
        + section(thread, "namespace osthread {", "namespace threads {")
        + section(thread, "static HostThread* host_thread(", "// ----")
        + scheduler
        + CALLBACKS
        + section(
            thread,
            "#if defined(NEXO_GENERIC) && defined(__SWITCH__)\n    auto ticket = worker_stacks::identity(ht);",
            "static void thread_dump_loop",
        )
        + section(
            thread, "HLE(coreinit, OSCreateThread)", "HLE(coreinit, OSGetCurrentThread)"
        )
        + section(
            worker, "HLE(coreinit, OSRunThread)", "HLE(coreinit, OSTestThreadCancel)"
        )
        + section(
            worker, "HLE(coreinit, OSSuspendThread)", "HLE(coreinit, OSDetachThread)"
        )
        + CHECKS
    )


PLATFORM = r"""
#include "scheduler_tick.h"
#include "rpx_preinit.h"
namespace mem { static uint32_t runtime_alloc(uint32_t, uint32_t) { std::abort(); } }
#undef _WIN32
#define __SWITCH__ 1
#define INVALID_HANDLE 0
static unsigned parked_retries=0;
namespace threads {
static void park_sleep_until(std::chrono::steady_clock::time_point) {++parked_retries;}
}
using Handle = uint32_t;
using PpcFunc = void (*)(Cpu*);
#undef LOG
#define LOG(...) std::printf(__VA_ARGS__), std::printf("\n")
namespace mem { std::string read_cstr(uint32_t) { return {}; } }
namespace host { bool core_layout_on() { return false; } }
namespace cores { void place_guest_thread(unsigned) {} }
namespace gx2 {
void publish_staged() {}
static std::atomic<bool> recording{};
bool recording_display_list() { return recording.load(); }
}
namespace mainprof {
struct Mark { Mark(Cpu*, const char*) {} };
bool on(Cpu*) { return false; }
void note_release(uint64_t) {}
}
template<class P> void until(P ready) {
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (!ready()) {
        assert(std::chrono::steady_clock::now() < end);
        std::this_thread::yield();
    }
}
static std::atomic<bool> clearing{}, proceed{};
static void pause_before_clear() {
    clearing = true;
    until([] { return proceed.load(); });
}

// Model libounce with real host threads, counting the handles and the
// committed stack bytes. A detached handle releases neither on this target.
static std::thread jobs[640];
static std::atomic<size_t> committed{}, joined{}, created{};
static std::atomic<bool> reclaimed[640]{}, fail_start{}, no_memory{};
static thread_local size_t current_id;
#define pthread_t size_t
#define pthread_attr_t size_t
#define pthread_attr_init(attr) (*(attr) = 0)
#define pthread_attr_setstacksize(attr, n) (*(attr) = (n))
#define pthread_attr_destroy(attr) ((void)0)
#define pthread_self() current_id
#define pthread_detach(thread) ((void)0)
#define pthread_create launch
#define pthread_join reclaim
static int launch(size_t* out, const size_t* stack, void* (*fn)(void*), void* arg) {
    if (fail_start.exchange(false)) return EAGAIN;
    if (no_memory) return ENOMEM;
    const auto id = ++created;
    assert(id < 640 && *stack == (16u << 20));
    committed += *stack;
    *out = id;
    jobs[id] = std::thread([=] { current_id = id; fn(arg); });
    return 0;
}
static int reclaim(size_t id, void**) {
    assert(id && id <= created && id != current_id && !reclaimed[id].exchange(true));
    jobs[id].join();
    committed -= 16u << 20;
    ++joined;
    return 0;
}
static void fatal(const char*, ...) { std::abort(); }
"""

CALLBACKS = r"""
static void sched_tick_thread() {}  // tests trigger tick cleanup explicitly
static void mem_watch_thread() {}
static void try_entry_park(HostThread*, Cpu*) { std::abort(); }
static void park_gate(HostThread* ht) { ht->wst = kRunning; }
template<class P>
static void park_wait(std::unique_lock<std::mutex>& lk, std::condition_variable& cv,
                      P pred, uint8_t, uint32_t) {
    assert(cv.wait_for(lk, 5s, pred));
}
constexpr uint32_t base = mem::kMem2Start, entry = 0x02001000;
namespace dispatch { static bool lookup(uint32_t pc) { return pc == entry || pc == entry + 4; } }
static std::atomic<bool> hold_guest{};
static std::atomic<unsigned> calls{};
// This fixture extracts the worker without the coroutine backend. Observe
// cleanup once per guest job even if the native worker runs many jobs.
namespace cafe_coroutine {
static std::atomic<unsigned> resets{};
static void reset() { ++resets; }
}
namespace cafe_tls {
static std::atomic<unsigned> releases{};
static void release(Cpu* c) { assert(c->thread == t_self && t_self->holds_core); ++releases; }
}
static uint32_t guest_call(Cpu* c, uint32_t pc, std::initializer_list<uint32_t> args) {
    assert(t_self == c->thread && t_self->holds_core && dispatch::lookup(pc));
    assert(c->r[31] == 0 && c->r[1] == t_self->stack_top - 0x20 && c->core == t_self->core);
    c->r[31] = 123;
    ++calls;
    until([] { return !hold_guest.load(); });
    return args.begin()[0] + args.begin()[1] + pc - entry;
}
static void* thread_main(void* data) {
    auto* ht = t_self = static_cast<HostThread*>(data);
    const std::string name = "Worker";
"""

CHECKS = r"""
static HostThread* active(uint32_t address) {
    auto* ht = create_thread(address, entry, 0, 0, mem::kMem2End, 4096, 16, 2);
    ht->started = true;
    ht->suspend = 0;
    return ht;
}
static bool queued(HostThread* ht) {
    auto& k = g_sched[1];
    std::lock_guard<std::mutex> hold(k.m);
    return std::find(k.ready.begin(), k.ready.end(), ht) != k.ready.end();
}
static void queued_suspend() {
    auto* owner = active(base);
    auto* blocked = active(base + 0x1000);
    auto* next = active(base + 0x2000);
    core_acquire(owner);
    std::atomic<bool> resumed{}, ran{}, handoff{}, release{};
    std::thread first([&] {
        t_self = blocked;
        core_acquire(blocked);
        assert(resumed && blocked->holds_core);
        ran = true;
        core_release(blocked);
    });
    until([&] { return queued(blocked); });
    assert(call(OSSuspendThread, {blocked->guest}).r[3] == 0);
    call(__OSSuspendThreadNolock, {blocked->guest});
    assert(blocked->suspend == 2 && blocked->suspendRequested);
    std::thread second([&] {
        t_self = next;
        core_acquire(next);
        handoff = true;
        until([&] { return release.load(); });
        core_release(next);
    });
    until([&] { return queued(next); });
    core_release(owner);
    until([&] { return handoff.load(); });
    assert(!ran && !queued(blocked));
    assert(call(OSResumeThread, {blocked->guest}).r[3] == 2);
    assert(blocked->suspendRequested && !ran);
    resumed = true;
    assert(call(OSResumeThread, {blocked->guest}).r[3] == 1);
    until([&] { return queued(blocked); });
    release = true;
    first.join();
    second.join();
    assert(ran && !g_tick.has_ready_contender());
}

static void preempt_suspend() {
    auto* worker = active(base);
    std::atomic<bool> returned{}, resumed{};
    std::thread job([&] {
        t_self = worker;
        core_acquire(worker);
        worker->cpu.preempt = 1;
        ppc_preempt(&worker->cpu);
        assert(resumed && worker->holds_core);
        returned = true;
        core_release(worker);
    });
    until([] { return clearing.load(); });
    assert(call(OSSuspendThread, {base}).r[3] == 0);
    proceed = true;
    until([] {
        std::lock_guard<std::mutex> lock(g_sched[1].m);
        return !g_sched[1].owner;
    });
    assert(!returned);
    resumed = true;
    assert(call(OSResumeThread, {base}).r[3] == 1);
    job.join();
    assert(returned && !worker->cpu.preempt);
}

static void worker_reclamation() {
    constexpr uint32_t out = base + 0x1000;
    // Ordinary OSResumeThread runs are still one-shot, even when reusing an address.
    for (unsigned i = 0; i < 48; ++i) {
        assert(call(OSCreateThread, {base, entry, i, 7, mem::kMem2End, 4096, 16, 2}).r[3]);
        auto* ht = host_thread(base);
        assert(call(OSResumeThread, {base}).r[3] == 1);
        until([&] { return ht->exited.load(); });
        if (i % 3 == 0) {
            std::thread tick([] { worker_stacks::reap(); });
            worker_stacks::reap();
            tick.join();
        }
        if (i % 3 != 1) {
            // Host stacks can already be gone when the guest joins.
            assert(call(OSJoinThread, {base, out}).r[3] && ld32(out) == i + 7);
        }
        assert(committed <= (16u << 20));
    }
    assert(created == 48 && joined == created && !committed);
    // Guest-detached jobs also need a host join, but the main thread has
    // its own join in run_main and must never be collected by this queue.
    auto* detached = create_thread(base + 0x2000, entry, 0, 0, mem::kMem2End, 4096, 16, 10);
    assert(call(OSResumeThread, {detached->guest}).r[3] == 1);
    until([&] { return detached->exited.load(); });
    assert(!call(OSJoinThread, {detached->guest, out}).r[3]);
    worker_stacks::reap();
    assert(joined == created && !committed);
    auto* main = active(base + 0x3000);
    main->is_main = true;
    assert(start_host_thread(main));
    until([&] { return main->exited.load(); });
    worker_stacks::reap();
    assert(!reclaimed[main->pt] && joined + 1 == created);
    pthread_join(main->pt, nullptr);
    assert(joined == created && !committed);
    assert(!call(OSRunThread, {main->guest, entry, 0, 0}).r[3]);
    auto* service = create_thread(base + 0x4000, 0, 0, 0, mem::kMem2End, 4096, 16, 2, true);
    assert(!call(OSRunThread, {service->guest, entry, 0, 0}).r[3]);
    assert(!worker_stacks::counts.starts && !worker_stacks::counts.idle);
}

static HostThread* reusable(uint32_t address = base, unsigned mask = 2) {
    assert(call(OSCreateThread, {address, 0, 0, 0, mem::kMem2End, 4096, 16, mask}).r[3]);
    return host_thread(address);
}
static worker_stacks::Counters stats() {
    std::lock_guard<std::mutex> hold(worker_stacks::mutex);
    return worker_stacks::counts;
}
static void drain() {
    until([] {
        worker_stacks::reap();
        return joined.load() == created.load();
    });
    assert(!committed && !stats().idle && !stats().active);
    assert(stats().finished == stats().starts && stats().starts == calls);
    assert(cafe_coroutine::resets == calls);
    assert(cafe_tls::releases == calls);
}
static void bounded_worker_reuse() {
    auto* ht = reusable();
    constexpr uint32_t out = base + 0x1000;
    for (unsigned i = 0; i < 512; ++i) {
        assert(call(OSRunThread, {base, entry, i, 7}).r[3]);
        until([&] { return ht->exited.load(); });
        assert(ht->run_id == i+1 && ht->exit_value == i+7);
        assert(ld32(base + osthread::kExitValue) == i+7);
        if (i % 3 != 1) {
            assert(call(OSJoinThread, {base, out}).r[3] && ld32(out) == i+7);
            assert(!call(OSJoinThread, {base, out}).r[3]);
        }
        assert(committed == (16u << 20));
    }
    assert(created == 1 && !joined && stats().reused == 511);
    assert(stats().starts == 512 && stats().peak == 1 && !stats().failed);
    drain();  // no new calls to OSRunThread, the last worker expires on its own
    assert(call(OSRunThread, {base, entry, 9, 4}).r[3]);
    assert(call(OSJoinThread, {base, out}).r[3] && ld32(out) == 13);
    assert(created == 2 && stats().reused == 511);
    drain();
}
static void parallel_jobs() {
    HostThread* group[6];
    hold_guest = true;
    for (unsigned i = 0; i < 6; ++i) {
        auto* ht = group[i] = reusable(base + i * 0x1000, 1 << (i % 3));
        assert(call(OSRunThread, {ht->guest, entry, i, 15}).r[3]);
        assert(!call(OSRunThread, {ht->guest, entry, 0, 0}).r[3]);
    }
    assert(stats().active == 6 && stats().peak == 6);
    hold_guest = false;
    constexpr uint32_t out = base + 0x8000;
    for (unsigned i = 0; i < 6; ++i) {
        assert(call(OSJoinThread, {group[i]->guest, out}).r[3] && ld32(out) == i+15);
    }
    worker_stacks::reap();
    assert(stats().idle <= 3 && committed <= (48u << 20));
    drain();

    // Two issuers race the same waiting worker. Only one job may be published.
    assert(call(OSRunThread, {base, entry, 0, 0}).r[3]);
    assert(call(OSJoinThread, {base, out}).r[3]);
    hold_guest = true;
    std::atomic<unsigned> accepted{};
    auto start = [&] { accepted += call(OSRunThread, {base, entry, 9, 15}).r[3]; };
    std::thread a(start), b(start);
    a.join();
    b.join();
    assert(accepted == 1 && stats().active == 1);
    hold_guest = false;
    assert(call(OSJoinThread, {base, out}).r[3] && ld32(out) == 24);
    drain();
}
static void identity_changes() {
    constexpr uint32_t out = base + 0x2000;
    auto* ht = reusable();
    auto check = [&](uint32_t pc) {
        const auto before = created.load();
        assert(call(OSRunThread, {base, pc, 6, 7}).r[3]);
        assert(call(OSJoinThread, {base, out}).r[3] && ld32(out) == 13+pc-entry);
        assert(created == before + 1);
    };
    check(entry);
    check(entry+4);
    { std::lock_guard<std::mutex> lk(ht->m); ht->core = 2; }
    check(entry+4);
    { std::lock_guard<std::mutex> lk(ht->m); ht->prio = 5; }
    check(entry+4);
    st32(base + osthread::kName, base+0x8000);
    check(entry+4);
    // Replacing an OSThread at the same guest address must never inherit a ticket.
    auto* other = reusable();
    assert(other != ht);
    check(entry);
    drain();
    gx2::recording = true;
    check(entry);
    assert(!stats().idle);
    gx2::recording = false;
    drain();
}
static void failure_recovery() {
    auto* ht = reusable();
    constexpr uint32_t out = base + 0x2000;
    assert(call(OSRunThread, {base, entry, 40, 2}).r[3]);
    until([&] { return ht->exited.load(); });
    // A mismatched job must release the old worker even if launch fails.
    fail_start = true;
    assert(!call(OSRunThread, {base, entry+4, 33, 99}).r[3]);
    assert(ht->run_id == 1 && ht->entry == entry && ht->exited);
    assert(stats().failed == 1 && stats().starts == 1);
    assert(call(OSJoinThread, {base, out}).r[3] && ld32(out) == 42);
    drain();
    assert(call(OSRunThread, {base, entry+4, 1, 2}).r[3]);
    assert(call(OSJoinThread, {base, out}).r[3] && ld32(out) == 7);
    drain();
}
static void memory_pressure() {
    auto* ht = reusable();
    no_memory = true;
    for(unsigned i=0;i<256;++i) {
        assert(!call(OSRunThread,{base,entry,1,2}).r[3]);
        assert(ht->exited && !ht->run_id && !committed);
        assert(worker_stacks::retry_ms==std::min(8u,1u<<std::min(3u,i)));
    }
    assert(parked_retries==256 && stats().failed==256);
    no_memory=false;
    assert(call(OSRunThread,{base,entry,1,2}).r[3]);
    assert(!worker_stacks::retry_ms);
    assert(call(OSJoinThread,{base,base+0x2000}).r[3] && ld32(base+0x2000)==3);
    drain();
}
static void expired_claim() {
    auto* ht = reusable();
    assert(call(OSRunThread, {base, entry, 1, 2}).r[3]);
    until([&] { return ht->exited.load(); });
    {
        // Model a delayed issuer which already owns m at the deadline.
        // The worker is blocked reacquiring it and cannot clear its ticket.
        std::lock_guard<std::mutex> lock(ht->m);
        assert(ht->idle_worker);
        std::this_thread::sleep_until(ht->idle_worker->deadline + 5ms);
        assert(!worker_stacks::claim(ht));
    }
    drain();
    assert(!stats().reused && stats().starts == 1);
}
static void overdue_reader() {
    // All times are set under the core lock. The test is independent of host
    // scheduler jitter and exercises the real admission and wakeup paths.
    auto* owner = active(base);
    auto* reader = active(base + 0x1000);
    auto* peer = active(base + 0x2000);
    auto* service = active(base + 0x3000);
    owner->prio = 8;
    peer->prio = 9;
    reader->prio = 16;
    service->service = true;
    service->prio = -1;
    auto& k = g_sched[1];
    core_acquire(owner);
    std::atomic<bool> in{}, release{}, other{};
    std::thread first([&] {
        t_self = reader;
        core_acquire(reader);
        assert(!other && reader->prio == 16 && reader->holds_core);
        in = true;
        until([&] { return release.load(); });
        core_release(reader);
    });
    until([&] { return queued(reader); });
    std::thread second([&] {
        t_self = peer;
        core_acquire(peer);
        other = true;
        core_release(peer);
    });
    until([&] { return queued(peer); });
    {
        std::lock_guard<std::mutex> hold(k.m);
        auto now = std::chrono::steady_clock::now();
        owner->acquired = now - 1s;
        reader->ready_since = now + 1s;
        assert(best_ready(k) == peer && !should_yield(k, owner));
        reader->ready_since = now - 1s;
        assert(should_yield(k, owner));
        assert(best_ready(k) == reader);
        k.ready.push_back(service);
        assert(best_ready(k) == service && should_yield(k, owner));
        k.ready.pop_back();
        assert(best_ready(k) == reader);
    }
    owner->irq_off = 1;
    owner->cpu.preempt = 1;
    ppc_preempt(&owner->cpu);
    assert(owner->holds_core && !in && !other);
    owner->irq_off = 0;
    core_release(owner);
    until([&] { return in.load(); });
    {
        std::lock_guard<std::mutex> hold(k.m);
        assert(k.owner == reader && best_ready(k) == peer);
        assert(!reader->cpu.preempt);
        reader->acquired = std::chrono::steady_clock::now() + 1s;
        assert(!should_yield(k, reader));
        k.ready.push_back(service);
        assert(should_yield(k, reader));
        k.ready.pop_back();
        reader->acquired = std::chrono::steady_clock::now() - 1s;
        assert(should_yield(k, reader));
    }
    release = true;
    first.join();
    second.join();
    assert(other && k.ready.empty() && !k.owner && !g_tick.has_ready_contender());
}
int main(int argc, char** argv) {
    assert(argc == 2);
    if (!strcmp(argv[1], "queued")) queued_suspend();
    else if (!strcmp(argv[1], "preempt")) preempt_suspend();
    else if (!strcmp(argv[1], "reclaim")) worker_reclamation();
    else if (!strcmp(argv[1], "overdue")) overdue_reader();
    else if (!strcmp(argv[1], "reuse")) bounded_worker_reuse();
    else if (!strcmp(argv[1], "parallel")) parallel_jobs();
    else if (!strcmp(argv[1], "identity")) identity_changes();
    else if (!strcmp(argv[1], "failure")) failure_recovery();
    else if (!strcmp(argv[1], "pressure")) memory_pressure();
    else if (!strcmp(argv[1], "expired")) expired_claim();
    else std::abort();
}
"""


class WorkerSuspendTests(unittest.TestCase):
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
            raise RuntimeError("Host C++ compiler required for scheduler tests")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        (work / "worker.cpp").write_text(driver(), encoding="utf-8")
        cls.exe = work / "worker.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O2",
                "-static",
                "-pthread",
                "-I",
                SRC,
                "worker.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=60,
        )

    def run_worker(self, mode):
        env = os.environ.copy()
        env.pop("WWHD_NO_SCHED", None)
        env.pop("WWHD_WATCH_MEM", None)
        job = subprocess.run(
            [self.exe, mode],
            env=env,
            cwd=self.exe.parent,
            check=True,
            timeout=15,
            stdout=subprocess.PIPE,
        )
        if mode == "failure":
            self.assertRegex(
                job.stdout, rb"\[threads\] pthread_create failed rc=[1-9][0-9]*"
            )
        return session_report._parse(
            io.BytesIO(job.stdout), "test.log", len(job.stdout), lambda: False
        )

    def test_starved_reader_progress(self):
        self.run_worker("overdue")

    def test_queued_suspend(self):
        self.run_worker("queued")

    def test_preempt_suspend(self):
        self.run_worker("preempt")

    def test_bounded_worker_reuse(self):
        run = self.run_worker("reuse")
        # 512 back-to-back jobs and one fresh job after expiry.
        self.assertEqual(run["workers"]["starts"], 513)
        self.assertEqual(run["workers"]["reused"], 511)
        self.assertEqual(run["workers"]["finished"], 513)
        self.assertEqual(run["workers"]["active"], 0)

    def test_expired_ticket_before_worker_wakes(self):
        self.run_worker("expired")

    def test_concurrent_workers_and_single_claim(self):
        self.run_worker("parallel")

    def test_replacement_and_changed_identity(self):
        self.run_worker("identity")

    def test_host_creation_failure_preserves_guest_exit(self):
        run = self.run_worker("failure")
        self.assertEqual(run["workers"]["failed"], 1)

    def test_worker_backoff(self):
        run = self.run_worker("pressure")
        self.assertEqual(run["workers"]["failed"], 256)

    def test_worker_reclamation(self):
        thread = (SRC / "threads.cpp").read_text(encoding="utf-8")
        tick = section(
            thread,
            "static void sched_tick_thread() {",
            "if (!g_tick.has_ready_contender())",
        )
        self.assertIn("worker_stacks::reap();", tick)
        self.run_worker("reclaim")
