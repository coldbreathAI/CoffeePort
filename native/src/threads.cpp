#include "game_clock.h"

#include "mods/story_native_stage_owner.h"
// Guest threads run on host pthreads. OS synchronization objects live in guest
// memory (the game allocates them) and are backed by host objects keyed by
// their guest address.
#if !defined(_WIN32) && !defined(__SWITCH__)
#include <dlfcn.h>
#endif
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#include "platform/host.h"
#include "platform/sleep.h"
#ifdef __SWITCH__
#include "platform/cores_switch.h"  // (this fork) guest threads on core 3 (docs/guest-core3-plan.md)
#endif
#ifdef __APPLE__
#include <pthread/qos.h>
#endif


#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "runtime.h"
#ifdef NEXO_GENERIC
#include "rpx_preinit.h"
#include "rpx_tls.h"
#include "service_callback.h"
#endif
#include "native_quiescence.h"
#include "native_quiescence_audit.h"
#include "savestate.h"
#include "state_metadata_validation.h"
#include "scheduler_tick.h"
#include "rendezvous.h"
#include "render_prof.h"
#include "hle/os_time.h"
#include "fixed_seed.h"
#include "platform/perf_hint.h"
#include "platform/thread_sampler.h"
#ifdef NEXO_GENERIC
#include "hle/coreinit_generic_range.inc"
#include "hle/coreinit_coroutine.inc"
#endif

static void wake_timed_events();

// ---------------------------------------------------------------- time
namespace timebase {
static const auto g_boot = std::chrono::steady_clock::now();
uint64_t now() {
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - g_boot).count();
    return (uint64_t)((unsigned __int128)ns * kTicksPerSec / 1000000000ull);
}
static std::atomic<int64_t> g_guest_offset{0};
uint64_t simulation_now() {
    if (!game_clock::shifted()) return now();
    const auto s = game_clock::sample();
    const auto boot = std::chrono::duration_cast<std::chrono::nanoseconds>(g_boot.time_since_epoch()).count();
    return uint64_t((unsigned __int128)(s.guest - boot) * kTicksPerSec / 1000000000ull);
}
uint64_t guest_now() { return simulation_now() + (uint64_t)g_guest_offset.load(std::memory_order_relaxed); }
uint64_t to_guest(uint64_t host_ticks) { return host_ticks + (uint64_t)g_guest_offset.load(std::memory_order_relaxed); }
uint64_t to_host(uint64_t guest_ticks) { return guest_ticks - (uint64_t)g_guest_offset.load(std::memory_order_relaxed); }
void set_guest_now(uint64_t guest_ticks) { g_guest_offset = (int64_t)(guest_ticks - simulation_now()); }
}  // namespace timebase

extern "C" uint64_t ppc_timebase(void) { return timebase::guest_now(); }

static std::chrono::nanoseconds ticks_to_ns(uint64_t t) {
    return std::chrono::nanoseconds((int64_t)((unsigned __int128)t * 1000000000ull / timebase::kTicksPerSec));
}

// ---------------------------------------------------------------- OSThread
// Offsets into the guest OSThread structure (see Cemu coreinit_Thread.h)
namespace osthread {
constexpr uint32_t kSize = 0x6A0;
constexpr uint32_t kState = 0x324;
constexpr uint32_t kAttr = 0x325;
constexpr uint32_t kId = 0x326;
constexpr uint32_t kSuspend = 0x328;
constexpr uint32_t kEffPrio = 0x32C;
constexpr uint32_t kBasePrio = 0x330;
constexpr uint32_t kExitValue = 0x334;
constexpr uint32_t kStackBase = 0x394;
constexpr uint32_t kStackEnd = 0x398;
constexpr uint32_t kEntry = 0x39C;
constexpr uint32_t kSpecific = 0x57C;
constexpr uint32_t kName = 0x5C0;
constexpr uint32_t kCleanup = 0x5CC;
constexpr uint32_t kAffinity = 0x304;
enum State : uint8_t { NONE = 0, READY = 1, RUNNING = 2, WAITING = 4, MORIBUND = 8 };
}  // namespace osthread

#if defined(NEXO_GENERIC) && defined(__SWITCH__)
// One ticket per host pthread, owned on its stack. Only the matching
// HostThread can claim it, and only while holding that HostThread's mutex.
struct WorkerTicket {
    uint32_t entry = 0, core = 0, name = 0;
    int priority = 0;
    std::chrono::steady_clock::time_point deadline{};
    bool claimed = false;
};
#endif

struct HMutex;
struct HostThread {
    uint32_t guest = 0;  // OSThread*
    Cpu cpu{};
    // Captured once at create_thread, separate from mutable guest OSThread
    // fields. threads_ss_load leaves these invalid for recreated threads.
    uint32_t stack_bottom = 0, stack_top = 0;
    bool stack_bounds_valid = false;
    std::mutex m;
    std::condition_variable cv;
    // waiting for its emulated core (core_acquire, with the core's mutex): a release wakes only the
    // thread that runs next, not every waiter (they all sat on the main thread's host core, each
    // waking for nothing at every release)
    std::condition_variable sched_cv;
    int suspend = 1;
    std::atomic<bool> initialized{false};
    std::atomic<bool> started{false};
    std::atomic<bool> exited{false};
    uint32_t exit_value = 0;
    uint32_t entry = 0, argc = 0, argv = 0;
    uint32_t core = 1;  // emulated core this thread is bound to (for OSGetCoreId)
#ifdef _WIN32
    HANDLE pt = nullptr;
#else
    pthread_t pt{};
#endif
    // scheduling
#ifdef NEXO_GENERIC
    std::atomic<int> prio{16};
    int priority_band = 0;    // Relative to the ordinary application priority range.
    bool parked_for_suspend = false;  // Protected by m.
    bool detached = false;    // guest joinability, protected by m
    bool joined = false;
    uint64_t run_id = 0;      // OSRunThread can recycle this object before a joiner is scheduled
#ifdef __SWITCH__
    WorkerTicket* idle_worker = nullptr;  // protected by m, never a guest address
#endif
    std::atomic<bool> cancelRequested{false};
    std::atomic<bool> cancelDisabled{false};
    uint32_t schedulerDepth = 0;
    bool schedulerLocked = false;
    uint32_t deallocator = 0;
    bool deallocating = false;
    std::atomic<uint32_t> quantumUs{500};
    std::atomic<bool> cleaning{false};  // Guest cancellation is masked inside the exit callback.
    std::atomic<bool> suspendRequested{false};
    // Only the running owner edits this list. A zero address denotes a
    // private C runtime lock with no guest OSMutex structure.
    std::vector<std::pair<HMutex*,uint32_t>> owned_mutexes;
#else
    int prio = 16;            // lower runs first; service threads (alarms, audio) use -1
#endif
    bool holds_core = false;
    uint32_t held_core = 0;   // core actually held (affinity may change while holding)
    int irq_off = 0;          // OSDisableInterrupts: no preemption
    std::chrono::steady_clock::time_point ready_since;  // when it started waiting for its core
    bool service = false;
    // statistics
    std::chrono::steady_clock::time_point acquired;
    std::atomic<uint64_t> held_ns{0}, wait_ns{0};
    bool is_main = false;      // the game's main thread (run_main; main_profile.h)
#ifdef NEXO_GENERIC
    uint32_t pending_preinit = 0;
#endif
#ifdef __APPLE__
    mach_port_t mach = 0;     // for CPU time statistics
    uint64_t last_cpu_us = 0;
#endif
#ifdef __SWITCH__
    Handle nx = INVALID_HANDLE;  // for CPU time statistics (svcGetInfo ThreadTickCount)
    uint64_t last_cpu_ticks = 0;
#endif
    // save states: whether the thread is parked at a point where its whole state is its Cpu plus
    // guest memory plus the HLE objects (see park_wait)
    std::atomic<int> wst{0};   // kRunning, kParked or kRequester
    uint8_t wait_kind = 0;     // WaitKind of the park
    uint32_t wait_obj = 0;     // guest address of the object waited on
    bool woken = false;        // wakeup token of OSWaitEvent / OSSleepThread (guarded by the object's mutex)
    // loading a save state: park at this function entry (thread saved there, see try_entry_park)
    bool has_target = false;
    uint32_t tgt_fn = 0, tgt_r1 = 0, tgt_lr = 0;
};
enum WaitState { kRunning = 0, kParked = 1, kRequester = 2 };
enum WaitKind : uint8_t { W_NONE, W_MUTEX, W_EVENT, W_MSG_SEND, W_MSG_RECV, W_SLEEPQ, W_JOIN, W_RDV, W_SLEEP, W_SERVICE, W_ENTRY,
#ifdef NEXO_GENERIC
    W_SEMAPHORE, W_COND,
#endif
};

// core from an affinity mask (bit0 = core 0, bit1 = core 1, bit2 = core 2); fallback if none set
static uint32_t core_from_affinity(uint32_t mask, uint32_t fallback) {
    mask &= 7;
    if (!mask || mask == 7) return fallback;
    return (uint32_t)__builtin_ctz(mask);
}

bool g_trace_msg = getenv("WWHD_TRACE_MSG") != nullptr;
static std::mutex g_threads_mutex;
static std::unordered_map<uint32_t, HostThread*> g_threads;  // by guest OSThread*
static thread_local HostThread* t_self = nullptr;
static thread_local Cpu* t_cpu = nullptr;
static uint32_t g_sda_base, g_sda2_base;
static uint16_t g_next_id = 1;

struct HMutex {
    std::mutex m;
    std::condition_variable cv;
    const void* owner = nullptr;
    int count = 0;
    uint32_t waiters = 0;
};
#ifdef NEXO_GENERIC
// Cafe drops both standard and fast mutexes at thread exit. Never traverse
// guest links or take the registry lock while waking blocked owners.
namespace cafe_owned {
static void acquired(HMutex* mx, const void* self, uint32_t guest) {
    if (t_self && self == t_self && !mx->owner)
        t_self->owned_mutexes.emplace_back(mx, guest);
}
static void forget(HMutex* mx) {
    if (!t_self || mx->owner != t_self) return;
    auto& held = t_self->owned_mutexes;
    for (auto i = held.size(); i; --i) {
        if (held[i-1].first != mx) continue;
        held[i-1] = held.back();
        held.pop_back();
        return;
    }
}
static void release(HostThread* t) {
    for (const auto& [mx, addr] : t->owned_mutexes) {
        bool wake;
        {
            std::lock_guard<std::mutex> hold(mx->m);
            // OSInitMutex may have recycled the address for another owner.
            if (mx->owner != t) continue;
            if (addr && cafe_sync::mapped(addr, 0x2c) &&
                (ld32(addr) == 0x6d557458 || ld32(addr) == 0x664d7458) &&
                ld32(addr + 0x1c) == t->guest) {
                st32(addr + 0x1c, 0);
                st32(addr + 0x20, 0);
            }
            mx->count = 0;
            mx->owner = nullptr;
            wake = mx->waiters != 0;
        }
        if (wake) mx->cv.notify_all();
    }
    t->owned_mutexes.clear();
}
}
#endif

#ifdef NEXO_GENERIC
namespace cafe_deallocation {
struct Task {
    HostThread* target;
    uint64_t run;
    uint32_t thread, stack, core, fn;
};
static std::mutex gate;
static std::condition_variable changed;
static std::deque<Task> jobs;
// Caller holds t->m. Queue once, after the last write to the guest thread.
// The consumer must acquire t->m before using this record.
static void enqueue(HostThread* t) {
    if (!t->deallocator || t->deallocating) return;
    const auto stack = t->stack_bounds_valid ? t->stack_bottom : ld32(t->guest + osthread::kStackEnd);
    Task task{t, t->run_id, t->guest, stack, t->core, t->deallocator};
    t->deallocator = 0;
    t->deallocating = true;
    {
        std::lock_guard<std::mutex> hold(gate);
        jobs.push_back(task);
    }
    changed.notify_one();
}
}
// This guest-facing lock serializes explicit scheduler critical sections.
// Never expose a host mutex across a call to translated code. Contending
// guests park through the normal core handoff path.
namespace cafe_scheduler {
static std::mutex gate;
static std::condition_variable changed;
static HostThread* owner = nullptr;
static uint32_t token;
static bool release(HostThread* t) {
    if (!t || !t->schedulerLocked) return false;
    {
        std::lock_guard<std::mutex> hold(gate);
        if (owner != t) return false;
        owner = nullptr;
        t->schedulerLocked = false;
        token = 0;
    }
    changed.notify_one();
    return true;
}
}
#endif

// Guest names are borrowed pointers. A diagnostic may run after the guest
// has reclaimed an OSThread, or while a name ends at a mapping boundary.
static std::string diagnostic_thread_name(const HostThread* t) {
#ifdef NEXO_GENERIC
    if (t->exited.load(std::memory_order_acquire) || !cafe_sync::mapped(t->guest, osthread::kSize)) return {};
    const uint32_t address = ld32(t->guest + osthread::kName);
    char name[64];
    uint32_t n = 0;
    while (n < sizeof name && cafe_sync::mapped(address + n, 1)) {
        const uint8_t b = ld8(address + n);
        if (!b) break;
        name[n++] = b < 0x20 || b == 0x7f ? '?' : char(b);
    }
    return std::string(name, n);
#else
    return mem::read_cstr(ld32(t->guest + osthread::kName));
#endif
}

namespace threads {
Cpu* current() { return t_cpu; }
uint32_t current_thread() { return t_self ? t_self->guest : 0; }
int current_core() { return t_self ? int(t_self->core) : -1; }
bool current_stack_bounds(const Cpu* c, uint32_t& bottom, uint32_t& top) {
    bottom=top=0;
    HostThread* const t=t_self;
    if(!c||!t||t_cpu!=c||c!=&t->cpu||c->thread!=t||!t->guest||
       !t->stack_bounds_valid)return false;
    const uint32_t sp=c->r[1];
    // Native callers can reserve frames such as 0x18; stack ownership is a
    // read-only query. Invocation adapters enforce their own alignment.
    if((sp&7)||uint64_t(sp)<uint64_t(t->stack_bottom)+0x40||
       sp>t->stack_top)return false;
    bottom=t->stack_bottom;top=t->stack_top;
    return true;
}
}  // namespace threads
namespace gx2 { void publish_staged(); }

// ---------------------------------------------------------------- per-core scheduling
// Each emulated core runs one guest thread at a time; a ready thread with a higher priority than
// the running one sets its Cpu's preempt flag, and the running thread yields at its next function entry.
// WWHD_NO_SCHED=1 lets all threads run freely (the old behaviour).
static const bool g_sched_on = getenv("WWHD_NO_SCHED") == nullptr;

struct CoreSched {
    std::mutex m;
    std::condition_variable cv;
    HostThread* owner = nullptr;
#ifdef NEXO_GENERIC
    // Protected by m. A queued thread can only leave ready when it acquires
    // the core, which also consumes its grant. Never change the guest priority.
    HostThread* grant = nullptr;
    bool serving_grant = false;
#endif
    std::deque<HostThread*> ready;  // FIFO among equal priorities
};
static CoreSched g_sched[3];
static threads::SchedulerTick g_tick;

#if defined(NEXO_GENERIC) && defined(__SWITCH__)
namespace gx2 { bool recording_display_list(); }
// The Switch detach hook is a no-op (platform/core_switch.cpp). Only a real
// pthread_join releases the kernel thread and its committed stack. Keep the
// host handle independent from the reusable OSThread and guest join result.
namespace worker_stacks {
static std::mutex mutex;
static std::vector<pthread_t> finished;
static std::atomic<bool> pending{false};

// Guest runs and host stacks have different lifetimes. Only OSRunThread
// runs count towards starts/finished. A failed host creation adds no run.
struct Counters {
    unsigned long long starts = 0, reused = 0, active = 0, peak = 0, finished = 0, failed = 0;
    unsigned idle = 0;
};
static Counters counts;
// Multiple OSRunThread callers may independently hit the host stack limit.
// Back off only the caller that failed, after restoring the old guest state.
static thread_local unsigned retry_ms=0;
static std::chrono::steady_clock::time_point pressure_until{};
static constexpr unsigned kMaxIdle = 3;  // at most 3 * 16 MiB committed idle
static constexpr auto kIdleLifetime = std::chrono::milliseconds(150);

static void report_locked() {
    LOG("[threads] workers starts=%llu reused=%llu active=%llu peak=%llu finished=%llu failed=%llu",
        counts.starts, counts.reused, counts.active, counts.peak, counts.finished, counts.failed);
}

static void started(bool reused) {
    retry_ms=0;
    std::lock_guard<std::mutex> guard(mutex);
    ++counts.starts;
    if (reused) ++counts.reused;
    ++counts.active;
    counts.peak = std::max(counts.peak, counts.active);
    if (counts.starts <= 2 || counts.starts % 64 == 0) report_locked();
}

static void failed(int rc) {
    std::lock_guard<std::mutex> guard(mutex);
    ++counts.failed;
    if(rc==ENOMEM||rc==EAGAIN){
        retry_ms=std::min(8u,retry_ms?retry_ms*2:1u);
        pressure_until=std::chrono::steady_clock::now()+kIdleLifetime;
    }else retry_ms=0;
    if (counts.failed <= 4 || (counts.failed & (counts.failed-1)) == 0) {
        report_locked();
        LOG("[threads] pthread_create failed rc=%d", rc);
    }
}

static WorkerTicket identity(HostThread* ht) {
    // The launcher still holds m through updating run_id after pthread_create.
    std::lock_guard<std::mutex> lock(ht->m);
    if (!ht->run_id || ht->is_main || ht->service) return {};
    return {ht->entry, ht->core, ld32(ht->guest + osthread::kName), ht->prio.load()};
}

// Called under ht->m after OSRunThread initialized a fresh CPU and arguments.
// Always disarm a previous ticket, even if a replacement launch might fail.
static bool claim(HostThread* ht) {
    WorkerTicket* ticket = ht->idle_worker;
    if (!ticket) return false;
    ht->idle_worker = nullptr;
    ticket->claimed = ticket->entry == ht->entry && ticket->core == ht->core &&
        ticket->priority == ht->prio.load() && ticket->name == ld32(ht->guest + osthread::kName) &&
        std::chrono::steady_clock::now() < ticket->deadline;
    ht->cv.notify_all();
    return ticket->claimed;
}

static bool reserve_idle(HostThread* ht) {
    // The scheduler tick reaps timed-out pthreads even if the guest stops
    // creating new jobs. Keep one-shot behavior when it has been disabled.
    const bool clean = g_sched_on && !ht->cancelRequested.load() && !ht->suspendRequested.load() &&
        !ht->irq_off && !ht->has_target && !gx2::recording_display_list();
    std::lock_guard<std::mutex> guard(mutex);
    --counts.active;
    ++counts.finished;
    if (!clean || counts.idle >= kMaxIdle || std::chrono::steady_clock::now()<pressure_until) return false;
    ++counts.idle;
    return true;
}

static bool await_job(HostThread* ht, WorkerTicket& ticket, std::unique_lock<std::mutex>& lock) {
    ticket.deadline = std::chrono::steady_clock::now() + kIdleLifetime;
    ticket.claimed = false;
    ht->idle_worker = &ticket;
    // Guest joiners see completion immediately. The idle pthread holds no
    // emulated core and never touches guest memory while awaiting its next job.
    ht->exited.store(true, std::memory_order_release);
    ht->cv.notify_all();
    ht->cv.wait_until(lock, ticket.deadline, [&] { return ht->idle_worker != &ticket; });
    if (ht->idle_worker == &ticket) ht->idle_worker = nullptr;
    std::lock_guard<std::mutex> guard(mutex);
    --counts.idle;
    if (!counts.idle && !counts.active) report_locked();
    return ticket.claimed;
}

static void retire() {
    std::lock_guard<std::mutex> guard(mutex);
    finished.push_back(pthread_self());
    pending.store(true, std::memory_order_release);
}

static void reap() {
    if (!pending.load(std::memory_order_acquire)) return;
    std::vector<pthread_t> batch;
    {
        std::lock_guard<std::mutex> guard(mutex);
        batch.swap(finished);
        pending.store(false, std::memory_order_release);
    }
    // Neither the registry lock nor a scheduler lock may span pthread_join.
    for (pthread_t worker : batch) {
        const int rc = pthread_join(worker, nullptr);
        if (rc) LOG("[thread] failed to release a finished worker (%d)", rc);
    }
}
}  // namespace worker_stacks
#endif

