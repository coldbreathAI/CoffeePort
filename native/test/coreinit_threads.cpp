// Linux, from the project root:
// g++ -std=c++20 -O2 -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections -Inative/include -Inative/src native/test/coreinit_threads.cpp native/src/game_clock.cpp native/src/hle/os_time.cpp -o /tmp/coreinit_test
// WWHD_NO_SCHED=1 /tmp/coreinit_test
// Execute production handlers without the guest loader, shader or audio runtime.
#define NEXO_GENERIC 1
#include <cassert>
#include "runtime.h"
#undef HLE
#define HLE(lib, name) static void imp_##lib##_##name(Cpu* c)
#include "threads.cpp"
#include "hle/coreinit_mem.cpp"

bool g_trace_hle = false;
void log_msg(const char*, ...) {}
namespace gx2 { void publish_staged() {} }
// The host-only locked-cache test does not run a GPU write watcher.
namespace wwatch { void hint(uint32_t, uint32_t) {} }
namespace rprof { uint64_t thread_cpu_ns() { return 0; } }
namespace mem {
std::string read_cstr(uint32_t) { return {}; }
uint32_t runtime_alloc(uint32_t size, uint32_t align) {
    static uint32_t p = kMem2Start + 0x10000;
    const uint32_t address = (p + align - 1) & ~(align - 1);
    p = address + size;
    assert(p < kMem2Start + 0x20000);
    return address;
}
}

static uint32_t call(Cpu& c, PpcFunc fn, uint32_t a, uint32_t b = 0, uint32_t d = 0) {
    c.r[3] = a;
    c.r[4] = b;
    c.r[5] = d;
    fn(&c);
    return c.r[3];
}

static void pair64(Cpu& cpu, int reg, uint64_t x) {
    cpu.r[reg] = uint32_t(x >> 32);
    cpu.r[reg + 1] = uint32_t(x);
}

static void atomic_test() {
    constexpr uint32_t target = mem::kMem2Start, old = target + 16;
    Cpu cpu{};
    st64(target, 0x123456789abcdef0ull);
    cpu.r[3] = target;
    cpu.r[4] = 0xAAAA5555; // ABI padding
    pair64(cpu, 5, 0x123456789abcdef0ull);
    pair64(cpu, 7, 0xabcdef0123456789ull);
    cpu.r[9] = old;
    imp_coreinit_OSCompareAndSwapAtomicEx64(&cpu);
    assert(cpu.r[3] == 1 && ld64(old) == 0x123456789abcdef0ull && ld32(target) == 0xabcdef01u);
    cpu.r[3] = target;
    imp_coreinit_OSCompareAndSwapAtomicEx64(&cpu);
    assert(cpu.r[3] == 0 && ld64(old) == 0xabcdef0123456789ull);
    cpu.r[3] = target;
    pair64(cpu, 5, UINT64_MAX);
    imp_coreinit_OSSwapAtomic64(&cpu);
    assert(ld64(target) == UINT64_MAX && arg64(&cpu, 3) == 0xabcdef0123456789ull);
    cpu.r[3] = target;
    pair64(cpu, 5, 1);
    imp_coreinit_OSAddAtomic64(&cpu);
    assert(ld64(target) == 0 && arg64(&cpu, 3) == UINT64_MAX);
    cpu.r[3] = UINT32_MAX - 2;
    imp_coreinit_OSAddAtomic64(&cpu);
    assert(arg64(&cpu, 3) == 0);
    for (uint32_t p : {target, target + 4}) {
        st64(p, 0);
        std::thread workers[4];
        for (auto& worker : workers) worker = std::thread([p] {
            Cpu c{};
            pair64(c, 5, 1);
            for (int i = 0; i < 10000; ++i) {
                c.r[3] = p;
                imp_coreinit_OSAddAtomic64(&c);
            }
        });
        for (auto& worker : workers) worker.join();
        assert(ld64(p) == 40000);
    }
}