static HostThread* best_ready(CoreSched& k) {  // k.m held
    HostThread* b = nullptr;
    for (HostThread* t : k.ready)  // priority, then FIFO
        if (!b || t->prio < b->prio) b = t;
#ifdef NEXO_GENERIC
    if (k.grant && b && !b->service) return k.grant;
#endif
    return b;
}

static void sched_tick_thread();
#ifdef NEXO_GENERIC
// Only wait at scheduler boundaries, with no scheduler or object lock held.
static void wait_for_resume(HostThread* t) {
    if (!t->suspendRequested.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> guard(t->m);
    // Only the owner can make a coherent snapshot of its live PPC registers.
    // A peer may request suspension before this thread reaches its safe point.
    if (t->suspend && !t->exited.load() && cafe_sync::mapped(t->guest,osthread::kSize)) {
        st32(t->guest+0x0c,t->cpu.r[1]);
        t->parked_for_suspend=true;
    }
    t->cv.wait(guard, [t] {
        return !t->suspend || t->cancelRequested.load() || t->exited.load();
    });
    t->parked_for_suspend=false;
}
// OSSuspendThread sets both the request and the preempt byte under t->m.
// Check under the same lock *after* clearing the byte, outside the scheduler
// lock. A later request then leaves a fresh preempt byte for the next entry.
static bool suspension_pending(HostThread* t) {
    if (t->service) return false;
    std::lock_guard<std::mutex> guard(t->m);
    return t->suspendRequested.load(std::memory_order_relaxed) && !t->cancelRequested.load() && !t->exited.load();
}
#endif
static void flush_deferred_wakes();
static void mem_watch_thread();

#ifdef NEXO_GENERIC
static void acquire_ready_core(HostThread* t) {
#else
static void core_acquire(HostThread* t) {
#endif
    if (!g_sched_on || t->holds_core) return;
    mainprof::Mark main_mark(&t->cpu, "core wait");
    static std::once_flag tick;
    std::call_once(tick, [] {
        std::thread(sched_tick_thread).detach();
        if (getenv("WWHD_WATCH_MEM")) std::thread(mem_watch_thread).detach();
    });
    uint32_t core = t->core;
    CoreSched& k = g_sched[core];
    std::unique_lock<std::mutex> lk(k.m);
    k.ready.push_back(t);
    const bool queued = k.owner || best_ready(k) != t;
    if (queued) g_tick.ready_delta(1);
    if (k.owner && t->prio < k.owner->prio) {
#ifdef NEXO_GENERIC
        __atomic_store_n(&k.owner->cpu.preempt, 1, __ATOMIC_RELAXED);
#else
        k.owner->cpu.preempt = 1;
#endif
    }
    auto start = std::chrono::steady_clock::now();
    t->acquired = start;
    t->ready_since = start;
    bool warned = false;
    while (k.owner || best_ready(k) != t) {
        t->sched_cv.wait_for(lk, std::chrono::seconds(2));
        if (!warned && std::chrono::steady_clock::now() - start > std::chrono::seconds(10)) {
            warned = true;
            std::string a = diagnostic_thread_name(t);
            std::string b = k.owner ? diagnostic_thread_name(k.owner) : "-";
            LOG("[sched] \"%s\" (prio %d) waiting >10s for core %u held by \"%s\" (prio %d, pc %08X)", a.c_str(), int(t->prio), core,
                b.c_str(), k.owner ? int(k.owner->prio) : 0, k.owner ? k.owner->cpu.lr : 0);
        }
    }
    for (auto it = k.ready.begin(); it != k.ready.end(); ++it)
        if (*it == t) { k.ready.erase(it); if (queued) g_tick.ready_delta(-1); break; }
    k.owner = t;
#ifdef NEXO_GENERIC
    k.serving_grant = k.grant == t;
    if (k.serving_grant) k.grant = nullptr;
#endif
    t->holds_core = true;
    t->held_core = core;
    auto now = std::chrono::steady_clock::now();
    t->wait_ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(now - start).count();
    t->acquired = now;
    t->cpu.core = core;
    HostThread* next = best_ready(k);
#ifdef NEXO_GENERIC
    __atomic_store_n(&t->cpu.preempt, next && next->prio < t->prio &&
        (!k.serving_grant || next->service), __ATOMIC_RELAXED);
#else
    t->cpu.preempt = next && next->prio < t->prio;
#endif
#ifdef __SWITCH__
    if (host::core_layout_on()) cores::place_guest_thread(core);  // (this fork) docs/guest-core3-plan.md
#endif
}

static void core_release(HostThread* t) {
    // GX2 commands this thread staged go to the render thread before another thread of the core can
    // run and issue its own (gx2_core.cpp enqueue)
    if (t == t_self) gx2::publish_staged();
    if (!g_sched_on || !t->holds_core) return;
    CoreSched& k = g_sched[t->held_core];
    HostThread* next;
    {
        std::lock_guard<std::mutex> lk(k.m);
        if (k.owner == t) k.owner = nullptr;
        t->holds_core = false;
        const uint64_t held = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t->acquired).count();
        t->held_ns += held;
        if (mainprof::on(&t->cpu)) mainprof::note_release(held);
#ifdef NEXO_GENERIC
        __atomic_store_n(&t->cpu.preempt, 0, __ATOMIC_RELAXED);
#else
        t->cpu.preempt = 0;
#endif
        next = best_ready(k);
    }
    // the waiter that takes the core next (it checks again under the core's mutex before sleeping, so
    // a wake between its check and its wait is not lost)
    if (next) next->sched_cv.notify_one();
}

#ifdef NEXO_GENERIC
static void core_acquire(HostThread* t) {
    if (t->holds_core) return;
    for (;;) {
        if (!t->service) wait_for_resume(t);
        acquire_ready_core(t);
        // A request can arrive while we wait in the ready queue. Hand the
        // core on before parking so the resumer can run on this same core.
        if (!suspension_pending(t)) return;
        core_release(t);
    }
}
#endif

// Like Cafe OS (and Cemu): strict priority, and equal-priority threads round-robin every time slice
// (games busy-wait on other threads of the same core and priority).
// A generic guest may have persistent high-priority audio work: a guest
// waiting more than 64 slices can request one slice at the next safe yield.
// The service CPUs, interrupt masks and explicit suspension still take priority.
static constexpr auto kSlice = std::chrono::microseconds(500);

static bool should_yield(CoreSched& k, HostThread* t) {  // k.m held
    HostThread* next = best_ready(k);
    if (!next) return false;
#ifdef NEXO_GENERIC
    const auto now = std::chrono::steady_clock::now();
    if (!t->service && !next->service) {
        const auto elapsed = now - t->acquired;
        if (k.serving_grant && elapsed < kSlice) return false;
        // The queue is FIFO by insertion time. Pin the choice until the
        // waiter takes the core so that release and wakeup agree. A service
        // thread can still go first and leaves the grant intact.
        HostThread* oldest = k.ready.front();
        if (!k.grant && !oldest->service && now - oldest->ready_since >= 64 * kSlice &&
            (oldest->prio > next->prio || oldest->prio > t->prio))
            k.grant = oldest;
        if (k.grant) return elapsed >= kSlice;
    }
    // Keep service priority and the starvation grant independent of an
    // explicit application quantum. Zero disables equal-priority slicing.
    const auto us = t->quantumUs.load(std::memory_order_relaxed);
    return next->prio < t->prio ||
           (next->prio == t->prio && us && now - t->acquired >= std::chrono::microseconds(us));
#else
    if (next->prio < t->prio) return true;
    return next->prio == t->prio && std::chrono::steady_clock::now() - t->acquired >= kSlice;
#endif
}

// save states: threads that do not reach an HLE wait (pollers) park at a guest function entry.
// 0 off, 1 any thread may (saving), 2 only threads at their saved place (loading)
static std::atomic<int> g_entry_parks{0};
static void try_entry_park(HostThread* t, Cpu* c);
namespace threads { static std::string thread_name(HostThread* t); }

extern "C" void ppc_preempt(Cpu* c) {
    HostThread* t = (HostThread*)c->thread;
    if (__builtin_expect(g_entry_parks.load(std::memory_order_relaxed) != 0, 0) && t) try_entry_park(t, c);
    if (!t || !t->holds_core || t->irq_off) return;
#ifdef NEXO_GENERIC
    if (t->schedulerDepth || t->schedulerLocked) return;
    bool yield;
#endif
    {
        CoreSched& k = g_sched[t->held_core];
        std::lock_guard<std::mutex> lk(k.m);
#ifdef NEXO_GENERIC
        __atomic_store_n(&t->cpu.preempt, 0, __ATOMIC_RELAXED);
        if (c != &t->cpu) __atomic_store_n(&c->preempt, 0, __ATOMIC_RELAXED);
        yield = should_yield(k, t);
#else
        t->cpu.preempt = 0;
        c->preempt = 0;
        if (!should_yield(k, t)) return;
#endif
    }
#ifdef NEXO_GENERIC
    if (!yield && !suspension_pending(t)) return;
#endif
    core_release(t);
    core_acquire(t);
}

#ifdef __SWITCH__
// (this fork) The slow path of PPC_ENTER_FN (ppc.h): yield as ppc_preempt does, then run the function from the top
// (the function entered here has done nothing yet: the check is its first statement). Called as a tail call, so
// the function itself needs no stack frame for this.
extern "C" void ppc_preempt_again(Cpu* c, PpcFunc self) {
    ppc_preempt(c);
    if (__builtin_expect(c->preempt, 0)) {
        // ppc_preempt kept the request (interrupts disabled, or no core held): the function would stop here again
        // and again. Before, it went on, and every call inside it asked again and returned at once; so it runs with
        // the flag lowered and the request goes back up behind it (a request made meanwhile is not lost).
        const uint8_t kept = __atomic_exchange_n(&c->preempt, 0, __ATOMIC_RELAXED);
        self(c);
        __atomic_fetch_or(&c->preempt, kept, __ATOMIC_RELAXED);
        return;
    }
    self(c);
}
#endif

// scheduler tick: requests time-slice / starvation preemption on cores that need it
namespace threads { void report_sched(); }

// debug: WWHD_WATCH_MEM=addr|*ptr+off[,...] polls guest words and logs every change together with
// where each guest thread is (lr), to find who writes a flag
static void mem_watch_thread() {
    host::set_thread_name("mem watch");
    struct W { bool deref; uint32_t a, off; uint32_t last; bool init = false; };
    std::vector<W> ws;
    const char* e = getenv("WWHD_WATCH_MEM");
    while (e && *e) {
        W w{};
        if (*e == '*') { w.deref = true; e++; }
        char* p;
        w.a = (uint32_t)strtoul(e, &p, 16);
        if (*p == '+') w.off = (uint32_t)strtoul(p + 1, &p, 16);
        ws.push_back(w);
        e = *p == ',' ? p + 1 : p;
        if (*p != ',') break;
    }
    for (;;) {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
        for (auto& w : ws) {
            uint32_t addr = w.deref ? ld32(w.a) + w.off : w.a + w.off;
            if (!addr || (w.deref && ld32(w.a) == 0)) continue;
            uint32_t v = ld32(addr);
            if (w.init && v == w.last) continue;
            std::string who;
            {
                std::lock_guard<std::mutex> lk(g_threads_mutex);
                for (auto& [g, t] : g_threads) {
                    char b[96];
                    snprintf(b, sizeof b, " %s@%08X", diagnostic_thread_name(t).c_str(), t->cpu.lr);
                    who += b;
                }
            }
            LOG("[memwatch] t=%.2fs %08X: %08X -> %08X |%s", timebase::now() / (double)timebase::kTicksPerSec, addr, w.last, v,
                who.c_str());
            w.last = v;
            w.init = true;
        }
    }
}
static void sched_tick_thread() {
    host::set_thread_name("sched tick");
    host::raise_thread_priority();
    auto next_report = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    static const bool tick_stats = getenv("WWHD_TICK_STATS") != nullptr;
    auto tick_start = std::chrono::steady_clock::now();
    uint64_t tick_cpu = tick_stats ? rprof::thread_cpu_ns() : 0, tick_wakes = 0;
    for (;;) {
        // (this fork) the fixed 500 us cadence, not upstream's idle wait (g_tick.wait_idle): the deferred
        // wakes below are only flushed here
        std::this_thread::sleep_for(kSlice);
        flush_deferred_wakes();
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
        worker_stacks::reap();
#endif
        ++tick_wakes;
        if (tick_stats && std::chrono::steady_clock::now() - tick_start >= std::chrono::seconds(5)) {
            auto now = std::chrono::steady_clock::now();
            uint64_t cpu = rprof::thread_cpu_ns();
            double seconds = std::chrono::duration<double>(now - tick_start).count();
            LOG("[tick] CPU %.6f ms/s, wakes %.2f/s", (cpu - tick_cpu) / 1e6 / seconds, tick_wakes / seconds);
            tick_start = now; tick_cpu = cpu; tick_wakes = 0;
        }
        if (std::chrono::steady_clock::now() >= next_report) {
            next_report += std::chrono::seconds(5);
            if (threads::sched_stats()) threads::report_sched();
        }
        // Timed waits retain the polling cadence, but cannot require preemption
        // without a ready contender. Queue insertion accounts for contenders
        // under the core lock and requests higher-priority preemption directly.
        // A contender arriving after this check is examined on the next tick,
        // just as one arriving after its core was scanned in the original loop.
        if (!g_tick.has_ready_contender()) continue;
        for (int core = 0; core < 3; core++) {
            CoreSched& k = g_sched[core];
            std::lock_guard<std::mutex> lk(k.m);
            if (k.owner && !k.ready.empty() && should_yield(k, k.owner)) {
#ifdef NEXO_GENERIC
                __atomic_store_n(&k.owner->cpu.preempt, 1, __ATOMIC_RELAXED);
#else
                k.owner->cpu.preempt = 1;
#endif
            }
        }
    }
}

// debug: WWHD_LOG_LONGWAIT=1 reports blocking calls that took longer than 2 s (who waited, from where)
static const bool g_log_longwait = getenv("WWHD_LOG_LONGWAIT") != nullptr;
static thread_local std::chrono::steady_clock::time_point t_block_start;

namespace threads {
// share of wall time each thread held / waited for its core since the last report
void report_sched() {
    static auto last = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    double span = std::chrono::duration<double, std::nano>(now - last).count();
    last = now;
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    std::string out;
    for (auto& [g, t] : g_threads) {
        uint64_t h = t->held_ns.exchange(0), w = t->wait_ns.exchange(0);
        if (h < span * 0.02 && w < span * 0.02) continue;
#ifdef NEXO_GENERIC
        if (t->exited) continue;
#endif
        std::string name = diagnostic_thread_name(t);
        // actual CPU time the host gave this thread (vs. time it held its emulated core)
        double cpu = 0;
#ifdef __APPLE__
        if (t->mach) {
            thread_basic_info_data_t info;
            mach_msg_type_number_t cnt = THREAD_BASIC_INFO_COUNT;
            if (thread_info(t->mach, THREAD_BASIC_INFO, (thread_info_t)&info, &cnt) == KERN_SUCCESS) {
                uint64_t us = (uint64_t)info.user_time.seconds * 1000000 + info.user_time.microseconds +
                              (uint64_t)info.system_time.seconds * 1000000 + info.system_time.microseconds;
                cpu = 100.0 * (us - t->last_cpu_us) * 1000.0 / span;
                t->last_cpu_us = us;
            }
        }
 #endif
#ifdef __SWITCH__
        if (t->nx != INVALID_HANDLE) {
            u64 ticks = 0;
            if (R_SUCCEEDED(svcGetInfo(&ticks, InfoType_ThreadTickCount, t->nx, UINT64_MAX))) {
                if (t->last_cpu_ticks)
                    cpu = 100.0 * double(ticks - t->last_cpu_ticks) * 1e9 / double(armGetSystemTickFreq()) / span;
                t->last_cpu_ticks = ticks;
            }
        }
#endif
        char buf[192];
        snprintf(buf, sizeof buf, " [%s c%u p%d run %.0f%% cpu %.0f%% wait %.0f%%]", name.empty() ? "main" : name.c_str(), t->core,
                 int(t->prio), 100.0 * h / span, cpu, 100.0 * w / span);
        out += buf;
    }
    LOG("[sched]%s", out.c_str());
}
// for a hang: what every guest thread is doing. Locks are only tried (a hang may hold them), so the
// values can be a little inconsistent; a thread that runs has stale registers in its Cpu.
void dump_state() {
    static const char* kWait[] = {"running", "mutex", "event", "message send", "message receive", "sleep queue",
                                  "join", "rendezvous", "sleep", "service", "entry"};
    std::unique_lock<std::mutex> lk(g_threads_mutex, std::defer_lock);
    for (int i = 0; i < 50 && !lk.try_lock(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(2));
#ifdef NEXO_GENERIC
    if (!lk.owns_lock()) {
        LOG("[watchdog] guest threads unavailable (thread list locked)");
        return;
    }
    LOG("[watchdog] guest threads:");
#else
    LOG("[watchdog] guest threads%s:", lk.owns_lock() ? "" : " (thread list locked: read anyway)");
    auto guest_ok = [](uint32_t a) { return a >= 0x01000000u && a < 0xF0000000u && !(a & 3); };
#endif
    for (auto& [g, t] : g_threads) {
        if (t->exited) continue;
#ifdef NEXO_GENERIC
        // The guest address space is sparse. A frame needs both the back
        // chain and the saved LR, within this stack when its bounds are known.
        const auto guest_ok = [t](uint32_t a) {
            if ((a & 3) || !cafe_sync::mapped(a, 8)) return false;
            return !t->stack_bounds_valid || (a >= t->stack_bottom && uint64_t(a) + 8 <= t->stack_top);
        };
#endif
        std::string name = diagnostic_thread_name(t);
        const Cpu& c = t->cpu;
        char buf[512];
        int n = snprintf(buf, sizeof buf, "[watchdog]   \"%s\" core %u prio %d %s%s, %s", name.empty() ? "main" : name.c_str(),
                         t->core, int(t->prio), t->holds_core ? "holds core " : "no core",
                         t->holds_core ? std::to_string(t->held_core).c_str() : "",
                         t->wst.load() == kParked ? (t->wait_kind < 11 ? kWait[t->wait_kind] : "parked") : "running");
        if (t->wst.load() == kParked && t->wait_obj) n += snprintf(buf + n, sizeof buf - n, " %08X", t->wait_obj);
        n += snprintf(buf + n, sizeof buf - n, "; lr %08X r1 %08X r3 %08X; stack", c.lr, c.r[1], c.r[3]);
        uint32_t sp = c.r[1];
        for (int f = 0; f < 10 && guest_ok(sp) && n < (int)sizeof buf - 12; f++) {
            uint32_t prev = ld32(sp);
            if (!guest_ok(prev) || prev <= sp) break;
            n += snprintf(buf + n, sizeof buf - n, " %08X", ld32(prev + 4));
            sp = prev;
        }
        LOG("%s", buf);
    }
    for (int core = 0; core < 3; core++) {
        CoreSched& k = g_sched[core];
        std::unique_lock<std::mutex> kl(k.m, std::defer_lock);
        bool locked = kl.try_lock();
#ifdef NEXO_GENERIC
        if (!locked) {
            LOG("[watchdog]   core %d: unavailable (core locked)", core);
            continue;
        }
#endif
        std::string owner = "none";
        if (k.owner) {
            owner = diagnostic_thread_name(k.owner);
            if (owner.empty()) owner = "main";
        }
        std::string ready;
        for (HostThread* t : k.ready) {
            std::string nm = diagnostic_thread_name(t);
            ready += " \"" + (nm.empty() ? std::string("main") : nm) + "\"";
        }
        LOG("[watchdog]   core %d: owner \"%s\", waiting:%s%s", core, owner.c_str(), ready.empty() ? " none" : ready.c_str(),
            locked ? "" : " (core locked)");
    }
}
void block_begin() {
    flush_deferred_wakes();  // a thread about to wait may be waiting for what it just sent
    if (g_log_longwait) t_block_start = std::chrono::steady_clock::now();
    if (t_self) core_release(t_self);
}
void block_end() {
    if (g_log_longwait && t_self) {
        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_block_start).count();
        if (sec > 2.0)
            LOG("[longwait] \"%s\" blocked %.1f s (lr %08X)", diagnostic_thread_name(t_self).c_str(), sec,
                t_self->cpu.lr);
    }
    if (t_self) core_acquire(t_self);
}
bool ensure_core() {
    if (!t_self || t_self->holds_core || !g_sched_on) return false;
    core_acquire(t_self);
    return true;
}
void release_core() { if (t_self) core_release(t_self); }
void set_service_core(uint32_t core) { if (t_self) t_self->core = t_self->cpu.core = core; }
}  // namespace threads

static HostThread* host_thread(uint32_t t) {
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    auto it = g_threads.find(t);
    return it == g_threads.end() ? nullptr : it->second;
}


// ---------------------------------------------------------------- save-state freeze
// A save state is taken (or restored) while every guest thread is parked: blocked in an HLE wait
// whose outcome is decided only by HLE objects (re-checked after waking), or idle (service threads).
// A parked thread that wakes while frozen stops at the gate before it consumes anything, so the HLE
// objects and guest memory fully describe where it will continue.
static std::mutex g_frz_m;
static std::condition_variable g_frz_cv;
static bool g_frozen = false;
static HostThread* g_frz_owner = nullptr;
static threads::detail::FreezeOwnership g_freeze_ownership;
static bool g_freeze_success=false;
static thread_local std::vector<threads::detail::FreezeClaim> legacy_freeze_attempts;
static const void* freeze_owner_tag(){return t_self?static_cast<const void*>(t_self):static_cast<const void*>(&t_cpu);}


static void park_gate(HostThread* t) {
    std::unique_lock<std::mutex> l(g_frz_m);
    while (g_frozen && t != g_frz_owner) g_frz_cv.wait(l);
    t->wst.store(kRunning);
}

// wait on a host condition with the core given up; `lk` is held on entry and exit. The predicate is
// re-checked after every wakeup (also after a save state was loaded). False on timeout.
template <class Pred>
static bool park_wait(std::unique_lock<std::mutex>& lk, std::condition_variable& cv, Pred pred, uint8_t kind, uint32_t obj,
                      const std::chrono::steady_clock::time_point* deadline = nullptr, const uint64_t* simulation_deadline = nullptr) {
    HostThread* t = t_self;
    while (!pred()) {
        const bool virtual_wait = simulation_deadline && game_clock::shifted();
        if (virtual_wait ? timebase::simulation_now() >= *simulation_deadline :
            deadline && std::chrono::steady_clock::now() >= *deadline) return false;
        static const char* const kWaitNames[] = {"wait", "wait: mutex", "wait: event", "wait: message send",
                                                 "wait: message receive", "wait: sleep queue", "wait: join", "wait: rendezvous",
                                                 "wait: sleep", "wait: service", "wait: entry"};
        mainprof::Mark main_mark(t ? &t->cpu : nullptr, kind < 11 ? kWaitNames[kind] : "wait");
        if (t) {
            t->wait_kind = kind;
            t->wait_obj = obj;
            t->wst.store(kParked);
        }
        lk.unlock();
        threads::block_begin();
        lk.lock();
        if (deadline) {
            threads::SchedulerTick::TimedWait timed(g_tick);
            if (virtual_wait) {
                const auto now = timebase::simulation_now();
                const unsigned rate = game_clock::rate();
                const auto left = now < *simulation_deadline ? ticks_to_ns(*simulation_deadline - now) / rate : std::chrono::nanoseconds(0);
                // (this fork) at rate 1 the whole wait: a rate change wakes the event (wake_timed_events). The 1 ms
                // slices woke every timed event wait of every thread a thousand times a second whenever the fast
                // forward mod was enabled, used or not
                cv.wait_for(lk, rate > 1 ? std::min(left, std::chrono::nanoseconds(1000000)) : left, pred);
            } else if (simulation_deadline) {
                cv.wait_until(lk, *deadline, [&] { return pred() || game_clock::shifted(); });
            } else cv.wait_until(lk, *deadline, pred);
        } else cv.wait(lk, pred);
        lk.unlock();
        if (t) park_gate(t);
        threads::block_end();
        lk.lock();
    }
    return true;
}

// Return addresses on a host stack: 1 = thread/dispatch glue, >1 = recompiled guest function
// (its address), 0 = any other host code.
static std::mutex g_ra_m;
static std::unordered_map<uintptr_t, uint32_t> g_ra_cache;
static uint32_t classify_ra(uintptr_t ra) {
    std::lock_guard<std::mutex> lk(g_ra_m);
    auto it = g_ra_cache.find(ra);
    if (it != g_ra_cache.end()) return it->second;
    uint32_t v = 0;
 #if !defined(_WIN32) && !defined(__SWITCH__)
    Dl_info di;
    if (dladdr((void*)ra, &di) && di.dli_sname) {
        const char* n = di.dli_sname;
        if (n[0] == '_') n++;
        if (n[0] == 'f' && n[1] == '_' && isxdigit((unsigned char)n[2])) {
            v = (uint32_t)strtoul(n + 2, nullptr, 16);
            if (v < 2) v = 0;
        } else if (!strcmp(n, "ppc_dispatch") || !strcmp(n, "ppc_preempt") || strstr(n, "guest_call") || strstr(n, "thread_main") ||
                   strstr(n, "try_entry_park") || strstr(n, "thread_start")) {
            v = 1;
        }
    }
 #endif
    g_ra_cache[ra] = v;
    return v;
}

// Park at the entry of the guest function being entered, if only recompiled guest code is on the
// host stack (no hook or HLE function with host state of its own): the thread's whole state is then
// its Cpu, guest memory and the call chain.
__attribute__((noinline)) static void try_entry_park(HostThread* t, Cpu* c) {
    int mode = g_entry_parks.load();
    if (!mode || t->service || t->irq_off || t->wst.load() != kRunning) return;
    {
        std::lock_guard<std::mutex> l(g_frz_m);
        if (!g_frozen || t == g_frz_owner) return;
    }
    if (mode == 2 && (!t->has_target || c->r[1] != t->tgt_r1 || c->lr != t->tgt_lr)) return;
#if defined(_WIN32) || defined(__SWITCH__)
    // Entry parking requires host-frame symbol classification; Windows stack unwinding needs
    // a dedicated implementation (Horizon has no dladdr). Ordinary waits remain saveable; never
    // guess a safe frame.
    return;
    uintptr_t hi=0,lo=0;
#elif defined(__APPLE__)
    pthread_t self = pthread_self();
    uintptr_t hi = (uintptr_t)pthread_get_stackaddr_np(self), lo = hi - pthread_get_stacksize_np(self);
#else
    pthread_attr_t attr; pthread_getattr_np(pthread_self(),&attr);
    void* stack; size_t size; pthread_attr_getstack(&attr,&stack,&size);pthread_attr_destroy(&attr);
    uintptr_t lo=(uintptr_t)stack, hi=lo+size;
#endif
    uintptr_t fp = (uintptr_t)__builtin_frame_address(0);
    uint32_t fn = 0;
    for (int depth = 0; fp >= lo && fp < hi; depth++) {
        uintptr_t ra = ((uintptr_t*)fp)[1];
        if (!ra || depth > 8192) break;
        uint32_t k = classify_ra(ra);
        if (k == 0) {
            static const bool dbg = getenv("WWHD_STATE_DEBUG") != nullptr;
            static std::atomic<int> logged{0};
            if (dbg && logged++ < 20) {
#if defined(_WIN32) || defined(__SWITCH__)
                const char* n = "?";
#else
                Dl_info di;
                const char* n = dladdr((void*)ra, &di) && di.dli_sname ? di.dli_sname : "?";
#endif
                LOG("[savestate] %s: no entry park, host frame %s (depth %d)", threads::thread_name(t).c_str(), n, depth);
            }
            return;
        }
        if (k > 1 && !fn) fn = k;  // innermost guest function: the one being entered
        uintptr_t next = ((uintptr_t*)fp)[0];
        if (next <= fp) break;
        fp = next;
    }
    if (!fn || (mode == 2 && fn != t->tgt_fn)) return;
    t->wait_kind = W_ENTRY;
    t->wait_obj = fn;
    bool held = t->holds_core;
    if (held) core_release(t);
    t->wst.store(kParked);
    park_gate(t);
    if (held) core_acquire(t);
}

namespace threads {
void park_sleep_until(std::chrono::steady_clock::time_point tp, bool precise,
                      void (*before_resume)()) {
    HostThread* t = t_self;
    if (t) {
        t->wait_kind = W_SLEEP;
        t->wait_obj = 0;
        t->wst.store(kParked);
    }
    block_begin();
    {
        SchedulerTick::TimedWait timed(g_tick);
        if (precise) {
            // macOS sleep timers can resume about 1 ms after the requested vsync, so the last part is
            // spun with the guest core released. The spin window follows the measured lateness: the
            // largest of the last 120 wakes plus a margin, 0.5..2 ms; a wake past the deadline goes
            // straight back to 2 ms. (A fixed 2 ms window spun ~1.5 ms per vsync, 15% of Vulkan's CPU.)
            // WWHD_VSYNC_SPIN_US=n fixes the window at n microseconds.
            using us = std::chrono::microseconds;
            static const long fixedUs = getenv("WWHD_VSYNC_SPIN_US") ? atol(getenv("WWHD_VSYNC_SPIN_US")) : -1;
            static thread_local us window{fixedUs >= 0 ? fixedUs : 2000}, peak{0};
            static thread_local int wakes = 0;
            const auto sleepDeadline = tp - window;
            if (std::chrono::steady_clock::now() < sleepDeadline) {
                host::sleep_until(sleepDeadline);
                const auto woke = std::chrono::steady_clock::now();
                peak = std::max(peak, std::chrono::duration_cast<us>(woke - sleepDeadline));
                if (fixedUs < 0 && (woke >= tp || ++wakes == 120)) {
                    window = woke >= tp ? us{2000} : std::clamp(peak + us{250}, us{500}, us{2000});
                    peak = us{0};
                    wakes = 0;
                }
            }
            while (std::chrono::steady_clock::now() < tp) {}
        } else {
            host::sleep_until(tp);
        }
    }
    if (t) park_gate(t);
    // The freeze gate marks the thread busy before host-only completion work.
    // Keep its guest core released until that work finishes; never call guest code.
    if (before_resume) before_resume();
    block_end();
}
void service_begin() {
    if (!t_self) return;
    park_gate(t_self);  // waits while frozen; marks the thread busy
}
void service_end() {
    if (!t_self) return;
#ifdef NEXO_GENERIC
    // A callback that exits early cannot leave an idle service owning
    // the global scheduler or carry masked interrupts into the next job.
    if (t_self->service) {
        cafe_scheduler::release(t_self);
        t_self->schedulerDepth = 0;
        t_self->irq_off = 0;
    }
#endif
    t_self->wait_kind = W_SERVICE;
    t_self->wst.store(kParked);
}
}  // namespace threads

std::atomic<const char*> g_main_hle{nullptr};
std::atomic<bool> g_main_sampler_on{getenv("WWHD_MAIN_SAMPLER") && *getenv("WWHD_MAIN_SAMPLER") != '0'};
static std::atomic<bool> g_sched_stats{getenv("WWHD_SCHED_STATS") && atoi(getenv("WWHD_SCHED_STATS")) == 2};
static std::atomic<bool> g_sampler_started{false};
thread_local bool t_is_main_thread = false;

// What the main thread's sends cost (WWHD_MAIN_SAMPLER logs it every 5 s): the clock is read only on
// the slow paths (lock taken, queue full, receiver woken at once).
struct SendStats {
    std::atomic<uint64_t> sends{0}, contended{0}, contendedNs{0}, full{0}, fullNs{0}, wakes{0}, wakeNs{0},
        deferred{0}, dropped{0};
};
static SendStats g_send_stats;
static inline uint64_t mono_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void add_stat(std::atomic<uint64_t>& a, uint64_t v) { a.fetch_add(v, std::memory_order_relaxed); }

// Main-thread sampler: 1,000 times a second, which runtime function the game's main thread is in
// (HleMark); every 5 s the shares of wall time, waits that keep its emulated core included.
static void hle_sampler_thread() {
    host::set_thread_name("main sampler");
    host::raise_thread_priority();
    std::unordered_map<const char*, uint32_t> counts;
    uint32_t total = 0;
    auto next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!g_main_sampler_on.load(std::memory_order_relaxed)) {  // (switched off in the menu: idle until on again)
            counts.clear();
            total = 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            continue;
        }
        const char* name = g_main_hle.load(std::memory_order_relaxed);
        total++;
        if (name) counts[name]++;
        if (std::chrono::steady_clock::now() < next) continue;
        next += std::chrono::seconds(5);
        std::vector<std::pair<uint32_t, const char*>> top;
        uint32_t inside = 0;
        for (auto& [n, k] : counts) {
            top.push_back({k, n});
            inside += k;
        }
        std::sort(top.rbegin(), top.rend());
        std::string out;
        for (size_t i = 0; i < top.size() && i < 8; i++) {
            char item[96];
            snprintf(item, sizeof item, "%s%s %.1f%%", i ? ", " : "", top[i].second, 100.0 * top[i].first / total);
            out += item;
        }
        LOG("[main] in runtime calls %.1f%% of the time: %s", total ? 100.0 * inside / total : 0.0, out.c_str());
        auto take = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
        auto& s = g_send_stats;
        const uint64_t sends = take(s.sends), contended = take(s.contended), contendedNs = take(s.contendedNs),
                       full = take(s.full), fullNs = take(s.fullNs), wakes = take(s.wakes), wakeNs = take(s.wakeNs),
                       deferred = take(s.deferred), dropped = take(s.dropped);
        LOG("[main] OSSendMessage per second: %.0f sends; queue lock taken %.0f (%.1f ms), queue full: waited %.0f "
            "(%.1f ms), not sent %.0f; receiver woken at once %.0f (%.1f ms), wakes deferred %.0f", sends / 5.0,
            contended / 5.0, contendedNs / 5e6, full / 5.0, fullNs / 5e6, dropped / 5.0, wakes / 5.0, wakeNs / 5e6,
            deferred / 5.0);
        counts.clear();
        total = 0;
    }
}

namespace threads {
void set_main_sampler(bool on) {
    if (g_main_sampler_on.exchange(on) == on) return;
    LOG("[main] runtime-call sampler %s (WWHD_MAIN_SAMPLER; menu)", on ? "on" : "off");
    if (on && !g_sampler_started.exchange(true)) host::start_thread(hle_sampler_thread, 256 << 10);
}
bool main_sampler() { return g_main_sampler_on.load(std::memory_order_relaxed); }
void set_sched_stats(bool on) {
    if (g_sched_stats.exchange(on) == on) return;
    LOG("[sched] per-thread core use every 5 s %s (WWHD_SCHED_STATS=2; menu)", on ? "on" : "off");
    if (on) report_sched();  // (starts the measuring span: the first report covers the next 5 s)
}
bool sched_stats() { return g_sched_stats.load(std::memory_order_relaxed); }

}  // namespace threads

#ifdef __SWITCH__
// guest threads (by name) that run above the render thread on the host like the audio threads:
// WWHD_BOOST_THREADS, comma-separated, default "update_ubo"; empty turns it off
static bool boosted_thread(const std::string& name) {
    static const std::vector<std::string> names = [] {
        const char* e = getenv("WWHD_BOOST_THREADS");
        std::string list = e ? e : "update_ubo";
        std::vector<std::string> out;
        for (size_t start = 0; start <= list.size();) {
            size_t end = list.find(',', start);
            if (end == std::string::npos) end = list.size();
            if (end > start) out.push_back(list.substr(start, end - start));
            start = end + 1;
        }
        return out;
    }();
    return !name.empty() && std::find(names.begin(), names.end(), name) != names.end();
}
#endif

static void* thread_main(void* p) {
    HostThread* ht = (HostThread*)p;
    t_self = ht;
    t_cpu = &ht->cpu;
    t_is_main_thread = ht->is_main;
    ht->cpu.main_thread = ht->is_main;
    if (ht->is_main && g_main_sampler_on.load() && !g_sampler_started.exchange(true))
        host::start_thread(hle_sampler_thread, 256 << 10);
    std::string name = diagnostic_thread_name(ht);
    host::set_thread_name(name.empty() ? "guest" : name.c_str());
    host::place_thread(ht->core);
#ifdef __SWITCH__
    // the game's audio threads (guest priority <= 8: JASThread 2-3, nw::snd 3-4) run above the
    // render and GL threads on the host: they are light and mostly wait for messages, and when the
    // render thread delayed them, the sound thread's queue filled and the main thread (~800 sends a
    // frame) waited for room (WWHD_CORE_LAYOUT)
    // The same for the threads the main thread hands work to (boosted_thread): "update_ubo" takes
    // ~17,000 uniform-buffer jobs a second from it through a 32-message queue. At the guest threads'
    // host priority the render and GL threads preempted it, also while it held the queue's lock (the
    // main thread then waited with its core: OSSendMessage 12-23% of its time), and when the queue
    // was full the main thread ran the job itself.
    if (host::core_layout_on() && (ht->prio <= 8 || boosted_thread(name))) {
        svcSetThreadPriority(threadGetCurHandle(), 0x2B);
        if (ht->prio > 8) LOG("[thread] \"%s\" runs above the render thread (WWHD_BOOST_THREADS)", name.c_str());
    }
#endif
    {
        // the game's main thread (the first, unnamed one) builds every frame's GX2 commands
        static std::atomic<bool> hinted{false};
        if (name.empty() && !hinted.exchange(true)) {
            perf_hint::add_current_thread();
            thread_sampler::add_current_thread("game");
#ifdef __SWITCH__
            thread_sampler::set_guest_stack(&ht->cpu.r[1]);
#endif
        }
    }
#ifdef __SWITCH__
    // (this fork) the threads the main thread hands work to ("update_ubo") in the profiles too
    if (boosted_thread(name)) {
        thread_sampler::add_current_thread(name.c_str());
        thread_sampler::set_guest_stack(&ht->cpu.r[1]);
    }
#endif
#ifdef __APPLE__
    ht->mach = pthread_mach_thread_np(pthread_self());
#endif
#ifdef __SWITCH__
    ht->nx = threadGetCurHandle();
#endif

    // keep guest threads on performance cores (see host::boost_thread_priority): the default QoS
    // let macOS park them on efficiency cores, which showed up as the main thread holding its core
    // without getting CPU time
    host::boost_thread_priority();
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
    auto ticket = worker_stacks::identity(ht);
    if (!ticket.entry)
#endif
    {
        LOG("[thread] start \"%s\" core %d prio %d affinity %X", name.c_str(), ht->core, (int)ld32(ht->guest + osthread::kBasePrio),
            ld32(ht->guest + osthread::kAffinity));
    }
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
    for (;;) {
#endif
    uint32_t rv = 0;
    // A thread resumed while another owner holds an authenticated freeze must
    // not execute its first guest instruction before passing the same gate.
    ht->wst.store(kParked);
    park_gate(ht);
    core_acquire(ht);
#ifdef NEXO_GENERIC
    const uint32_t entry_sp = ht->cpu.r[1];
#endif
    try {
#ifdef NEXO_GENERIC
        if (ht->pending_preinit) {
            // Same thread identity, emulated core and ABI as the program entry.
            // No host or heap lock may be held across the guest call.
            cafe_startup::run(ht->pending_preinit,
                [] { return mem::runtime_alloc(12, 4); },
                [](uint32_t p, uint32_t value) { st32(p, value); },
                [ht](uint32_t fn, uint32_t one, uint32_t fg, uint32_t two) {
                    LOG("[startup] __preinit_user begin %08X", fn);
                    guest_call(&ht->cpu, fn, {one, fg, two});
                },
                [](uint32_t p) { return ld32(p); });
            LOG("[startup] __preinit_user complete");
        }
#endif
        rv = guest_call(&ht->cpu, ht->entry, {ht->argc, ht->argv});
    } catch (const GuestExit& e) {
        rv = e.value;
#ifdef NEXO_GENERIC
        // Explicit OSExitThread bypassed guest_call's ordinary stack unwind.
        ht->cpu.r[1] = entry_sp;
#endif
    }
#ifdef NEXO_GENERIC
    // Both guest returns and OSExitThread run cleanup on the exiting
    // thread, before releasing the guest core or waking joiners. No
    // registry or thread lock can be held across the guest call.
    uint32_t cleanup = 0;
    {
        std::lock_guard<std::mutex> lk(ht->m);
        cleanup = ld32(ht->guest + osthread::kCleanup);
        if (cleanup) ht->cleaning.store(true);
    }
    if (cleanup && !(cleanup & 3) && dispatch::lookup(cleanup)) {
        try {
            guest_call(&ht->cpu, cleanup, {ht->guest, ld32(ht->guest + osthread::kStackEnd)});
        } catch (const GuestExit&) {
            // Exiting again from cleanup must not recurse or lose the original result.
            ht->cpu.r[1] = entry_sp;
        }
    }
    cafe_tls::release(&ht->cpu);
    cafe_owned::release(ht);
    cafe_scheduler::release(ht);
#endif
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
    // A worker can take another guest entry without a pthread exit.
    cafe_coroutine::reset();
#endif
    core_release(ht);
    {
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
        std::unique_lock<std::mutex> lk(ht->m);
#else
        std::lock_guard<std::mutex> lk(ht->m);
#endif
        ht->exit_value = rv;
#ifdef NEXO_GENERIC
        ht->cleaning.store(false);
#endif
        st32(ht->guest + osthread::kExitValue, rv);
#ifdef NEXO_GENERIC
        st8(ht->guest + osthread::kState, ht->detached ? osthread::NONE : osthread::MORIBUND);
        if (ht->detached) cafe_deallocation::enqueue(ht);
#else
        st8(ht->guest + osthread::kState, osthread::MORIBUND);
#endif
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
        if (ticket.entry && worker_stacks::reserve_idle(ht)) {
            if (worker_stacks::await_job(ht, ticket, lk)) continue;
            // A replacement may already be running. Never publish another
            // exit or read its CPU, guest memory or pthread handle.
            worker_stacks::retire();
            return nullptr;
        }
        if (!ht->is_main) worker_stacks::retire();
#endif
        // Publish quiescence only after the final guest-memory writes.
        ht->exited.store(true, std::memory_order_release);
    }
    ht->cv.notify_all();
    TRACE("[thread] %s exited with %08X", name.c_str(), rv);
    return nullptr;
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
    }
#endif
}