static void sync_test() {
    constexpr uint32_t sem = mem::kMem2Start + 0x80, cond = sem + 0x20, mx = cond + 0x20;
    Cpu c{};
    call(c, imp_coreinit_OSInitSemaphore, sem, 1);
    assert(ld32(sem) == 0x73506852 && ld32(sem + 0x18) == sem);
    assert(call(c, imp_coreinit_OSTryWaitSemaphore, sem) == 1);
    assert(call(c, imp_coreinit_OSTryWaitSemaphore, sem) == 0);
    assert(call(c, imp_coreinit_OSGetSemaphoreCount, sem) == 0 && ld32(sem + 0x0C) == 0);
    std::atomic<int> state{0};
    std::thread waiter([&] {
        Cpu cpu{};
        ++state;
        assert(call(cpu, imp_coreinit_OSWaitSemaphore, sem) == 1);
        ++state;
    });
    while (!state) std::this_thread::yield();
    assert(state == 1 && call(c, imp_coreinit_OSSignalSemaphore, sem) == 0);
    waiter.join();
    assert(state == 2 && call(c, imp_coreinit_OSGetSemaphoreCount, sem) == 0);
    call(c, imp_coreinit_OSInitCond, cond);
    call(c, imp_coreinit_OSInitMutex, mx);
    assert(ld32(cond) == 0x634E6456 && ld32(cond + 0x14) == cond);
    call(c, imp_coreinit_OSSignalCond, cond);
    const int n = 4;
    state = 0;
    std::thread waits[n];
    for (auto& worker : waits) worker = std::thread([&] {
        Cpu cpu{};
        mutex_lock(&cpu, mx);
        mutex_lock(&cpu, mx);
        ++state;
        call(cpu, imp_coreinit_OSWaitCond, cond, mx);
        auto* mutex = g_mutexes.get(mx);
        assert(mutex->owner == &cpu && mutex->count == 2);
        ++state;
        mutex_unlock(mx);
        mutex_unlock(mx);
    });
    while (state < n) std::this_thread::yield();
    mutex_lock(&c, mx);
    assert(state == n);
    call(c, imp_coreinit_OSSignalCond, cond);
    mutex_unlock(mx);
    for (auto& worker : waits) worker.join();
    assert(state == n * 2);

    Cpu other{};
    const auto slot = call(c, imp_coreinit___ghs_flock_ptr, 0);
    call(c, imp_coreinit___ghs_flock_create, slot);
    assert(ld32(slot) == 0xC0FFEE10 && call(other, imp_coreinit___ghs_flock_ptr, 0) == slot);
    assert(call(c, imp_coreinit___ghs_ftrylock_file, ld32(slot)) == 0);
    assert(call(other, imp_coreinit___ghs_ftrylock_file, ld32(slot)) != 0);
    call(c, imp_coreinit___ghs_funlock_file, ld32(slot));
    assert(call(other, imp_coreinit___ghs_ftrylock_file, ld32(slot)) == 0);
    call(other, imp_coreinit___ghs_funlock_file, ld32(slot));
}

static void time_test() {
    constexpr uint32_t tm = mem::kMem2Start + 0x200;
    Cpu cpu{};
    auto ticks = [&] {
        call(cpu, imp_coreinit_OSCalendarTimeToTicks, tm);
        return int64_t(arg64(&cpu, 3));
    };
    st32(tm + 12, 1);
    st32(tm + 20, 2000);
    assert(ticks() == 0);
    st32(tm + 12, 0);
    assert(ticks() == -os_time::kSecondsPerDay * os_time::kTicksPerSec);
    st32(tm + 12, 29);
    st32(tm + 16, 1);
    st32(tm + 32, 500);
    st32(tm + 36, 64);
    auto result = os_time::to_calendar(ticks());
    assert(result.year == 2000 && result.mon == 1 && result.mday == 29);
    assert(result.msec == 500 && result.usec == 64);
    st32(tm + 20, INT32_MAX);
    assert(ticks() == INT64_MAX);
    constexpr uint32_t a = tm + 0x100, b = a + 0x100;
    st32(a + 0x10, 7);
    st32(b + 0x10, 1);
    g_alarm_queue.emplace(1, Alarm{0,a,1,1,0,1});
    g_alarm_queue.emplace(2, Alarm{1,b,2,0,0,2});
    g_alarm_queue.emplace(3, Alarm{1,b,3,0,0,3});
    g_alarm_serial[a] = 1;
    g_alarm_serial[b] = 3;
    call(cpu, imp_coreinit_OSCancelAlarms, 7);
    assert(!g_alarm_serial[a] && g_alarm_serial[b] == 3 && g_alarm_queue.size() == 1);
    call(cpu, imp_coreinit_OSCancelAlarms, 1);
    assert(g_alarm_queue.empty() && !g_alarm_serial[b]);
}

static void message_test() {
    Cpu c{};
    const uint32_t q = call(c, imp_coreinit_OSGetSystemMessageQueue, 0);
    assert(q && q == call(c, imp_coreinit_OSGetSystemMessageQueue, 0));
    constexpr uint32_t m = mem::kMem2Start + 0x500;
    assert(ld32(q) == 0x6D536751 && ld32(q + 0x30) == 16);
    assert(!call(c, imp_coreinit_OSReceiveMessage, q, m));
    st32(m, 1);
    assert(call(c, imp_coreinit_OSSendMessage, q, m));
    st32(m, 2);
    assert(call(c, imp_coreinit_OSSendMessage, q, m, 2));
    assert(ld32(q + 0x38) == 2 && ld32(ld32(q + 0x2C) + 16 * ld32(q + 0x34)) == 2);
    assert(call(c, imp_coreinit_OSReceiveMessage, q, m) && ld32(m) == 2);
    assert(call(c, imp_coreinit_OSReceiveMessage, q, m) && ld32(m) == 1);
    assert(ld32(q + 0x38) == 0);
}