#ifdef _WIN32
static DWORD WINAPI windows_thread_main(void* p) { thread_main(p); return 0; }
#endif
static bool start_host_thread(HostThread* ht) {
#ifdef _WIN32
    ht->pt=CreateThread(nullptr,64<<20,windows_thread_main,ht,STACK_SIZE_PARAM_IS_A_RESERVATION,nullptr);
#ifdef NEXO_GENERIC
    if (!ht->pt && !ht->is_main) return false;
#endif
    if(!ht->pt)fatal("cannot create guest thread (error=%lu)",GetLastError());
#ifdef NEXO_GENERIC
    if (!ht->is_main) { CloseHandle(ht->pt); ht->pt = nullptr; }
#endif
#else
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
    // Recycle stacks even if workers turn over faster than a scheduler tick.
    worker_stacks::reap();
#endif
    pthread_attr_t attr;
    pthread_attr_init(&attr);
#ifdef __SWITCH__
    // Horizon commits thread stacks: 64 MiB each would exhaust the console's memory
    pthread_attr_setstacksize(&attr, 16 << 20);
#else
    pthread_attr_setstacksize(&attr, 64 << 20);  // deep guest call chains recurse on the host stack
#endif
    const int rc = pthread_create(&ht->pt, &attr, thread_main, ht);
    pthread_attr_destroy(&attr);
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
    if (rc && !ht->is_main) worker_stacks::failed(rc);
#endif
#ifdef NEXO_GENERIC
    if (rc && !ht->is_main) return false;
#endif
    // (this fork) a failed create left ht->pt unset: run_main's join then read a null thread (a data abort at start)
    if (rc) fatal("cannot create guest thread (error=%d: %s)", rc, strerror(rc));
#if defined(NEXO_GENERIC) && !defined(__SWITCH__)
    // Only run_main joins a real host thread. OSJoinThread waits on ht->cv.
    if (!ht->is_main) pthread_detach(ht->pt);
#endif
#endif
    return true;
}

static void init_cpu(Cpu& c, uint32_t stack_top) {
    memset(&c, 0, sizeof(c));
    c.r[1] = (stack_top - 0x20) & ~0xFu;
    c.r[2] = g_sda2_base;
    c.r[13] = g_sda_base;
    // coreinit defaults for new threads: GQR2-5 quantize as u8, u16, s8, s16; FPSCR.NI set
    c.gqr[2] = 0x40004;
    c.gqr[3] = 0x50005;
    c.gqr[4] = 0x60006;
    c.gqr[5] = 0x70007;
    c.fpscr = 4;
}

static HostThread* create_thread(uint32_t t, uint32_t entry, uint32_t argc, uint32_t argv, uint32_t stack_top,
                                 uint32_t stack_size, int prio, uint32_t attr, bool service = false,
                                 uint32_t type = 2) {
    // Protect both the guest OSThread and the registry publication. A second
    // creator must not clear a live worker's stack bounds or cleanup callback.
    std::unique_lock<std::mutex> registry(g_threads_mutex);
#ifdef NEXO_GENERIC
    std::unique_lock<std::mutex> previous;
    if (auto it = g_threads.find(t); it != g_threads.end()) {
        auto* old = it->second;
        if (!old->exited.load(std::memory_order_acquire)) return nullptr;
        registry.unlock();
        previous = std::unique_lock<std::mutex>(old->m, std::defer_lock);
        std::lock(registry, previous);
        // A joiner may already have the old host pointer. Invalidate its
        // run before overwriting the guest bytes, even at the same address.
        auto current = g_threads.find(t);
        if (current == g_threads.end() || current->second != old || !old->exited.load() ||
            old->service || old->is_main || old->deallocating) return nullptr;
        old->initialized = false;
        old->joined = true;
        ++old->run_id;
#ifdef __SWITCH__
        // Retire a cached worker immediately instead of retaining a 16 MiB
        // stack for an OSThread that cannot claim this ticket any more.
        old->idle_worker = nullptr;
#endif
        old->cv.notify_all();
    }
#endif
    auto* ht = new HostThread();
    ht->guest = t;ht->service=service;
    const uint64_t bottom=uint64_t(stack_top)-stack_size;
    const bool mem2=stack_size&&bottom>=mem::kMem2Start&&stack_top<=mem::kMem2End;
    const bool runtime=stack_size&&bottom>=mem::kRuntimeStart&&stack_top<=mem::kHostStart;
    if((mem2||runtime)&&bottom<stack_top){
        ht->stack_bottom=uint32_t(bottom);
        ht->stack_top=stack_top;
        ht->stack_bounds_valid=true;
    }
    ht->entry = entry;
    ht->argc = argc;
    ht->argv = argv;
#ifdef NEXO_GENERIC
    if (!(attr & 7)) attr |= 1u << (t_self ? t_self->core : 1);
#endif
    memset(mem::ptr(t), 0, osthread::kSize);
    st32(t + 0, 0x4F53436F);  // "OSContxt" tag
    st32(t + 4, 0x6E747874);
    st8(t + osthread::kState, osthread::READY);
    st8(t + osthread::kAttr, attr);
    st16(t + osthread::kId, g_next_id++);
    st32(t + osthread::kSuspend, 1);
    st32(t + osthread::kEffPrio, prio);
    st32(t + osthread::kBasePrio, prio);
    st32(t + osthread::kStackBase, stack_top);
    st32(t + osthread::kStackEnd, stack_top - stack_size);
    st32(t + osthread::kEntry, entry);
    st32(t + osthread::kAffinity, attr & 7);
    init_cpu(ht->cpu, stack_top);
    ht->cpu.thread = ht;
    ht->core = core_from_affinity(attr, t_self ? t_self->core : 1);
    ht->cpu.core = ht->core;
    ht->prio = prio;
#ifdef NEXO_GENERIC
    // Keep OSGetThreadPriority in 0..31. Cafe ranks driver, I/O and
    // application threads in separate bands, each with 32 priorities.
    st32(t + 0x5bc, type);
    st32(t + 0x0c, ht->cpu.r[1]);
    ht->priority_band = 32 * (int(type) - 2);
    ht->prio = prio + ht->priority_band;
    ht->detached = (attr & 8) != 0;
    if (!entry && !service) {
        // A null entry creates a reusable OSThread, with no pending first job.
        ht->suspend = 0;
        ht->exited = true;
        st8(t + osthread::kState, osthread::NONE);
        st32(t + osthread::kSuspend, 0);
    }
#endif
    // Publish normal construction before insertion. Service initialization
    // continues in make_service_cpu and remains visibly incomplete meanwhile.
    ht->initialized.store(!service, std::memory_order_release);
    g_threads[t] = ht;
    return ht;
}

static void thread_dump_loop(int secs);
namespace threads {
void init(const LoadedModule& m) {
    g_sda_base = m.sda_base;
    g_sda2_base = m.sda2_base;
    // debug: WWHD_THREAD_DUMP=s logs every guest thread's state (running/parked, wait object, lr) every s seconds
    if (const char* e = getenv("WWHD_THREAD_DUMP")) {
        int s = atoi(e);
        std::thread([s] { thread_dump_loop(s); }).detach();
    }
}

void run_main(const LoadedModule& m, int argc, uint32_t argv) {
    uint32_t stack_size = std::max<uint32_t>(m.stack_size, 0x100000);
    uint32_t stack = mem::runtime_alloc(stack_size, 0x100);
    uint32_t t = mem::runtime_alloc(osthread::kSize, 8);
    HostThread* ht = create_thread(t, m.entry, argc, argv, stack + stack_size, stack_size, 16, 0x2 /* core 1 */);
    if (!ht) fatal("Cannot initialize the main thread");
    ht->is_main = true;
    mem::write_cstr(mem::runtime_alloc(16), "{ Main thread }", 16);
#ifdef NEXO_GENERIC
    ht->pending_preinit = m.preinit_user;
#endif
    ht->suspend = 0;
    ht->started = true;
    start_host_thread(ht);
#ifdef _WIN32
    WaitForSingleObject(ht->pt,INFINITE); CloseHandle(ht->pt); ht->pt=nullptr;
#else
    pthread_join(ht->pt, nullptr);
#endif
}

Cpu* make_service_cpu(const char* name, uint32_t stack_size) {
    // host-only memory: service threads start at different times in different sessions
    uint32_t stack = mem::host_alloc(stack_size, 0x100);
    uint32_t t = mem::host_alloc(osthread::kSize, 8);
    HostThread* ht = create_thread(t, 0, 0, 0, stack + stack_size, stack_size, 0, 0x7, true);
    if (!ht) fatal("Cannot initialize a service thread");
    ht->prio = -65;  // interrupt-like: preempts all three guest priority bands
    uint32_t nm = mem::host_alloc((uint32_t)strlen(name) + 1);
    mem::write_cstr(nm, name, (uint32_t)strlen(name) + 1);
    st32(t + osthread::kName, nm);
    t_self = ht;
    t_cpu = &ht->cpu;
    ht->wait_kind = W_SERVICE;
    ht->wst.store(kParked);  // idle until service_begin
    ht->started.store(true, std::memory_order_relaxed);
    ht->initialized.store(true, std::memory_order_release);
    host::boost_thread_priority();
    return &ht->cpu;
}
}  // namespace threads

// ---------------------------------------------------------------- thread API
HLE(coreinit, OSCreateThread) {
    uint32_t t = arg(c, 0), entry = arg(c, 1), argc = arg(c, 2), argv = arg(c, 3), stack = arg(c, 4),
             stack_size = arg(c, 5), prio = arg(c, 6), attr = arg(c, 7);
    TRACE("[thread] OSCreateThread(%08X, entry=%08X, stack=%08X+%X, prio=%d, attr=%X)", t, entry, stack, stack_size,
          prio, attr);
#ifdef NEXO_GENERIC
    if ((t & 3) || !cafe_sync::mapped(t, osthread::kSize) || stack_size < 0x70 || stack_size > stack ||
        !cafe_sync::mapped(stack - stack_size, stack_size) || (entry & 3)) {
        ret(c, 0);
        return;
    }
#endif
    ret(c, create_thread(t, entry, argc, argv, stack, stack_size, (int)prio, attr) != nullptr);
}

#ifdef NEXO_GENERIC
static void create_typed_thread(Cpu* c, bool driver_allowed) {
    // The ninth 32-bit argument follows the PPC stack linkage area.
    const auto sp = c->r[1], t = arg(c, 0), entry = arg(c, 1);
    const auto top = arg(c, 4), size = arg(c, 5), priority = arg(c, 6);
    if ((sp & 3) || !cafe_sync::mapped(sp, 12)) return ret(c, 0);
    const auto type = ld32(sp + 8);
    if (type > 2 || (!type && !driver_allowed) || priority > 31 ||
        (t & 3) || !cafe_sync::mapped(t, osthread::kSize) || (entry & 3) ||
        size < 0x70 || size > top || !cafe_sync::mapped(top - size, size)) return ret(c, 0);
    ret(c, create_thread(t, entry, arg(c, 2), arg(c, 3), top, size, int(priority), arg(c, 7), false, type) != nullptr);
}
HLE(coreinit, OSCreateThreadType) { create_typed_thread(c, false); }
HLE(coreinit, __OSCreateThreadType) { create_typed_thread(c, true); }
HLE(coreinit, OSGetUserStackPointer) {
    const auto p = arg(c, 0);
    auto* thread = host_thread(p);
    if (!thread || !cafe_sync::mapped(p, osthread::kSize)) return ret(c, 0);
    std::lock_guard<std::mutex> hold(thread->m);
    if (thread->exited.load() || thread->suspend <= 0) return ret(c, 0);
    const auto user = ld32(p + 0x5c8);
    if (user) return ret(c,user);
    ret(c, !thread->started.load() || thread->parked_for_suspend ? ld32(p+0x0c) : 0);
}
#endif

static void resume_thread(Cpu* c, bool all) {
    HostThread* ht = host_thread(arg(c, 0));
    if (!ht) { ret(c, 0); return; }
    int prev;
    bool start = false;
    {
        std::unique_lock<std::mutex> lk(ht->m);
        prev = ht->suspend;
#ifdef NEXO_GENERIC
        if (ht->exited.load() || ht->service) { ret(c, 0); return; }
#endif
        if (ht->suspend > 0 && (ht->suspend = all ? 0 : ht->suspend - 1) == 0 && !ht->started) {
            ht->started = true;
            start = true;
        }
#ifdef NEXO_GENERIC
        if (!ht->suspend) ht->suspendRequested.store(false, std::memory_order_release);
#endif
        st32(ht->guest + osthread::kSuspend, ht->suspend);
#ifdef NEXO_GENERIC
        // The retiring worker publishes its exit under m. Keep the same lock
        // until its host handle is detached, even for an instant-return job.
        if (start && !start_host_thread(ht)) {
            ht->started = false;
            ht->suspend = prev;
            st32(ht->guest + osthread::kSuspend, prev);
#ifdef __SWITCH__
            lk.unlock();
            if(worker_stacks::retry_ms){
                threads::park_sleep_until(std::chrono::steady_clock::now()+std::chrono::milliseconds(worker_stacks::retry_ms));
                worker_stacks::reap();
            }
#endif
            ret(c, 0);
            return;
        }
#endif
    }
#ifndef NEXO_GENERIC
    if (start) start_host_thread(ht);
#endif
    ht->cv.notify_all();
    ret(c, prev);
}

HLE(coreinit, OSResumeThread) { resume_thread(c, false); }
#ifdef NEXO_GENERIC
HLE(coreinit, OSContinueThread) { resume_thread(c, true); }
#endif
HLE(coreinit, OSExitThread) {
    throw GuestExit{arg(c, 0)};
}

HLE(coreinit, OSJoinThread) {
    HostThread* ht = host_thread(arg(c, 0));
    if (!ht) { ret(c, 0); return; }
    {
        std::unique_lock<std::mutex> lk(ht->m);
#ifdef NEXO_GENERIC
        if (ht == t_self || ht->service || ht->detached || ht->joined || !ht->entry ||
            (arg(c, 1) && !cafe_sync::mapped(arg(c, 1), 4))) { ret(c, 0); return; }
        const auto id = ht->run_id;
        park_wait(lk, ht->cv, [&] { return ht->exited.load() || ht->detached || ht->run_id != id; }, W_JOIN, arg(c, 0));
        if (ht->detached || ht->joined || ht->run_id != id) { ret(c, 0); return; }
        ht->joined = true;
        st8(ht->guest + osthread::kState, osthread::NONE);
        cafe_deallocation::enqueue(ht);
#else
        park_wait(lk, ht->cv, [&] { return ht->exited.load(); }, W_JOIN, arg(c, 0));
#endif
        if (arg(c, 1)) st32(arg(c, 1), ht->exit_value);
    }
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
    worker_stacks::reap();
#endif
    ret(c, 1);
}

HLE(coreinit, OSGetCurrentThread) { ret(c, threads::current_thread()); }
HLE(coreinit, OSGetCoreId) { ret(c, t_self ? t_self->core : 1); }
HLE(coreinit, OSYieldThread) {
    // let other ready threads of the same (or higher) priority on this core run
    BlockingScope b;
    std::this_thread::yield();
}
HLE(coreinit, OSSleepTicks) {
    threads::park_sleep_until(std::chrono::steady_clock::now() + ticks_to_ns(arg64(c, 3)));
}
HLE(coreinit, OSSetThreadName) {
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(arg(c, 0), osthread::kSize) ||
        (arg(c, 1) && !cafe_sync::mapped(arg(c, 1), 1))) return;
#endif
    st32(arg(c, 0) + osthread::kName, arg(c, 1));
}
HLE(coreinit, OSSetThreadAffinity) {
#ifdef NEXO_GENERIC
    const uint32_t t = arg(c, 0), mask = arg(c, 1);
    if (!cafe_sync::mapped(t, osthread::kSize) || !mask || mask > 7) { ret(c, 0); return; }
    st8(t + osthread::kAttr, (ld8(t + osthread::kAttr) & ~7u) | mask);
#endif
    st32(arg(c, 0) + osthread::kAffinity, arg(c, 1));
    if (HostThread* ht = host_thread(arg(c, 0))) {
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
        std::lock_guard<std::mutex> lock(ht->m);  // serialize with worker identity checks
#endif
        ht->core = core_from_affinity(arg(c, 1), ht->core);  // applies at next schedule
    }
    ret(c, 1);
}
HLE(coreinit, OSGetThreadPriority) { ret(c, ld32(arg(c, 0) + osthread::kBasePrio)); }
// The sixteen per-thread words end just before the type field. Reject
// invalid keys before multiplying, so they cannot wrap to an unrelated slot.
HLE(coreinit, OSSetThreadSpecific) {
    if (t_self && arg(c, 0) < 16) st32(t_self->guest + osthread::kSpecific + 4 * arg(c, 0), arg(c, 1));
}
HLE(coreinit, OSGetThreadSpecific) {
    ret(c, t_self && arg(c, 0) < 16 ? ld32(t_self->guest + osthread::kSpecific + 4 * arg(c, 0)) : 0);
}
HLE(coreinit, OSBlockThreadsOnExit) {}
#ifndef NEXO_GENERIC
HLE(coreinit, OSSetExceptionCallback) { ret(c, 0); }
#endif
// interrupts off = no rescheduling on this core
HLE(coreinit, OSDisableInterrupts) {
    int prev = t_self ? (t_self->irq_off ? 0 : 1) : 1;
    if (t_self) t_self->irq_off = 1;
    ret(c, prev);
}
HLE(coreinit, OSRestoreInterrupts) {
    int prev = t_self ? (t_self->irq_off ? 0 : 1) : 1;
    if (t_self && arg(c, 0)) {
        t_self->irq_off = 0;
        if (t_self->holds_core && t_self->cpu.preempt) ppc_preempt(c);
    }
    ret(c, prev);
}
HLE(coreinit, OSMemoryBarrier) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }


// ---------------------------------------------------------------- host objects
template <typename T>
struct ObjTable {
    std::mutex m;
    std::unordered_map<uint32_t, T*> map;  // objects are never deleted (waiters may hold them)
    // Lookups go through a lock-free cache first. The table's mutex was shared by every mutex,
    // event and message-queue call of every guest thread: when a thread holding it (often an audio
    // thread on host core 0 or 2) was preempted by the render or GL thread, the game's main thread
    // waited for it while keeping its core (OSSendMessage took 17-19% of its time in busy views).
    // Entries are only added (an object is never freed), so a reader can follow a slot without a lock.
    static constexpr uint32_t kSlots = 8192, kProbes = 32;
    struct Slot {
        std::atomic<uint32_t> key{0};
        std::atomic<T*> val{nullptr};
    };
    Slot slots[kSlots];
    static uint32_t hash(uint32_t addr) { return (addr * 0x9E3779B1u) >> 19; }  // 13 bits
    T* get(uint32_t addr) {
        if (addr) {
            for (uint32_t i = 0, h = hash(addr); i < kProbes; i++) {
                Slot& sl = slots[(h + i) & (kSlots - 1)];
                uint32_t k = sl.key.load(std::memory_order_acquire);
                if (k == addr) return sl.val.load(std::memory_order_acquire);
                if (!k) break;
            }
        }
        std::lock_guard<std::mutex> lk(m);
        T*& p = map[addr];
        if (!p) p = new T();
        cache(addr, p);
        return p;
    }
    void cache(uint32_t addr, T* p) {  // m held
        if (!addr) return;
        for (uint32_t i = 0, h = hash(addr); i < kProbes; i++) {
            Slot& sl = slots[(h + i) & (kSlots - 1)];
            uint32_t k = sl.key.load(std::memory_order_relaxed);
            if (k == addr || !k) {
                sl.val.store(p, std::memory_order_release);
                if (!k) sl.key.store(addr, std::memory_order_release);
                return;
            }
        }
    }
    void reset(uint32_t addr) {
        std::lock_guard<std::mutex> lk(m);
        T*& p = map[addr];
        p = new T();  // the old object stays allocated: a lock-free reader may still hold it
        cache(addr, p);
    }
};

// OSMutex: recursive, owned by a thread
static ObjTable<HMutex> g_mutexes;

static inline const void* mutex_self(const Cpu* c) { return c->thread ? c->thread : (const void*)c; }

// Some middleware checks the recursion count directly before calling OSUnlockMutex.
// Keep these fields current while holding mx->m. Private C library locks have only
// an opaque handle (sometimes a synthetic address) and no guest OSMutex storage.
static inline void mutex_publish(uint32_t addr, const HMutex& mx) {
#ifdef NEXO_GENERIC
    if (!addr || !cafe_sync::mapped(addr, 0x2C)) return;
    st32(addr + 0x1C, mx.count ? threads::current_thread() : 0);
    st32(addr + 0x20, uint32_t(mx.count));
#endif
}

static void mutex_lock(Cpu* c, uint32_t addr, bool guest = false, int depth = 1) {
    HMutex* mx = g_mutexes.get(addr);
    const void* self = mutex_self(c);
    std::unique_lock<std::mutex> lk(mx->m);
    if (mx->owner && mx->owner != self) {
        mx->waiters++;
        park_wait(lk, mx->cv, [&] { return mx->owner == nullptr; }, W_MUTEX, addr);
        mx->waiters--;
    }
#ifdef NEXO_GENERIC
    cafe_owned::acquired(mx, self, guest ? addr : 0);
#endif
    mx->owner = self;
    mx->count += depth;
    if (guest) mutex_publish(addr, *mx);
}
static bool mutex_trylock(Cpu* c, uint32_t addr, bool guest = false) {
    HMutex* mx = g_mutexes.get(addr);
    const void* self = mutex_self(c);
    std::lock_guard<std::mutex> lk(mx->m);
    if (mx->owner && mx->owner != self) return false;
#ifdef NEXO_GENERIC
    cafe_owned::acquired(mx, self, guest ? addr : 0);
#endif
    mx->owner = self;
    ++mx->count;
    if (guest) mutex_publish(addr, *mx);
    return true;
}
static void mutex_unlock(uint32_t addr, Cpu* guest = nullptr) {
    HMutex* mx = g_mutexes.get(addr);
    bool wake;
    {
        std::lock_guard<std::mutex> lk(mx->m);
#ifdef NEXO_GENERIC
        if (guest && mx->owner != mutex_self(guest)) return;
#endif
        if (mx->count > 0) --mx->count;
        if (guest) mutex_publish(addr, *mx);
        if (mx->count) return;
#ifdef NEXO_GENERIC
        cafe_owned::forget(mx);
#endif
        mx->owner = nullptr;
        wake = mx->waiters != 0;
    }
    if (wake) mx->cv.notify_one();
}

// Reinitialize in place so already parked threads keep their wait object.
HLE(coreinit, OSInitMutex) {
    const uint32_t addr = arg(c, 0);
#ifdef NEXO_GENERIC
    if (!addr || !cafe_sync::mapped(addr, 0x2C)) return;
#endif
    HMutex* mx = g_mutexes.get(addr);
    {
        std::lock_guard<std::mutex> lk(mx->m);
#ifdef NEXO_GENERIC
        cafe_owned::forget(mx);
#endif
        mx->owner = nullptr;
        mx->count = 0;
#ifdef NEXO_GENERIC
        std::memset(mem::ptr(addr), 0, 0x2C);
        st32(addr + 0x14, addr);  // OSThreadQueue.parent
#endif
        st32(addr, 0x6D557458);  // "mUtX"
    }
    mx->cv.notify_all();
}
HLE(coreinit, OSLockMutex) { mutex_lock(c, arg(c, 0), true); }
HLE(coreinit, OSTryLockMutex) { ret(c, mutex_trylock(c, arg(c, 0), true)); }
HLE(coreinit, OSUnlockMutex) { mutex_unlock(arg(c, 0), c); }

// GHS C library locks
static uint32_t g_ghs_lock = 0xC0FFEE00;
HLE(coreinit, __ghsLock) { mutex_lock(c, g_ghs_lock); }
HLE(coreinit, __ghsUnlock) { mutex_unlock(g_ghs_lock); }
HLE(coreinit, __ghs_mtx_init) { /* arg: void** handle */ st32(arg(c, 0), mem::runtime_alloc(8)); }
HLE(coreinit, __ghs_mtx_dst) {}
HLE(coreinit, __ghs_mtx_lock) { mutex_lock(c, ld32(arg(c, 0))); }
HLE(coreinit, __ghs_mtx_unlock) { mutex_unlock(ld32(arg(c, 0))); }
HLE(coreinit, __ghs_flock_file) { mutex_lock(c, 0xC0FFEE10); }
HLE(coreinit, __ghs_funlock_file) { mutex_unlock(0xC0FFEE10); }
#ifdef NEXO_GENERIC
// The runtime serialises stdio through one recursive lock. Keep its guest
// handle stable across calls, including when a FILE object is reopened.
HLE(coreinit, __ghs_flock_ptr) {
    static const uint32_t slot = mem::runtime_alloc(4);
    ret(c, slot);
}
HLE(coreinit, __ghs_flock_create) {
    const uint32_t slot = arg(c, 0);
    if (!cafe_sync::mapped(slot, 4)) return;
    g_mutexes.get(0xC0FFEE10);
    st32(slot, 0xC0FFEE10);
}
HLE(coreinit, __ghs_ftrylock_file) {
    ret(c, mutex_trylock(c, 0xC0FFEE10) ? 0u : UINT32_MAX);
}
#else
HLE(coreinit, __ghs_flock_ptr) { ret(c, mem::runtime_alloc(4)); }
#endif
HLE(coreinit, __ghs_flock_destroy) {}

// OSEvent. Like Cafe OS, a signal wakes the threads waiting at that moment (a manual-reset event:
// all of them; an auto-reset event: one, without becoming signaled); they return even if the event
// is reset before they run (the game pulses events: signal, then reset at once).
struct HEvent {
    std::mutex m;
    std::condition_variable cv;
    bool signaled = false;
    bool auto_reset = false;
    std::deque<HostThread*> waiters;
#ifdef NEXO_GENERIC
    std::deque<bool*> hostWaiters;  // one wake token per waiter, protected by m
#else
    uint32_t hostWaiters = 0;  // waiting threads that are not guest threads (not in waiters)
#endif
};
static ObjTable<HEvent> g_events;
static void wake_timed_events() {
    std::lock_guard<std::mutex> table(g_events.m);
    for (auto& [address, event] : g_events.map) {
        std::lock_guard<std::mutex> lock(event->m);
        event->cv.notify_all();
    }
}

static bool event_wait(uint32_t addr, const std::chrono::steady_clock::time_point* deadline, const uint64_t* simulation_deadline = nullptr) {
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(addr, 0x24)) return false;
#endif
    HEvent* ev = g_events.get(addr);
    HostThread* t = t_self;
    std::unique_lock<std::mutex> lk(ev->m);
    if (ev->signaled) {
        if (ev->auto_reset) ev->signaled = false;
#ifdef NEXO_GENERIC
        if (ev->auto_reset) st32(addr + 0x0C, 0);
#endif
        return true;
    }
    if (!t) {  // not a guest thread
#ifdef NEXO_GENERIC
        bool woken = false;
        ev->hostWaiters.push_back(&woken);
        const bool ok = park_wait(lk, ev->cv, [&] { return woken; }, W_EVENT, addr, deadline, simulation_deadline);
        if (!ok) std::erase(ev->hostWaiters, &woken);
#else
        ev->hostWaiters++;
        bool ok = park_wait(lk, ev->cv, [&] { return ev->signaled; }, W_EVENT, addr, deadline, simulation_deadline);
        ev->hostWaiters--;
        if (ok && ev->auto_reset) ev->signaled = false;
#endif
        return ok;
    }
    t->woken = false;
    ev->waiters.push_back(t);
    if (park_wait(lk, ev->cv, [&] { return t->woken; }, W_EVENT, addr, deadline, simulation_deadline)) return true;
    for (auto it = ev->waiters.begin(); it != ev->waiters.end(); ++it)  // timed out
        if (*it == t) { ev->waiters.erase(it); break; }
    return false;
}

HLE(coreinit, OSInitEvent) {
    uint32_t e = arg(c, 0);
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(e, 0x24)) return;
#endif
    if (g_trace_msg) LOG("[evt] init %08X signaled=%u auto=%u lr=%08X", e, arg(c, 1), arg(c, 2), c->lr);
    HEvent* ev = g_events.get(e);
    {
        std::lock_guard<std::mutex> lk(ev->m);
        ev->signaled = arg(c, 1) != 0;
        ev->auto_reset = arg(c, 2) != 0;  // OS_EVENT_MODE_AUTO = 1
#ifdef NEXO_GENERIC
        st32(e + 4, 0);
        st32(e + 0x0C, ev->signaled);
        st32(e + 0x18, e);
        st32(e + 0x20, ev->auto_reset);
#endif
    }
    if (ev->signaled) ev->cv.notify_all();
    st32(e, 0x65566E54);              // "eVnT"
}
static void signal_event(uint32_t addr, bool all) {
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(addr, 0x24)) return;
#endif
    HEvent* ev = g_events.get(addr);
    bool wake;  // only when a thread waits (a condition-variable signal is a kernel call on the Switch)
    {
        std::lock_guard<std::mutex> lk(ev->m);
#ifdef NEXO_GENERIC
        wake = !ev->waiters.empty() || !ev->hostWaiters.empty();
        ev->signaled = !ev->auto_reset || !wake;
        st32(addr + 0x0C, ev->signaled);
        // Latch the wake on each current waiter so an immediate reset cannot
        // lose it. An automatic event retains a token only with no waiters.
        if (ev->auto_reset && !all && wake) {
            if (!ev->waiters.empty()) {
                ev->waiters.front()->woken = true;
                ev->waiters.pop_front();
            } else {
                *ev->hostWaiters.front() = true;
                ev->hostWaiters.pop_front();
            }
        } else {
            for (auto* waiter : ev->hostWaiters) *waiter = true;
            ev->hostWaiters.clear();
#else
        wake = !ev->waiters.empty() || ev->hostWaiters != 0;
        if (ev->auto_reset && !ev->waiters.empty()) {
            ev->waiters.front()->woken = true;
            ev->waiters.pop_front();
        } else {
            ev->signaled = true;
#endif
            for (HostThread* w : ev->waiters) w->woken = true;
            ev->waiters.clear();
        }
    }
    if (wake) ev->cv.notify_all();
}
HLE(coreinit, OSSignalEvent) {
    if (g_trace_msg) LOG("[evt] signal %08X lr=%08X thread=%08X", arg(c, 0), c->lr, threads::current_thread());
    signal_event(arg(c, 0), false);
}
#ifdef NEXO_GENERIC
HLE(coreinit, OSSignalEventAll) { signal_event(arg(c, 0), true); }
#endif
HLE(coreinit, OSResetEvent) {
    if (g_trace_msg) LOG("[evt] reset %08X lr=%08X", arg(c, 0), c->lr);
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(arg(c, 0), 0x24)) return;
#endif
    HEvent* ev = g_events.get(arg(c, 0));
    std::lock_guard<std::mutex> lk(ev->m);
    ev->signaled = false;
#ifdef NEXO_GENERIC
    st32(arg(c, 0) + 0x0C, 0);
#endif
}
HLE(coreinit, OSWaitEvent) {
    if (g_trace_msg) LOG("[evt] wait %08X lr=%08X thread=%08X", arg(c, 0), c->lr, threads::current_thread());
    event_wait(arg(c, 0), nullptr);
}
HLE(coreinit, OSWaitEventWithTimeout) {
#ifdef NEXO_GENERIC
    // Cafe passes nanoseconds in r5:r6. Only the simulation clock uses ticks.
    // Saturate both deadlines so very long waits cannot wrap into the past.
    using Clock = std::chrono::steady_clock;
    const uint64_t ns = std::min<uint64_t>(arg64(c, 5), INT64_MAX);
    const auto span = std::chrono::nanoseconds(ns);
    const auto now = Clock::now();
    const auto limit = Clock::time_point::max();
    const auto deadline = now > limit - span ? limit : now + span;
    const uint64_t ticks = (unsigned __int128)ns * timebase::kTicksPerSec / 1000000000ull;
    const uint64_t sim = timebase::simulation_now();
    const uint64_t simulation_deadline = sim + std::min(ticks, UINT64_MAX - sim);
#else
    auto deadline = std::chrono::steady_clock::now() + ticks_to_ns(arg64(c, 5));
    const auto simulation_deadline = timebase::simulation_now() + arg64(c, 5);
#endif
    ret(c, event_wait(arg(c, 0), &deadline, &simulation_deadline));
}

// OSMessageQueue: messages are 16 bytes
// OSMessageQueue. Receivers wait on notEmpty, senders on notFull, and a call wakes one thread of the
// other side only when one is waiting: each send used to wake every waiter of both kinds (a kernel
// call per waiter, then all of them taking the queue's mutex again).
// The messages sit in a ring of the queue's capacity, allocated at OSInitMessageQueue: the std::deque
// before it allocated or freed a block every 32 messages, and malloc's lock is shared with Mesa's
// threads (~800 sends a frame on the main thread).
#ifdef NEXO_GENERIC
// Cafe passes the slots separately from the 0x3c-byte OSMessageQueue.
// Applications can read them directly. Keep one copy in guest memory,
// without truncating large queues or allocating them again on the host.
struct MsgRing {
    using Msg = std::array<uint32_t, 4>;
    uint32_t base = 0, capacity = 0, head = 0, count = 0;
    void reset(uint32_t size) {
        capacity = size;
        base = head = count = 0;
    }
    uint32_t size() const { return count; }
    bool empty() const { return !count; }
    bool full() const { return count >= capacity; }
    static Msg read(uint32_t address) {
        return {ld32(address), ld32(address + 4), ld32(address + 8), ld32(address + 12)};
    }
    static void write(uint32_t address, const Msg& msg) {
        for (unsigned i = 0; i < 4; ++i) st32(address + 4 * i, msg[i]);
    }
    Msg at(uint32_t i) const { return read(base + 16 * ((head + i) % capacity)); }
    Msg front() const { return read(base + 16 * head); }
    void push_back(const Msg& msg) {
        write(base + 16 * ((head + count) % capacity), msg);
        ++count;
    }
    void push_front(const Msg& msg) {
        head = head ? head - 1 : capacity - 1;
        write(base + 16 * head, msg);
        ++count;
    }
    void pop_front() {
        if (++head == capacity) head = 0;
        --count;
    }
    void clear() { head = count = 0; }
};
#else
struct MsgRing {
    using Msg = std::array<uint32_t, 4>;
    std::vector<Msg> slots;
    uint32_t head = 0, count = 0;
    void reset(uint32_t capacity) {
        slots.assign(std::min<uint32_t>(capacity, 1u << 16), Msg{});
        head = count = 0;
    }
    uint32_t size() const { return count; }
    bool empty() const { return count == 0; }
    bool full() const { return count >= slots.size(); }
    const Msg& at(uint32_t i) const { return slots[(head + i) % slots.size()]; }
    const Msg& front() const { return slots[head]; }
    void push_back(const Msg& m) { slots[(head + count++) % slots.size()] = m; }
    void push_front(const Msg& m) {
        head = (head + uint32_t(slots.size()) - 1) % slots.size();
        slots[head] = m;
        count++;
    }
    void pop_front() {
        head = (head + 1) % slots.size();
        count--;
    }
    void clear() { head = count = 0; }
};
#endif
struct HQueue {
    std::mutex m;
    std::condition_variable notEmpty, notFull;
    uint32_t receivers = 0, senders = 0;  // threads waiting (m held)
    bool receiverWoken = false;  // a wake is on its way to a receiver: further sends need none
    bool wakeDeferred = false;   // in g_deferred_wakes: the next flush wakes a receiver
    MsgRing msgs;
    uint32_t capacity = 0;
#ifdef NEXO_GENERIC
    // OSGetSystemMessageQueue initializes this address directly. Both
    // queue kinds share the same header and support separate storage.
    uint32_t systemAddress = 0;
    uint64_t generation = 0;
    static bool valid_queue(uint32_t q) {
        return !(q & 3) && cafe_sync::mapped(q, 0x3C);
    }
    static bool valid_storage(uint32_t q, uint32_t address, uint32_t size) {
        return !(address & 3) && size && size <= UINT32_MAX / 16 &&
            cafe_sync::mapped(address, size * 16) &&
            (uint64_t(address) + size * 16 <= q || uint64_t(q) + 0x3C <= address);
    }
    // Called with m held. Never follow a stale or overwritten buffer pointer.
    bool ready(uint32_t q) {
        if (!capacity || systemAddress != q || ld32(q) != 0x6D536751 ||
            ld32(q + 0x30) != capacity) return false;
        const uint32_t buffer = ld32(q + 0x2C);
        if (!msgs.base) {
            if (!valid_storage(q, buffer, capacity)) return false;
            msgs.base = buffer;
        }
        return msgs.base == buffer;
    }
    void publish() const {
        st32(systemAddress + 0x34, msgs.head);
        st32(systemAddress + 0x38, msgs.count);
    }
#endif
};
static ObjTable<HQueue> g_queues;