static void thread_test() {
    Cpu c{};
    constexpr uint32_t p = mem::kMem2Start + 0x1000;
    HostThread t;
    t.guest = p;
    t.entry = 0x02001000;  // A thread with no guest entry cannot be joined.
    g_threads[p] = &t;
    assert(!call(c, imp_coreinit_OSIsThreadTerminated, p));
    assert(call(c, imp_coreinit_OSSuspendThread, p) == 1 && t.suspend == 2);
    assert(ld32(p + osthread::kSuspend) == 2);
    t.started = true;
    t_self = &t;
    t.suspend = 0;
    t.suspendRequested = false;
    std::thread wake([&] {
        while (!t.suspendRequested.load()) std::this_thread::yield();
        Cpu other{};
        call(other, imp_coreinit_OSCancelThread, p);
    });
    bool cancelled = false;
    try { call(c, imp_coreinit_OSSuspendThread, p); }
    catch (GuestExit ex) { cancelled = ex.value == UINT32_MAX; }
    wake.join();
    assert(cancelled && !t.suspendRequested && t.suspend == 0);
    t_self = nullptr;
    t.cancelRequested = false;
    assert(call(c, imp_coreinit_OSSetThreadPriority, p, 3) && t.prio == 3);
    assert(!call(c, imp_coreinit_OSSetThreadPriority, p, 32));
    assert(call(c, imp_coreinit_OSGetThreadPriority, p) == 3);
    std::thread joining([&] {
        Cpu c2{};
        assert(!call(c2, imp_coreinit_OSJoinThread, p));
    });
    call(c, imp_coreinit_OSDetachThread, p);
    joining.join();
    assert(t.detached && (ld8(p + osthread::kAttr) & 8));
    HostThread ended;
    ended.guest = p;
    ended.entry = t.entry;
    g_threads[p] = &ended;
    ended.exited = true;
    assert(call(c, imp_coreinit_OSIsThreadTerminated, p));
    ended.exit_value = 27;
    assert(call(c, imp_coreinit_OSJoinThread, p, p + 4) && ld32(p + 4) == 27);
    assert(!call(c, imp_coreinit_OSJoinThread, p, p + 4));
    g_threads.erase(p);
}

static void locked_cache_test() {
    Cpu c{};
    const uint32_t base = cafe_lc::base(1);
    void* memory = mmap(mem::ptr(base), cafe_lc::capacity, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(memory == mem::ptr(base));
    const uint32_t addr = mem::kMem2Start + 0x3000;
    assert(call(c, imp_coreinit_OSGetForegroundBucket, addr, addr+4));
    assert(ld32(addr)==mem::kFgBucket && ld32(addr+4)==mem::kFgBucketSize);
    assert(call(c, imp_coreinit_LCAlloc, 0x4000) == base);
    assert(!call(c, imp_coreinit_LCAlloc, 1));
    assert(call(c, imp_coreinit_LCDealloc, base+512) == UINT32_MAX);
    assert(call(c, imp_coreinit_LCEnableDMA, 0));
    for (unsigned i=0;i<4096;++i) st8(addr+i, uint8_t(i*7+1));
    assert(call(c, imp_coreinit_LCLoadDMABlocks, base, addr, 0) == 0);
    assert(call(c, imp_coreinit_LCStoreDMABlocks, addr+4096, base, 128) == 0);
    assert(!memcmp(mem::ptr(addr), mem::ptr(addr+4096), 4096));
    assert(call(c, imp_coreinit_LCLoadDMABlocks, base-32, addr, 1) == UINT32_MAX);
    assert(call(c, imp_coreinit_LCStoreDMABlocks, addr, base+0x3fe0, 2) == UINT32_MAX);
    assert(call(c, imp_coreinit_LCDealloc, base) == 0);
    assert(call(c, imp_coreinit_LCDisableDMA, 0) == 0);
    assert(!munmap(memory, cafe_lc::capacity));
}

int main() {
    alarm(20);
    void* memory = mmap(mem::ptr(mem::kMem2Start), 0x20000, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(memory == mem::ptr(mem::kMem2Start));
    atomic_test();
    sync_test();
    time_test();
    message_test();
    thread_test();
    locked_cache_test();
    assert(!munmap(memory, 0x20000));
    puts("PASS: coreinit atomics, semaphore, recursive condition, stdio, time, alarms, queue, priority and detach");
}