// A queue's mutex is held for a few instructions at a time: a thread that finds it taken spins a
// little before sleeping in the kernel (on the Switch a contended lock and its hand-over are two
// kernel calls, and the main thread waits through them holding its core).
static inline void cpu_relax() {
#if defined(__aarch64__)
    asm volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}
static bool lock_spinning(std::mutex& m) {  // true: it was taken (contended)
    if (m.try_lock()) return false;
    for (int i = 0; i < 256; i++) {
        cpu_relax();
        if (m.try_lock()) return true;
    }
    m.lock();
    return true;
}


// Deferred receiver wakes (WWHD_DEFER_WAKES, on unless =0). The game's main thread sends ~800
// messages a frame, mostly to the sound thread, which handles each and sleeps again: every send
// paid a kernel call to wake it (~20% of the main thread's time on the Switch). A send to a queue
// with a sleeping receiver now only marks the queue; the scheduler tick (every 0.5 ms, cores 0/2)
// and any thread about to block deliver one wake for everything queued meanwhile. A queue half
// full is woken at once, so it never fills because of the delay.
static const bool g_defer_wakes = [] {
    const char* e = getenv("WWHD_DEFER_WAKES");
    return !(e && *e == '0');
}();
static std::mutex g_deferred_mutex;
static std::vector<HQueue*> g_deferred_wakes = [] {
    std::vector<HQueue*> v;
    v.reserve(256);
    return v;
}();
static std::atomic<bool> g_deferred_any{false};
static void flush_deferred_wakes() {
    if (!g_deferred_any.load(std::memory_order_acquire)) return;
    // taken off the list in place: swapping the vector out left the senders an empty one, which the
    // main thread's next deferred send allocated again (malloc ~2,000 times a second)
    for (bool more = true; more;) {
        HQueue* list[32];
        size_t n = 0;
        {
            lock_spinning(g_deferred_mutex);
            std::lock_guard<std::mutex> lk(g_deferred_mutex, std::adopt_lock);
            while (n < 32 && !g_deferred_wakes.empty()) {
                list[n++] = g_deferred_wakes.back();
                g_deferred_wakes.pop_back();
            }
            more = !g_deferred_wakes.empty();
            if (!more) g_deferred_any.store(false, std::memory_order_release);
        }
        for (size_t i = 0; i < n; i++) {
            HQueue* q = list[i];
            bool wake;
            {
                lock_spinning(q->m);
                std::lock_guard<std::mutex> lk(q->m, std::adopt_lock);
                wake = q->wakeDeferred && q->receivers != 0 && !q->receiverWoken;
                q->wakeDeferred = false;
                if (wake) q->receiverWoken = true;
            }
            if (wake) q->notEmpty.notify_one();
        }
    }
}

#ifdef NEXO_GENERIC
static void init_message_queue(Cpu* c, uint32_t name) {
    const uint32_t q = arg(c, 0), buffer = arg(c, 1), capacity = arg(c, 2);
    if (!HQueue::valid_queue(q) || !HQueue::valid_storage(q, buffer, capacity)) return;
    HQueue* hq = g_queues.get(q);
    {
        std::lock_guard<std::mutex> lk(hq->m);
        ++hq->generation;
        hq->capacity = capacity;
        hq->msgs.reset(capacity);
        hq->msgs.base = buffer;
        hq->systemAddress = q;
        hq->receiverWoken = false;
        std::memset(mem::ptr(q), 0, 0x3C);
        st32(q + 4, name);
        st32(q + 0x14, q);
        st32(q + 0x24, q);
        st32(q + 0x2C, buffer);
        st32(q + 0x30, capacity);
        st32(q, 0x6D536751);
    }
    // Old waiters cannot consume or insert messages belonging to a new
    // queue initialized at the same address.
    hq->notEmpty.notify_all();
    hq->notFull.notify_all();
}
HLE(coreinit, OSInitMessageQueueEx) { init_message_queue(c, arg(c, 3)); }
HLE(coreinit, OSInitMessageQueue) { init_message_queue(c, 0); }
HLE(coreinit, OSPeekMessage) {
    const uint32_t addr = arg(c, 0), m = arg(c, 1);
    if (!HQueue::valid_queue(addr) || !HQueue::valid_storage(addr, m, 1)) { ret(c, 0); return; }
    HQueue* q = g_queues.get(addr);
    std::lock_guard<std::mutex> lk(q->m);
    if (!q->ready(addr) || q->msgs.empty()) { ret(c, 0); return; }
    MsgRing::write(m, q->msgs.front());
    ret(c, 1);
}
#else
HLE(coreinit, OSInitMessageQueue) {
    uint32_t q = arg(c, 0);
    if (g_trace_msg) LOG("[msg] init q=%08X count=%u", q, arg(c, 2));
    HQueue* hq = g_queues.get(q);
    {
        std::lock_guard<std::mutex> lk(hq->m);
        hq->capacity = arg(c, 2);
        hq->msgs.reset(hq->capacity);
        hq->receiverWoken = false;
    }
    hq->notEmpty.notify_all();
    hq->notFull.notify_all();
    st32(q, 0x6D536751);  // "mSgQ"
}
#endif
HLE(coreinit, OSSendMessage) {
#ifdef NEXO_GENERIC
    const uint32_t addr = arg(c, 0);
    if (!HQueue::valid_queue(addr) || !HQueue::valid_storage(addr, arg(c, 1), 1)) { ret(c, 0); return; }
#endif
    HQueue* q = g_queues.get(arg(c, 0));
    uint32_t m = arg(c, 1), flags = arg(c, 2);
#ifndef NEXO_GENERIC
    std::array<uint32_t, 4> msg{ld32(m), ld32(m + 4), ld32(m + 8), ld32(m + 12)};
    if (g_trace_msg) LOG("[msg] send q=%08X msg=%08X %08X flags=%X lr=%08X", arg(c, 0), msg[0], msg[1], flags, c->lr);
#endif
    const bool stats = c->main_thread;
    if (stats) add_stat(g_send_stats.sends, 1);
    bool wake;
    {
        const uint64_t lockStart = stats ? mono_ns() : 0;
        const bool contended = lock_spinning(q->m);
        std::unique_lock<std::mutex> lk(q->m, std::adopt_lock);
        const bool profiled = mainprof::on(c);  // (upstream's main-thread profile)
        if (profiled) mainprof::bump(mainprof::g_sends);
        if (stats && contended) {
            add_stat(g_send_stats.contended, 1);
            add_stat(g_send_stats.contendedNs, mono_ns() - lockStart);
        }
#ifdef NEXO_GENERIC
        if (!q->ready(addr)) { ret(c, 0); return; }
#endif
        if (q->msgs.full()) {
            if (!(flags & 1)) {
                if (stats) add_stat(g_send_stats.dropped, 1);
                if (g_trace_msg)
                    LOG("[msg] full q=%08X: not sent (thread \"%s\" prio %d, caller %08X)", arg(c, 0),
                        t_self ? diagnostic_thread_name(t_self).c_str() : "?",
                        t_self ? int(t_self->prio) : -1, ld32(c->r[1] + 0x1C));
                ret(c, 0);
                return;
            }
            const uint64_t fullStart = stats || profiled ? mono_ns() : 0;
            q->senders++;
#ifdef NEXO_GENERIC
            const auto generation = q->generation;
            park_wait(lk, q->notFull, [&] { return q->generation != generation || !q->msgs.full(); }, W_MSG_SEND, addr);
            q->senders--;
            if (q->generation != generation || !q->ready(addr)) { ret(c, 0); return; }
#else
            park_wait(lk, q->notFull, [&] { return !q->msgs.full(); }, W_MSG_SEND, arg(c, 0));
            q->senders--;
#endif
            if (profiled) {
                mainprof::bump(mainprof::g_send_full);
                mainprof::bump(mainprof::g_send_full_ns, mono_ns() - fullStart);
            }
            if (stats) {
                add_stat(g_send_stats.full, 1);
                add_stat(g_send_stats.fullNs, mono_ns() - fullStart);
            }
        }
#ifdef NEXO_GENERIC
        const auto msg = MsgRing::read(m);
        if (g_trace_msg) LOG("[msg] send q=%08X msg=%08X %08X flags=%X lr=%08X", addr, msg[0], msg[1], flags, c->lr);
#endif
        if (flags & 2) q->msgs.push_front(msg); else q->msgs.push_back(msg);  // OS_MESSAGE_FLAG_HIGH_PRIORITY
#ifdef NEXO_GENERIC
        q->publish();
#endif
        // the game's main thread sends ~800 messages a frame, mostly to the sound thread
        wake = q->receivers != 0 && !q->receiverWoken;
        // (the scheduler tick that delivers them runs only with the emulated-core scheduler)
        if (wake && g_defer_wakes && g_sched_on && q->msgs.size() < std::max<uint32_t>(1, q->capacity / 2)) {
            wake = false;
            if (stats) add_stat(g_send_stats.deferred, 1);
            if (!q->wakeDeferred) {
                q->wakeDeferred = true;
                lock_spinning(g_deferred_mutex);
                std::lock_guard<std::mutex> dl(g_deferred_mutex, std::adopt_lock);
                g_deferred_wakes.push_back(q);
                g_deferred_any.store(true, std::memory_order_release);
            }
        }
        if (wake) q->receiverWoken = true;
    }
    if (wake) {
        const uint64_t wakeStart = stats ? mono_ns() : 0;
        q->notEmpty.notify_one();
        if (stats) {
            add_stat(g_send_stats.wakes, 1);
            add_stat(g_send_stats.wakeNs, mono_ns() - wakeStart);
        }
    }
    ret(c, 1);
}
HLE(coreinit, OSReceiveMessage) {
#ifdef NEXO_GENERIC
    const uint32_t addr = arg(c, 0);
    if (!HQueue::valid_queue(addr) || !HQueue::valid_storage(addr, arg(c, 1), 1)) { ret(c, 0); return; }
#endif
    HQueue* q = g_queues.get(arg(c, 0));
    uint32_t m = arg(c, 1), flags = arg(c, 2);
    std::array<uint32_t, 4> msg;
    if (g_trace_msg)
        LOG("[msg] recv q=%08X flags=%X lr=%08X thread=%08X \"%s\" prio %d", arg(c, 0), flags, c->lr,
            threads::current_thread(), t_self ? diagnostic_thread_name(t_self).c_str() : "?",
            t_self ? int(t_self->prio) : -1);
    bool wake, passOn;
    {
        lock_spinning(q->m);
        std::unique_lock<std::mutex> lk(q->m, std::adopt_lock);
#ifdef NEXO_GENERIC
        if (!q->ready(addr)) { ret(c, 0); return; }
#endif
        if (q->msgs.empty()) {
            if (!(flags & 1)) { ret(c, 0); return; }
            q->receivers++;
            // each check (under the mutex, also after every wake) takes the pending wake: a receiver that
            // finds the queue empty again and sleeps leaves no wake marked, so the next send wakes it
#ifdef NEXO_GENERIC
            const auto generation = q->generation;
            park_wait(lk, q->notEmpty, [&] {
                if (q->generation != generation) return true;
                q->receiverWoken = false;
                return !q->msgs.empty();
            }, W_MSG_RECV, addr);
            q->receivers--;
            if (q->generation != generation || !q->ready(addr)) { ret(c, 0); return; }
#else
            park_wait(lk, q->notEmpty, [&] { q->receiverWoken = false; return !q->msgs.empty(); }, W_MSG_RECV, arg(c, 0));
            q->receivers--;
#endif
        }
        msg = q->msgs.front();
        q->msgs.pop_front();
#ifdef NEXO_GENERIC
        MsgRing::write(m, msg);
        q->publish();
#endif
        wake = q->senders != 0;
        // more messages and another receiver asleep: pass the wake on
        passOn = !q->msgs.empty() && q->receivers != 0 && !q->receiverWoken;
        if (passOn) q->receiverWoken = true;
    }
    if (wake) q->notFull.notify_one();
    if (passOn) q->notEmpty.notify_one();
#ifndef NEXO_GENERIC
    for (int i = 0; i < 4; i++) st32(m + 4 * i, msg[i]);
#endif
    ret(c, 1);
}

// OSThreadQueue / OSSleepThread: sleepers wait on a condition keyed by the queue; a wakeup sets the
// token of every thread sleeping at that moment
struct HSleep {
    std::mutex m;
    std::condition_variable cv;
    std::vector<HostThread*> waiters;
    uint64_t gen = 0;  // for sleepers that are not guest threads
    uint32_t hostSleepers = 0;  // those sleepers (a wakeup signals the condition only if anyone sleeps)
};
static ObjTable<HSleep> g_sleepq;
HLE(coreinit, OSInitThreadQueue) { g_sleepq.get(arg(c, 0)); }  // sleepers (if any) keep waiting for a wakeup
HLE(coreinit, OSSleepThread) {
    HSleep* q = g_sleepq.get(arg(c, 0));
    std::unique_lock<std::mutex> lk(q->m);
    HostThread* t = t_self;
    if (!t) {
        uint64_t g = q->gen;
        q->hostSleepers++;
        park_wait(lk, q->cv, [&] { return q->gen != g; }, W_SLEEPQ, arg(c, 0));
        q->hostSleepers--;
        return;
    }
    t->woken = false;
    q->waiters.push_back(t);
    park_wait(lk, q->cv, [&] { return t->woken; }, W_SLEEPQ, arg(c, 0));
}
void os_wakeup_thread_queue(uint32_t queue) {
    HSleep* q = g_sleepq.get(queue);
    bool wake;
    {
        std::lock_guard<std::mutex> lk(q->m);
        wake = !q->waiters.empty() || q->hostSleepers != 0;
        q->gen++;
        for (HostThread* t : q->waiters) t->woken = true;
        q->waiters.clear();
    }
    if (wake) q->cv.notify_all();
}

// OSRendezvous: one arrival flag per core (rendezvous.h). A waiter marks the core it runs on (the
// core OSGetCoreId reports) and waits until every core in its mask has arrived. WWHD's sound
// start-up depends on it: the main thread (core 1) starts a thread on core 0 and waits with mask 1
// until that thread has finished its set-up; the started thread waits with mask 3.
// WWHD_TRACE_RDV=1 logs every wait (caller core, mask, arrived cores, time waited).
struct HRendezvous {
    std::mutex m;
    std::condition_variable cv;
    threads::RendezvousCores cores;
};
static ObjTable<HRendezvous> g_rdv;
static const bool g_trace_rdv = getenv("WWHD_TRACE_RDV") != nullptr;
HLE(coreinit, OSInitRendezvous) {
    HRendezvous* r = g_rdv.get(arg(c, 0));
    std::lock_guard<std::mutex> lk(r->m);
    r->cores.reset();
}
// timeout_ns < 0: no timeout. False on timeout (the caller's core stays marked, as on Cafe OS).
static bool rendezvous_wait(Cpu* c, uint32_t addr, uint32_t mask, int64_t timeout_ns) {
    HRendezvous* r = g_rdv.get(addr);
    const uint32_t core = t_self ? t_self->core : 1u;  // as OSGetCoreId
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lk(r->m);
    if (g_trace_rdv) LOG("[rdv] wait %08X core %u mask %X arrived %X lr %08X", addr, core, mask, r->cores.arrived, c->lr);
    r->cores.arrive(core);
    r->cv.notify_all();
    auto done = [&] { return r->cores.complete(mask); };
    bool ok;
    if (timeout_ns < 0) ok = park_wait(lk, r->cv, done, W_RDV, addr);
    else {
        const auto deadline = t0 + std::chrono::nanoseconds(timeout_ns);
        const uint64_t simulation_deadline =
            timebase::simulation_now() + (uint64_t)((unsigned __int128)timeout_ns * timebase::kTicksPerSec / 1000000000ull);
        ok = park_wait(lk, r->cv, done, W_RDV, addr, &deadline, &simulation_deadline);
    }
    if (g_trace_rdv)
        LOG("[rdv] %s %08X core %u mask %X arrived %X after %.3f ms lr %08X", ok ? "pass" : "timeout", addr, core, mask, r->cores.arrived,
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), c->lr);
    return ok;
}
HLE(coreinit, OSWaitRendezvous) {
    rendezvous_wait(c, arg(c, 0), arg(c, 1), -1);
    ret(c, 1);
}
// OSWaitRendezvousWithTimeout(rendezvous, coreMask, OSTimeNanoseconds timeout); -1 waits forever
HLE(coreinit, OSWaitRendezvousWithTimeout) {
    const int64_t timeout = (int64_t)arg64(c, 5);
    ret(c, rendezvous_wait(c, arg(c, 0), arg(c, 1), timeout == -1 ? -1 : std::max<int64_t>(timeout, 0)) ? 1 : 0);
}

// ---------------------------------------------------------------- alarms
// One host thread fires all alarms and runs their guest callbacks.
struct Alarm {
    uint32_t core;
    uint32_t guest;
    uint64_t when;
    uint64_t period;
    uint32_t callback;
    uint64_t serial;
};
static std::mutex g_alarm_mutex;
static std::condition_variable g_alarm_cv;
static std::multimap<uint64_t, Alarm> g_alarm_queue;
static std::unordered_map<uint32_t, uint64_t> g_alarm_serial;  // alarm -> active serial (0 = cancelled)
#ifdef NEXO_GENERIC
static std::unordered_map<uint32_t, uint64_t> g_alarm_fired;
#endif
static uint64_t g_next_serial = 1;
static bool g_alarm_thread_started = false;

void timebase::set_clock_rate(unsigned rate) {
    if (game_clock::rate() == rate) return;
    game_clock::set_rate(rate);
    // Wake existing alarms so their real deadlines follow the new rate.
    {
        std::lock_guard<std::mutex> lock(g_alarm_mutex);
        g_alarm_cv.notify_all();
    }
    wake_timed_events();
    g_tick.notify();
}


#ifdef NEXO_GENERIC
namespace cafe_alarms {
static bool expire(uint32_t);
static bool unlink_alarm(uint32_t, uint32_t);
static bool valid(uint32_t);
}
#endif
static void alarm_thread() {
    Cpu* c = threads::make_service_cpu("alarm", 0x20000);
    host::set_thread_name("alarm");
    std::unique_lock<std::mutex> lk(g_alarm_mutex);
    for (;;) {
        if (g_alarm_queue.empty()) { g_alarm_cv.wait(lk); continue; }
        auto it = g_alarm_queue.begin();
        // Cancelled/replaced deadlines are not pending guest waits. Do not keep
        // the scheduler polling until a stale deadline that can never fire.
        if (g_alarm_serial[it->second.guest] != it->second.serial) {
            g_alarm_queue.erase(it);
            continue;
        }
        uint64_t now = timebase::simulation_now();
        if (it->first > now) {
            threads::SchedulerTick::TimedWait timed(g_tick);
            g_alarm_cv.wait_for(lk, ticks_to_ns(it->first - now) / game_clock::rate());
            continue;
        }
        // busy from here: the alarm queue changes and the callback runs (a save state waits for it)
        lk.unlock();
        threads::service_begin();
        lk.lock();
        it = g_alarm_queue.begin();
        if (it == g_alarm_queue.end() || it->first > timebase::simulation_now()) {  // changed meanwhile (save state loaded)
            threads::service_end();
            continue;
        }
        Alarm a = it->second;
        g_alarm_queue.erase(it);
        if (g_alarm_serial[a.guest] != a.serial) { threads::service_end(); continue; }  // cancelled or re-armed
#ifdef NEXO_GENERIC
        if (cafe_alarms::expire(a.guest)) { threads::service_end(); continue; }
#endif
        if (a.period) {
            a.when += a.period;
            if (a.when < now) a.when = now + a.period;
            g_alarm_queue.emplace(a.when, a);
        }
#ifdef NEXO_GENERIC
        if (!a.period && !a.callback) g_alarm_serial[a.guest] = 0;
        ++g_alarm_fired[a.guest];
        g_alarm_cv.notify_all();
        if (!a.callback) { threads::service_end(); continue; }
#else
        if (!a.period) g_alarm_serial[a.guest] = 0;
#endif
        lk.unlock();
        threads::set_service_core(a.core);
        bool took = threads::ensure_core();
#ifdef NEXO_GENERIC
        // The alarm may have been cancelled or the same address reused
        // while we were waiting for a core. A newly armed generation owns
        // its own deadline and must not receive the previous callback.
        lk.lock();
        const bool current = g_alarm_serial[a.guest] == a.serial &&
            cafe_alarms::valid(a.guest) && ld32(a.guest + 0x0c) == a.callback;
        if (g_alarm_serial[a.guest] == a.serial && (!a.period || !current)) {
            g_alarm_serial[a.guest] = 0;
            g_alarm_cv.notify_all();
        }
        lk.unlock();
        if (current) cafe_service::invoke(c, a.callback, {a.guest, 0});
#else
        guest_call(c, a.callback, {a.guest, 0});
#endif
        if (took) threads::release_core();
        threads::service_end();
        lk.lock();
    }
}

static void arm_alarm_locked(uint32_t alarm, uint64_t when, uint64_t period, uint32_t cb) {
    if (!g_alarm_thread_started) {
        g_alarm_thread_started = true;
        host::start_thread(alarm_thread, 4 << 20);
    }
    uint64_t s = g_next_serial++;
    g_alarm_serial[alarm] = s;
    g_alarm_queue.emplace(when, Alarm{t_self ? t_self->core : 1u, alarm, when, period, cb, s});
    g_alarm_cv.notify_all();
    g_tick.notify();
}

static void arm_alarm(uint32_t alarm, uint64_t when, uint64_t period, uint32_t cb) {
    std::lock_guard<std::mutex> lk(g_alarm_mutex);
#ifdef NEXO_GENERIC
    if (cafe_alarms::valid(alarm) && ld32(alarm + 0x50)) {
        if (ld32(alarm + 0x3c) == 2 && !cafe_alarms::unlink_alarm(alarm, ld32(alarm + 0x50))) return;
        st32(alarm + 0x50, 0);
        st32(alarm + 0x3c, 0);
    }
#endif
    arm_alarm_locked(alarm, when, period, cb);
}
// OSAlarm layout (Cemu): +0x04 name, +0x0C callback, +0x10 tag, +0x18 nextFire, +0x28 period, +0x30 tick, +0x38 userData
HLE(coreinit, OSCreateAlarm) {
#ifdef NEXO_GENERIC
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x58)) return;
    std::lock_guard<std::mutex> hold(g_alarm_mutex);
    if (cafe_alarms::valid(p) && ld32(p + 0x3c) == 2 && ld32(p + 0x50))
        cafe_alarms::unlink_alarm(p, ld32(p + 0x50));
    if (g_alarm_serial.erase(p)) {
        g_alarm_cv.notify_all();
        g_tick.notify();
    }
#endif
    memset(mem::ptr(arg(c, 0)), 0, 0x58);
    st32(arg(c, 0), 0x614C724D);  // "aLrM"
}
HLE(coreinit, OSSetAlarm) {
    uint32_t alarm = arg(c, 0), cb = c->r[7];
    uint64_t delay = arg64(c, 5);
#ifdef NEXO_GENERIC
    if (!cafe_alarms::valid(alarm) || delay > INT64_MAX ||
        (cb && ((cb & 3) || !dispatch::lookup(cb)))) return ret(c, 0);
#endif
    st32(alarm + 0x0C, cb);
    arm_alarm(alarm, timebase::simulation_now() + delay, 0, cb);
    ret(c, 1);
}
HLE(coreinit, OSSetPeriodicAlarm) {
    uint32_t alarm = arg(c, 0), cb = c->r[9];
#ifdef NEXO_GENERIC
    if (!cafe_alarms::valid(alarm) || !arg64(c, 7) || arg64(c, 7) > INT64_MAX ||
        (cb && ((cb & 3) || !dispatch::lookup(cb)))) return ret(c, 0);
#endif
    // the start is an OSTime (the game passes OSGetTime() + ..., JUTXfb 028A22D8)
    uint64_t start = timebase::to_host(os_time::to_guest(arg64(c, 5))), period = arg64(c, 7);
    st32(alarm + 0x0C, cb);
    uint64_t now = timebase::simulation_now();
    uint64_t when = start;
    if (when < now && period) when += ((now - start) / period + 1) * period;
    arm_alarm(alarm, when, period, cb);
    ret(c, 1);
}
HLE(coreinit, OSCancelAlarm) {
    std::lock_guard<std::mutex> lk(g_alarm_mutex);
#ifdef NEXO_GENERIC
    const auto p = arg(c, 0);
    if (cafe_alarms::valid(p) && ld32(p + 0x50)) {
        if (ld32(p + 0x3c) == 2 && !cafe_alarms::unlink_alarm(p, ld32(p + 0x50))) { ret(c, 0); return; }
        st32(p + 0x50, 0);
        st32(p + 0x3c, 0);
    }
#endif
    g_alarm_serial[arg(c, 0)] = 0;
    g_alarm_cv.notify_all();
    g_tick.notify();
    ret(c, 1);
}
HLE(coreinit, OSSetAlarmUserData) { st32(arg(c, 0) + 0x38, arg(c, 1)); }
HLE(coreinit, OSGetAlarmUserData) { ret(c, ld32(arg(c, 0) + 0x38)); }

// ---------------------------------------------------------------- time API
// OSGetTime is the calendar clock (os_time.h): the guest timebase plus a bias (os_time::start_bias), as on the
// console (and Cemu), where OSGetSystemTime/OSGetTick/mftb count from the start. Earlier builds
// returned the time since the start here and showed the host's current date for every
// OSTicksToCalendarTime, so every Quest Log showed "now" (#322).
namespace os_time {
static std::atomic<int64_t> g_bias{0};
static std::once_flag g_bias_once;
static void init_bias() {
    std::call_once(g_bias_once, [] {
        const char* why = nullptr;
        g_bias = start_bias(getenv("WWHD_OS_TIME"), fixed_seed::enabled(), host_now(), timebase::guest_now(), &why);
        if (why) LOG("[time] %s", why);
        const Calendar t = to_calendar(g_bias.load() + (int64_t)timebase::guest_now());
        LOG("[time] calendar clock (OSGetTime): %04d-%02d-%02d %02d:%02d:%02d (%s)", t.year, t.mon + 1, t.mday, t.hour, t.min,
            t.sec, getenv("WWHD_OS_TIME") && *getenv("WWHD_OS_TIME") ? "WWHD_OS_TIME" : fixed_seed::enabled() ? "fixed: WWHD_TEST_FIXED_SEED" : "host clock");
    });
}
int64_t bias() {
    init_bias();
    return g_bias.load(std::memory_order_relaxed);
}
void set_bias(int64_t b) {
    init_bias();
    const int64_t before = g_bias.exchange(b, std::memory_order_relaxed);
    if (b != before) LOG("[time] save state: the calendar clock continues %+.0f s from this run's", (double(b) - double(before)) / kTicksPerSec);
}
uint64_t now() { return timebase::guest_now() + (uint64_t)bias(); }
uint64_t to_guest(uint64_t os_ticks) {
    // a time from OSGetSystemTime (far below the bias) is already guest time
    const auto offset = bias();
    return offset < 0 || os_ticks >= uint64_t(offset) ? os_ticks - uint64_t(offset) : os_ticks;
}
}  // namespace os_time

HLE(coreinit, OSGetTime) { ret64(c, os_time::now()); }
#ifdef NEXO_GENERIC
// Adjust only the guest calendar. The host clock, monotonic ticks and
// already scheduled relative waits must be unaffected.
HLE(coreinit, __OSSetAbsoluteSystemTime) {
    const uint64_t requested = arg64(c, 3);
    if (requested > INT64_MAX) { ret(c, 0); return; }
    os_time::init_bias();
    const uint64_t ticks = timebase::guest_now();
    if (ticks > INT64_MAX) { ret(c, 0); return; }
    os_time::g_bias.store(int64_t(requested) - int64_t(ticks), std::memory_order_relaxed);
    ret(c, 1);
}
#endif
HLE(coreinit, OSGetSystemTime) { ret64(c, timebase::guest_now()); }
HLE(coreinit, OSGetTick) { ret(c, (uint32_t)timebase::guest_now()); }

HLE(coreinit, OSTicksToCalendarTime) {
    // OSCalendarTime: sec, min, hour, mday, mon, year, wday, yday, msec, usec (int32 each)
    const int64_t ticks = (int64_t)arg64(c, 3);
    const uint32_t out = arg(c, 2);
    const os_time::Calendar t = os_time::to_calendar(ticks);
    const int32_t v[10] = {t.sec, t.min, t.hour, t.mday, t.mon, t.year, t.wday, t.yday, t.msec, t.usec};
    for (int i = 0; i < 10; i++) st32(out + 4 * i, (uint32_t)v[i]);
}

#ifdef NEXO_GENERIC
#include "hle/coreinit_threads.inc"
#include "hle/coreinit_services.inc"
#include "hle/coreinit_context.inc"
#include "hle/coreinit_alarms.inc"
#include "hle/coreinit_interrupts.inc"
#include "hle/coreinit_control.inc"
#include "hle/coreinit_deallocator.inc"
#endif

// ---------------------------------------------------------------- save states

namespace threads {
uint32_t diagnostic_count() {
    std::lock_guard<std::mutex> lock(g_threads_mutex);
    return uint32_t(g_threads.size());
}
static std::string thread_name(HostThread* t) {
#ifdef NEXO_GENERIC
    std::string s = diagnostic_thread_name(t);
#else
    uint32_t n = ld32(t->guest + osthread::kName);
    std::string s = n >= 0x10000 ? mem::read_cstr(n) : "";
#endif
    char buf[32];
    snprintf(buf, sizeof buf, "%08X", t->guest);
    return (s.empty() ? std::string("?") : s) + "@" + buf;
}

bool quiesce(int timeout_ms, std::string& busy, int entry_mode, int entry_after_ms) {
    HostThread* me = t_self;
    legacy_freeze_attempts.emplace_back();
    {
        std::lock_guard<std::mutex> l(g_frz_m);
        auto&claim=legacy_freeze_attempts.back();
        if(g_frozen||!g_freeze_ownership.claim(detail::FreezeKind::Legacy,freeze_owner_tag(),claim)){
            busy="another freeze already owns the requester";return false;
        }
        g_frozen = true;g_freeze_success=false;
        g_frz_owner = me;
    }
    if (me) me->wst.store(kRequester);
    block_begin();  // the other threads on our core can run to their waits
    auto start = std::chrono::steady_clock::now();
    auto end = start + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        if (entry_mode && std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(entry_after_ms)) {
            g_entry_parks = entry_mode;
            for (int k = 0; k < 3; k++) {  // running threads look at their next function entry
                std::lock_guard<std::mutex> lk(g_sched[k].m);
                if (g_sched[k].owner) g_sched[k].owner->cpu.preempt = 1;
            }
        }
        busy.clear();
        {
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            for (auto& [g, t] : g_threads) {
                if (t == me || !t->started || t->exited) continue;
                if (t->wst.load() != kParked) {
                    char buf[64];
                    snprintf(buf, sizeof buf, "(lr %08X)", t->cpu.lr);
                    busy += " " + thread_name(t) + buf;
                }
            }
        }
        if (busy.empty()) { g_entry_parks = 0;std::lock_guard lock(g_frz_m);g_freeze_success=g_freeze_ownership.current(legacy_freeze_attempts.back());return g_freeze_success; }
        if (std::chrono::steady_clock::now() > end) { g_entry_parks = 0; return false; }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

void thaw() {
    if(legacy_freeze_attempts.empty())return;
    const auto claim=legacy_freeze_attempts.back();legacy_freeze_attempts.pop_back();
    if(!claim.epoch)return; // a rejected nested/conflicting attempt owns nothing
    {
        std::lock_guard<std::mutex> l(g_frz_m);
        if(!g_freeze_ownership.release(claim))return;
        g_entry_parks = 0;g_frozen = false;g_freeze_success=false;
        g_frz_owner = nullptr;
    }
    g_frz_cv.notify_all();
    HostThread* me = t_self;
    block_end();
    if (me) me->wst.store(kRunning);
}

namespace {
struct ParkedThread {
 uint32_t guest;HostThread*thread;bool initialized,started,exited;int state;
 bool operator==(const ParkedThread&)const=default;
};
std::vector<ParkedThread> parked_set(HostThread*owner,bool&parked){
 std::vector<ParkedThread>result;parked=true;
 for(const auto&[guest,t]:g_threads){
  const bool initialized=t->initialized.load(std::memory_order_acquire),started=t->started.load(),exited=t->exited.load();const int state=t->wst.load();
  if(!initialized)parked=false;
  if(t!=owner&&started&&!exited&&state!=kParked)parked=false;
  result.push_back({guest,t,initialized,started,exited,t==owner?kRequester:state});
 }
 std::sort(result.begin(),result.end(),[](const auto&a,const auto&b){return a.guest<b.guest;});return result;
}
bool owns_core(HostThread*t,uint32_t core){
 if(!g_sched_on||core>=3||!t->holds_core||t->held_core!=core||t->core!=core||t->cpu.core!=core)return false;
 std::lock_guard lock(g_sched[core].m);return g_sched[core].owner==t;
}
// True only while this host owns the real registry lock in a borrowed read window.
thread_local bool borrowed_registry_held=false;
struct NativeFreezeState {
 HostThread*owner=nullptr;Cpu*cpu=nullptr;story_native_event_game_thread::Ticket ticket{};
 detail::FreezeClaim claim{};uint32_t core=0;int previous_state=kRunning;bool active=false;
 std::thread::id host=std::this_thread::get_id();
 std::unique_lock<std::mutex>registry;
 std::vector<ParkedThread>set;
 bool current(const Cpu*c)const{
  if(!active||host!=std::this_thread::get_id()||t_self!=owner||t_cpu!=cpu||c!=cpu||cpu->thread!=owner||!registry.owns_lock()||owner->wst.load()!=kRequester||!story_native_event_game_thread::verify(cpu,ticket)||!owns_core(owner,core))return false;
  std::lock_guard freeze(g_frz_m);
  if(!g_frozen||g_frz_owner!=owner||!g_freeze_success||!g_freeze_ownership.current(claim)||g_entry_parks.load())return false;
  bool parked=false;return parked_set(owner,parked)==set&&parked;
 }
 void release(){
  if(!active)return;if(host!=std::this_thread::get_id()||t_self!=owner||t_cpu!=cpu)std::terminate();
  // Regain the original core before opening gates, including every timeout.
  core_acquire(owner);
  if(registry.owns_lock())registry.unlock();
  {std::lock_guard freeze(g_frz_m);if(!g_freeze_ownership.release(claim))std::terminate();g_frozen=false;g_frz_owner=nullptr;g_freeze_success=false;g_entry_parks=0;}
  active=false;owner->wst.store(previous_state);g_frz_cv.notify_all();
 }
 ~NativeFreezeState(){release();}
};
}
struct BorrowedNativeReadState {
 HostThread*owner;Cpu*cpu;story_native_event_game_thread::Ticket ticket;detail::FreezeClaim claim;
 std::thread::id host=std::this_thread::get_id();std::unique_lock<std::mutex>registry;
 std::vector<ParkedThread>set;bool active=false;
 bool current(const Cpu*c)const{
  if(!active||host!=std::this_thread::get_id()||!borrowed_registry_held||!registry.owns_lock()||t_self!=owner||t_cpu!=cpu||c!=cpu||cpu->thread!=owner||!story_native_event_game_thread::verify(cpu,ticket)||legacy_freeze_attempts.empty()||legacy_freeze_attempts.back()!=claim)return false;
  std::lock_guard freeze(g_frz_m);bool parked=false;return g_frozen&&g_frz_owner==owner&&g_freeze_success&&g_freeze_ownership.current(claim)&&owner->wst.load()==kRequester&&!g_entry_parks.load()&&parked_set(owner,parked)==set&&parked;
 }
 void release(){if(!active)return;if(host!=std::this_thread::get_id())std::terminate();active=false;borrowed_registry_held=false;registry.unlock();}
 ~BorrowedNativeReadState(){release();}
};
class NativeQuiescenceIssuer {
public:
 static std::optional<NativeQuiescence>borrow(Cpu*c,story_native_event_game_thread::Ticket ticket,const QuiescenceWitness&w,std::string&why){
  why.clear();HostThread*me=t_self;uint32_t bottom=0,top=0;
  if(borrowed_registry_held||current_thread_holds_native_quiescence()||!c||!me||t_cpu!=c||c!=&me->cpu||c->thread!=me||me->service||!me->initialized.load(std::memory_order_acquire)||!me->started.load()||me->exited.load()||me->wst.load()!=kRequester||me->irq_off||!story_native_event_game_thread::verify(c,ticket)||!current_stack_bounds(c,bottom,top)){why="borrowed legacy requester";return {};}
  if(story_native_stage_owner::current_thread_holds_lifetime_pin()){why="Stage lifetime pin held before borrowed read";return {};}
  if(!w.current(c)){why="not current legacy park";return {};}
  try{
   auto state=std::make_shared<BorrowedNativeReadState>();state->owner=me;state->cpu=c;state->ticket=ticket;state->claim=legacy_freeze_attempts.back();state->registry=std::unique_lock<std::mutex>(g_threads_mutex);bool parked=false;state->set=parked_set(me,parked);if(!parked){why="legacy registry not parked";return {};}
   borrowed_registry_held=true;state->active=true;if(!w.current(c)||!state->current(c)){why="legacy park changed";return {};}
   return NativeQuiescence([state](const Cpu*p){return state->current(p);},[state]{state->release();},true);
  }catch(...){why="borrowed legacy capture failed";return {};}
 }

 static std::optional<NativeQuiescence> acquire(Cpu*c,story_native_event_game_thread::Ticket ticket,int timeout_ms,std::string&why){
  why.clear();HostThread*me=t_self;uint32_t bottom=0,top=0;
  if(timeout_ms<1||timeout_ms>250||!c||!me||t_cpu!=c||c!=&me->cpu||c->thread!=me||me->service||!me->initialized.load(std::memory_order_acquire)||!me->started.load()||me->exited.load()||me->wst.load()!=kRunning||me->irq_off||!story_native_event_game_thread::verify(c,ticket)||!current_stack_bounds(c,bottom,top)||!owns_core(me,me->core)){why="native requester";return {};}
  if(story_native_stage_owner::current_thread_holds_lifetime_pin()){why="Stage lifetime pin held before native freeze";return {};}
  const Cpu saved=*c;auto state=std::make_shared<NativeFreezeState>();state->owner=me;state->cpu=c;state->ticket=ticket;state->core=me->core;state->previous_state=me->wst.load();
  {std::lock_guard freeze(g_frz_m);if(g_frozen||g_entry_parks.load()||!g_freeze_ownership.claim(detail::FreezeKind::Native,me,state->claim)){why="freeze already owned";return {};}g_frozen=true;g_frz_owner=me;g_freeze_success=false;state->active=true;}
  me->wst.store(kRequester);core_release(me);
  const auto start=std::chrono::steady_clock::now();const auto deadline=start+std::chrono::milliseconds(timeout_ms);
  try{for(;;){
   std::unique_lock registry(g_threads_mutex);bool parked=false;auto set=parked_set(me,parked);
   if(parked){
    state->registry=std::move(registry);state->set=std::move(set);
    {std::lock_guard freeze(g_frz_m);if(!g_freeze_ownership.current(state->claim)){why="freeze revoked";break;}g_freeze_success=true;g_entry_parks=0;}
    core_acquire(me);
    if(std::memcmp(c,&saved,sizeof(Cpu))||!state->current(c)){why="requester changed";break;}
    return NativeQuiescence([state](const Cpu*cpu){return state->current(cpu);},[state]{state->release();});
   }
   registry.unlock();const auto now=std::chrono::steady_clock::now();
   if(now>=deadline){why="guest threads not parked";break;}
   if(now-start>=std::chrono::milliseconds(std::min(10,timeout_ms/2))){g_entry_parks=1;for(int k=0;k<3;++k){std::lock_guard<std::mutex> lk(g_sched[k].m);if(g_sched[k].owner)g_sched[k].owner->cpu.preempt=1;}}  // (this fork: Cpu::preempt)
   std::this_thread::sleep_for(std::chrono::microseconds(200));
  }}catch(...){why="quiescence capture failed";}
  state->release();std::memcpy(c,&saved,sizeof(Cpu));return {};
 }
 static std::optional<QuiescenceWitness> legacy(Cpu*c){
  HostThread*me=t_self;const auto host=std::this_thread::get_id();if(!c||!me||t_cpu!=c||c!=&me->cpu||c->thread!=me||legacy_freeze_attempts.empty())return {};
  const auto claim=legacy_freeze_attempts.back();
  const auto owns=[me,claim]{return claim.kind==detail::FreezeKind::Legacy&&g_frozen&&g_frz_owner==me&&g_freeze_success&&g_freeze_ownership.current(claim)&&me->wst.load()==kRequester;};
  {std::lock_guard freeze(g_frz_m);if(!owns())return {};}
  std::unique_lock registry(g_threads_mutex,std::defer_lock);if(!borrowed_registry_held)registry.lock();bool parked=false;const auto set=parked_set(me,parked);if(!parked)return {};
  return QuiescenceWitness([c,me,host,claim,set](const Cpu*cpu){
   if(host!=std::this_thread::get_id()||cpu!=c||t_cpu!=c||t_self!=me||c->thread!=me||legacy_freeze_attempts.empty()||legacy_freeze_attempts.back()!=claim)return false;
   {std::lock_guard freeze(g_frz_m);if(!g_frozen||g_frz_owner!=me||!g_freeze_success||!g_freeze_ownership.current(claim)||me->wst.load()!=kRequester)return false;}
   std::unique_lock registry(g_threads_mutex,std::defer_lock);if(!borrowed_registry_held)registry.lock();std::lock_guard freeze(g_frz_m);bool parked=false;
   return g_frozen&&g_frz_owner==me&&g_freeze_success&&g_freeze_ownership.current(claim)&&parked_set(me,parked)==set&&parked;
  });
 }
};
std::optional<NativeQuiescence>try_native_quiescence(Cpu*c,story_native_event_game_thread::Ticket ticket,int timeout_ms,std::string&why){return NativeQuiescenceIssuer::acquire(c,ticket,timeout_ms,why);}
std::optional<NativeQuiescence>borrow_native_read_quiescence(Cpu*c,story_native_event_game_thread::Ticket t,const QuiescenceWitness&w,std::string&why){return NativeQuiescenceIssuer::borrow(c,t,w,why);}
std::optional<QuiescenceWitness>current_quiescence(Cpu*c){return NativeQuiescenceIssuer::legacy(c);}

}  // namespace threads

namespace {
struct ThreadRec {
    uint32_t guest;
    uint8_t started, exited, wst, wait_kind, woken, pad[3];
    int32_t suspend, prio, irq_off;
    uint32_t core, exit_value, entry, argc, argv, wait_obj;
    Cpu cpu;
};

// guest call chain of a parked thread: stack pointer, return address and the back chain of saved
// return addresses must be identical, so its host call stack is the same as the saved one
bool same_chain(const Cpu& cur, const Cpu& saved) {
    if (cur.r[1] != saved.r[1] || cur.lr != saved.lr) return false;
    uint32_t a = cur.r[1];
    for (int i = 0; i < 512; i++) {
        uint32_t na = ld32(a), nb = ss::snap_ld32(a);
        if (na != nb) return false;
        if (!na || na <= a || na - a > 0x100000) break;
        if (ld32(na + 4) != ss::snap_ld32(na + 4)) return false;
        a = na;
    }
    return true;
}

uint32_t owner_guest(const void* o, bool& ok) {
    if (!o) return 0;
    for (auto& [g, t] : g_threads)
        if (t == o) return g;
    ok = false;  // held by a host thread that is not a guest thread
    return 0;
}
HostThread* owner_host(uint32_t g) {
    if (!g) return nullptr;
    auto it = g_threads.find(g);
    return it == g_threads.end() ? nullptr : it->second;
}

template <class T>
std::vector<std::pair<uint32_t, T*>> sorted(ObjTable<T>& t) {
    std::vector<std::pair<uint32_t, T*>> v;
    std::lock_guard<std::mutex> lk(t.m);
    for (auto& [a, p] : t.map)
        if (p) v.push_back({a, p});
    std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.first < y.first; });
    return v;
}
}  // namespace

// all threads are parked (or this is a check without side effects)
bool threads_ss_save(ss::Writer& w, std::string& why) {
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    std::vector<ThreadRec> recs;
    for (auto& [g, t] : g_threads) {
        if (t->service) continue;
        ThreadRec r{};
        r.guest = g;
        r.started = t->started;
        r.exited = t->exited;
        r.wst = (uint8_t)t->wst.load();
        r.wait_kind = t->wait_kind;
        r.woken = t->woken;
        r.suspend = t->suspend;
        r.prio = t->prio;
        r.irq_off = t->irq_off;
        r.core = t->core;
        r.exit_value = t->exit_value;
        r.entry = t->entry;
        r.argc = t->argc;
        r.argv = t->argv;
        r.wait_obj = t->wait_obj;
        r.cpu = t->cpu;
        r.cpu.thread = nullptr;
        if (r.started && !r.exited && r.irq_off) {
            why = "thread " + threads::thread_name(t) + " has interrupts disabled";
            return false;
        }
        recs.push_back(r);
    }
    std::sort(recs.begin(), recs.end(), [](auto& a, auto& b) { return a.guest < b.guest; });
    w.u32((uint32_t)recs.size());
    for (auto& r : recs) w.pod(r);
    w.u32(g_next_id);

    bool ok = true;
    auto mx = sorted<HMutex>(g_mutexes);
    w.u32((uint32_t)mx.size());
    for (auto& [a, m] : mx) {
        std::lock_guard<std::mutex> l(m->m);
        w.u32(a);
        w.u32(owner_guest(m->owner, ok));
        w.u32((uint32_t)m->count);
        if (!ok) { why = "a guest mutex is held by a host thread"; return false; }
    }
    auto ev = sorted<HEvent>(g_events);
    w.u32((uint32_t)ev.size());
    for (auto& [a, e] : ev) {
        std::lock_guard<std::mutex> l(e->m);
        w.u32(a);
        w.u8(e->signaled);
        w.u8(e->auto_reset);
        w.u32((uint32_t)e->waiters.size());
        for (HostThread* t : e->waiters) w.u32(owner_guest(t, ok));
    }
    auto qs = sorted<HQueue>(g_queues);
    w.u32((uint32_t)qs.size());
    for (auto& [a, q] : qs) {
        std::lock_guard<std::mutex> l(q->m);
        w.u32(a);
        w.u32(q->capacity);
        w.u32((uint32_t)q->msgs.size());
        for (uint32_t k = 0; k < q->msgs.size(); k++) w.pod(q->msgs.at(k));
    }
    auto sq = sorted<HSleep>(g_sleepq);
    w.u32((uint32_t)sq.size());
    for (auto& [a, q] : sq) {
        std::lock_guard<std::mutex> l(q->m);
        w.u32(a);
        w.u32((uint32_t)q->waiters.size());
        for (HostThread* t : q->waiters) w.u32(owner_guest(t, ok));
    }
    auto rv = sorted<HRendezvous>(g_rdv);
    w.u32((uint32_t)rv.size());
    for (auto& [a, r] : rv) {
        std::lock_guard<std::mutex> l(r->m);
        w.u32(a);
        w.u32(r->cores.arrived);  // core mask (bit n = core n arrived)
    }
    {
        std::lock_guard<std::mutex> l(g_alarm_mutex);
        w.u32((uint32_t)g_alarm_queue.size());
        for (auto& [when, a] : g_alarm_queue) {
            w.u32(a.core);
            w.u32(a.guest);
            w.u64(timebase::to_guest(a.when));
            w.u64(a.period);
            w.u32(a.callback);
            w.u64(a.serial);
        }
        w.u32((uint32_t)g_alarm_serial.size());
        for (auto& [g, s] : g_alarm_serial) {
            w.u32(g);
            w.u64(s);
        }
        w.u64(g_next_serial);
    }
    w.u64(timebase::guest_now());
    return true;
}

// can the threads of this snapshot be put back into the current process? (all threads parked)
bool threads_ss_validate(ss::Reader r, std::string& why) {
    if (!ss::metadata::threads<ThreadRec>(r)) { why = "corrupt threads section"; return false; }
    return true;
}

bool threads_ss_check(ss::Reader r, std::string& why) {
    if (!threads_ss_validate(r,why)) return false;
    uint32_t n = r.u32();
    std::vector<ThreadRec> recs(n);
    for (auto& t : recs) r.bytes(&t, sizeof t);
    if (!r.ok) { why = "corrupt thread section"; return false; }
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    std::unordered_map<uint32_t, const ThreadRec*> by;
    for (auto& t : recs) by[t.guest] = &t;
    char buf[200];
    for (auto& s : recs) {
        auto it = g_threads.find(s.guest);
        HostThread* t = it == g_threads.end() ? nullptr : it->second;
        if (t && t->service) { snprintf(buf, sizeof buf, "thread %08X is a service thread here", s.guest); why = buf; return false; }
        bool live_s = s.started && !s.exited;
        if (!t) {
            if (!live_s && !s.exited) continue;  // created but not started: recreated on load
            snprintf(buf, sizeof buf, "thread %08X (running in the save) does not exist yet", s.guest);
            why = buf;
            return false;
        }
        bool live_t = t->started && !t->exited;
        if (s.started != t->started || (live_s != live_t)) {
            snprintf(buf, sizeof buf, "thread %s: %s in the save, %s now", threads::thread_name(t).c_str(),
                     !s.started ? "not started" : s.exited ? "exited" : "running", !t->started ? "not started" : t->exited ? "exited" : "running");
            why = buf;
            return false;
        }
        if (!live_s) continue;
        int wst = t->wst.load();
        if (s.wst != wst) {
            snprintf(buf, sizeof buf, "thread %s: %s in the save, %s now", threads::thread_name(t).c_str(),
                     s.wst == kRequester ? "main loop" : "waiting", wst == kRequester ? "main loop" : "waiting");
            why = buf;
            return false;
        }
        if (s.wst == kParked && (s.wait_kind != t->wait_kind || s.wait_obj != t->wait_obj)) {
            snprintf(buf, sizeof buf, "thread %s waits on %u:%08X in the save, %u:%08X now", threads::thread_name(t).c_str(),
                     s.wait_kind, s.wait_obj, t->wait_kind, t->wait_obj);
            why = buf;
            return false;
        }
        if (!same_chain(t->cpu, s.cpu)) {
            snprintf(buf, sizeof buf, "thread %s is at a different place (lr %08X sp %08X, saved lr %08X sp %08X)",
                     threads::thread_name(t).c_str(), t->cpu.lr, t->cpu.r[1], s.cpu.lr, s.cpu.r[1]);
            why = buf;
            return false;
        }
    }
    for (auto& [g, t] : g_threads) {
        if (t->service || !t->started || t->exited || by.count(g)) continue;
        why = "thread " + threads::thread_name(t) + " was created after the save and is running";
        return false;
    }
    return true;
}

// put the threads and HLE objects back (all threads parked, guest memory already restored)
void threads_ss_load(ss::Reader& r) {
    uint32_t n = r.u32();
    std::vector<ThreadRec> recs(n);
    for (auto& t : recs) r.bytes(&t, sizeof t);
    uint16_t next_id = (uint16_t)r.u32();
    {
        std::lock_guard<std::mutex> lk(g_threads_mutex);
        g_next_id = std::max(g_next_id, next_id);
        for (auto& s : recs) {
            auto it = g_threads.find(s.guest);
            HostThread* t;
            if (it == g_threads.end()) {  // created but not started in the save
                t = new HostThread();
                t->guest = s.guest;
                g_threads[s.guest] = t;
            } else {
                t = it->second;
            }
            if (!t->started) {
                t->entry = s.entry;
                t->argc = s.argc;
                t->argv = s.argv;
            }
            std::lock_guard<std::mutex> l(t->m);
            void* self = t->cpu.thread;
            t->cpu = s.cpu;
            t->cpu.thread = t;
            t->cpu.main_thread = t->is_main ? 1 : 0;  // (not the saved byte)
            t->cpu.core = t->holds_core ? t->held_core : s.core;
            t->suspend = s.suspend;
            t->prio = s.prio;
            t->core = s.core;
            t->exit_value = s.exit_value;
            t->woken = s.woken;
            t->initialized.store(true, std::memory_order_release);
            (void)self;
        }
    }
    uint32_t cnt = r.u32();
    std::unordered_map<uint32_t, std::pair<uint32_t, int>> mxs;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), o = r.u32(), c = r.u32();
        mxs[a] = {o, (int)c};
    }
    for (auto& [a, m] : sorted<HMutex>(g_mutexes)) {
        std::lock_guard<std::mutex> l(m->m);
        m->owner = nullptr;
        m->count = 0;
    }
    for (auto& [a, v] : mxs) {
        HMutex* m = g_mutexes.get(a);
        std::lock_guard<std::mutex> l(m->m);
        std::lock_guard<std::mutex> lk(g_threads_mutex);
        m->owner = owner_host(v.first);
        m->count = m->owner ? v.second : 0;
    }
    cnt = r.u32();
    for (auto& [a, e] : sorted<HEvent>(g_events)) {
        std::lock_guard<std::mutex> l(e->m);
        e->signaled = false;
        e->waiters.clear();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32();
        uint8_t sig = r.u8(), ar = r.u8();
        HEvent* e = g_events.get(a);
        std::lock_guard<std::mutex> l(e->m);
        e->signaled = sig;
        e->auto_reset = ar;
        uint32_t nw = r.u32();
        for (uint32_t k = 0; k < nw && r.ok; k++) {
            uint32_t g = r.u32();
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            if (HostThread* t = owner_host(g)) e->waiters.push_back(t);
        }
    }
    cnt = r.u32();
    for (auto& [a, q] : sorted<HQueue>(g_queues)) {
        std::lock_guard<std::mutex> l(q->m);
        q->msgs.clear();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), cap = r.u32(), nm = r.u32();
        HQueue* q = g_queues.get(a);
        std::lock_guard<std::mutex> l(q->m);
        q->capacity = cap;
        q->msgs.reset(cap);
#ifdef NEXO_GENERIC
        // Guest memory is restored first. Reattach the saved buffer and
        // preserve the ring's original head without changing snapshot format.
        q->systemAddress = a;
        if (cap && HQueue::valid_queue(a) && q->ready(a) && ld32(a + 0x34) < cap) {
            q->msgs.head = ld32(a + 0x34);
        } else {
            q->capacity = 0;
            q->msgs.reset(0);
        }
#endif
        for (uint32_t k = 0; k < nm && r.ok; k++) {
            auto m = r.pod<std::array<uint32_t, 4>>();
            if (!q->msgs.full()) q->msgs.push_back(m);
        }
#ifdef NEXO_GENERIC
        if (q->capacity) q->publish();
#endif
    }
    cnt = r.u32();
    for (auto& [a, q] : sorted<HSleep>(g_sleepq)) {
        std::lock_guard<std::mutex> l(q->m);
        q->waiters.clear();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), nw = r.u32();
        HSleep* q = g_sleepq.get(a);
        std::lock_guard<std::mutex> l(q->m);
        for (uint32_t k = 0; k < nw && r.ok; k++) {
            uint32_t g = r.u32();
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            if (HostThread* t = owner_host(g)) q->waiters.push_back(t);
        }
    }
    cnt = r.u32();
    for (auto& [a, x] : sorted<HRendezvous>(g_rdv)) {
        std::lock_guard<std::mutex> l(x->m);
        x->cores.reset();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), arrived = r.u32();
        HRendezvous* x = g_rdv.get(a);
        std::lock_guard<std::mutex> l(x->m);
        x->cores.arrived = arrived & threads::RendezvousCores::kCoreMask;
    }
    // alarms; the guest clock continues from the saved time
    uint64_t saved_now;
    {
        std::lock_guard<std::mutex> l(g_alarm_mutex);
        std::vector<Alarm> alarms(r.u32());
        for (auto& a : alarms) {
            a.core = r.u32();
            a.guest = r.u32();
            a.when = r.u64();  // guest time (converted below)
            a.period = r.u64();
            a.callback = r.u32();
            a.serial = r.u64();
        }
        g_alarm_serial.clear();
        uint32_t ns = r.u32();
        for (uint32_t i = 0; i < ns && r.ok; i++) {
            uint32_t g = r.u32();
            g_alarm_serial[g] = r.u64();
        }
        g_next_serial = std::max(g_next_serial, r.u64());
        saved_now = r.u64();
        timebase::set_guest_now(saved_now);
        g_alarm_queue.clear();
        for (auto& a : alarms) {
            a.when = timebase::to_host(a.when);
            g_alarm_queue.emplace(a.when, a);
        }
        if (!g_alarm_queue.empty() && !g_alarm_thread_started) {
            g_alarm_thread_started = true;
            host::start_thread(alarm_thread, 4 << 20);
        }
    }
    g_alarm_cv.notify_all();
    g_tick.notify();
    // parked threads re-check their conditions against the restored objects
    auto wake = [](auto& table) {
        std::lock_guard<std::mutex> lk(table.m);
        for (auto& [a, o] : table.map)
            if (o) {
                { std::lock_guard<std::mutex> l(o->m); }
                if constexpr (requires { o->cv; }) o->cv.notify_all();
                else {  // HQueue
                    o->notEmpty.notify_all();
                    o->notFull.notify_all();
                }
            }
    };
    wake(g_mutexes);
    wake(g_events);
    wake(g_queues);
    wake(g_sleepq);
    wake(g_rdv);
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    for (auto& [g, t] : g_threads) {
        { std::lock_guard<std::mutex> l(t->m); }
        t->cv.notify_all();
    }
}

namespace threads {
}  // namespace threads

static void thread_dump_loop(int secs) {
    host::set_thread_name("thread dump");
    static const char* kinds[] = {"-", "mutex", "event", "msg-send", "msg-recv", "sleepq", "join", "rdv", "sleep", "service", "entry"};
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(secs));
        std::lock_guard<std::mutex> lk(g_threads_mutex);
        std::string out;
        for (auto& [g, t] : g_threads) {
            if (!t->started || t->exited) continue;
            char buf[200];
            int w = t->wst.load();
            snprintf(buf, sizeof buf, "\n   %-32s %s %s %08X lr %08X sp %08X core %u%s", threads::thread_name(t).c_str(),
                     w == kRunning ? "RUN " : w == kParked ? "park" : "REQ ", t->wait_kind < 11 ? kinds[t->wait_kind] : "?", t->wait_obj,
                     t->cpu.lr, t->cpu.r[1], t->core, t->holds_core ? " (holds core)" : "");
            out += buf;
        }
        LOG("[threads]%s", out.c_str());
    }
}

// loading: threads saved at a function entry park when they get there again
void threads_ss_targets(ss::Reader r) {
    uint32_t n = r.u32();
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    for (auto& [g, t] : g_threads) t->has_target = false;
    for (uint32_t i = 0; i < n && r.ok; i++) {
        ThreadRec s = r.pod<ThreadRec>();
        if (s.wst != kParked || s.wait_kind != W_ENTRY) continue;
        auto it = g_threads.find(s.guest);
        if (it == g_threads.end()) continue;
        HostThread* t = it->second;
        t->tgt_fn = s.wait_obj;
        t->tgt_r1 = s.cpu.r[1];
        t->tgt_lr = s.cpu.lr;
        t->has_target = true;
    }
}
