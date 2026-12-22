// Synthetic service fixtures. tests/test_coreinit_services.py supplies the
// runtime's actual Cpu helpers, memory code and synchronization initializers.
#define NOMINMAX
#define NEXO_GENERIC 1
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
#include "ppc.h"
#include "os_time.h"

#define HLE(lib, fn) static void hle_impl_##lib##_##fn(Cpu* c)
#define LOG(...) ((void)0)
#define TRACE(...) ((void)0)
struct GuestFatal {};
[[noreturn]] static void fatal(const char*, ...) { throw GuestFatal{}; }
struct GuestExit { uint32_t value; };
extern "C" const unsigned nexo_code_end = 0x05000000;
static thread_local void* jump;
static thread_local uint64_t jump_scope;
extern "C" void** nexo_context_slot() { return &jump; }
extern "C" uint64_t nexo_context_scope() { return jump_scope; }
namespace dispatch {
static std::map<uint32_t, PpcFunc> entries;
uint32_t register_host(PpcFunc fn, const char*) {
    const auto p = 0x30000 + 4 * uint32_t(entries.size());
    entries[p] = fn;
    return p;
}
PpcFunc lookup(uint32_t p) { auto it = entries.find(p); return it != entries.end() ? it->second : nullptr; }
}
extern "C" void ppc_dispatch(Cpu* c) {
    auto fn = dispatch::lookup(c->pc);
    assert(fn);
    fn(c);
}
static uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args = {}) {
    const auto sp = c->r[1], lr = c->lr;
    c->r[1] -= 0x40;
    c->lr = 0;
    c->pc = fn;
    std::copy(args.begin(), args.end(), c->r + 3);
    ppc_dispatch(c);
    c->r[1] = sp;
    c->lr = lr;
    return c->r[3];
}
template<class T> struct ObjTable {
    std::map<uint32_t, T> values;
    T* get(uint32_t p) { return &values[p]; }
};
struct HEvent {
    std::mutex m;
    std::condition_variable cv;
    void* owner;
    uint32_t count;
    bool signaled, auto_reset;
};
static ObjTable<HEvent> g_events, g_sleepq;
static bool g_trace_msg;
struct HMutex;
struct HostThread {
    std::vector<std::pair<HMutex*,uint32_t>> owned_mutexes;
    std::mutex m;
    std::atomic<bool> exited{false}, cleaning{false}, cancelRequested{false};
    uint32_t core = 1, guest = 0x81000;
    std::atomic<bool> cancelDisabled{false}, started{true};
    uint32_t schedulerDepth = 0, stack_bottom = 0, stack_top = 0;
    bool schedulerLocked = false;
    bool stack_bounds_valid = false;
    std::atomic<uint32_t> quantumUs{500};
    int suspend = 1, irq_off = 0;
    bool holds_core = true, service = false;
    bool is_main = false;
    uint32_t argc = 0, argv = 0;
    std::atomic<bool> initialized{true};
    uint64_t run_id = 1;
    Cpu cpu{};
};
static thread_local HostThread thread;
static thread_local HostThread* t_self = &thread;
static HostThread* host_thread(uint32_t p) { return t_self && t_self->guest == p ? t_self : nullptr; }
namespace threads { static uint32_t current_thread() { return t_self ? t_self->guest : 0; } }
static unsigned preempts;
extern "C" void ppc_preempt(Cpu*) { ++preempts; }
static std::atomic<int> waiting{0};
struct BlockingScope {
    BlockingScope() { ++waiting; }
    ~BlockingScope() { --waiting; }
};
namespace timebase { constexpr uint64_t kTicksPerSec = 62156250; static uint64_t ticks; uint64_t guest_now() { return ticks; } }
namespace threads { static uint32_t current_core() { return t_self->core; } }
namespace wwatch { static void hint(uint32_t, uint32_t) {} }
namespace os_time {
static std::atomic<int64_t> g_bias{0};
static void init_bias() {}
uint64_t now() { return timebase::guest_now() + uint64_t(g_bias.load()); }
uint64_t to_guest(uint64_t t) { return t; }
}
namespace timebase {
static uint64_t to_host(uint64_t t) { return t; }
static uint64_t simulation_now() { return ticks; }
}
enum { W_COND, W_MUTEX, W_SLEEPQ };
template<class Pred>
static bool park_wait(std::unique_lock<std::mutex>& lock, std::condition_variable& cv, Pred pred, int, uint32_t) {
    BlockingScope scope;
    cv.wait(lock, pred);
    return true;
}
static std::mutex g_threads_mutex, g_alarm_mutex;
static std::condition_variable g_alarm_cv;
static std::unordered_map<uint32_t, HostThread*> g_threads;
static std::unordered_map<uint32_t, uint64_t> g_alarm_serial, g_alarm_fired;
struct Alarm;
static std::multimap<uint64_t, Alarm> g_alarm_queue;
static uint64_t g_next_serial = 1;
static bool g_alarm_thread_started = true;
static void alarm_thread() { std::abort(); }
namespace host { static void start_thread(void(*)(), size_t) { std::abort(); } }
static struct { void notify() {} } g_tick;
static uint32_t woken;
static void os_wakeup_thread_queue(uint32_t p) { woken = p; }
#include "services.inc"
namespace mem { std::string read_cstr(uint32_t p) { return reinterpret_cast<char*>(ptr(p)); } }
static std::string captured;
static void report(const std::string& text) { captured = text; }
namespace threads {
bool current_stack_bounds(const Cpu*, uint32_t& low, uint32_t& high) {
    low = 0x18000; high = 0x21000;
    return true;
}
}
struct Import { uint32_t addr; const char *lib, *name; int is_func=0; };
constexpr Import g_recomp_imports[] = {{0xc0010000, "os", "test"}};
constexpr unsigned g_recomp_import_count = 1;
#include "extensions.inc"
#include "coreinit_drivers.inc"

static uint32_t invoke(PpcFunc fn, std::initializer_list<uint32_t> args) {
    auto* c = &thread.cpu;
    std::copy(args.begin(), args.end(), c->r + 3);
    fn(c);
    return c->r[3];
}
#define CALL(fn, ...) invoke(hle_impl_coreinit_##fn, {__VA_ARGS__})

constexpr uint32_t a = 0x10000, b = 0x10400, d = 0x10800, sp = 0x20000;
static int progress;
static int jump_main, jump_child;
extern "C" [[noreturn]] void nexo_context_missing(Cpu*) { throw GuestFatal{}; }
extern "C" void f_02001000(Cpu*);
extern "C" void f_02002000(Cpu*);
extern "C" void f_02003000(Cpu*);
extern "C" void f_02004000(Cpu*);
extern "C" void f_02005000(Cpu*);
extern "C" void f_02006000(Cpu*);
extern "C" void f_02007000(Cpu*);
extern "C" void f_02008000(Cpu*);
extern "C" void f_02009000(Cpu*);
extern "C" void f_0200B000(Cpu*);
extern "C" void f_0200C000(Cpu*);
extern "C" void f_0200D000(Cpu*);
extern "C" void ppc_icall_miss(Cpu* c, uint64_t*) { ppc_dispatch(c); }
#define ENTRY(name) extern "C" void imp_coreinit_##name(Cpu* c) { hle_impl_coreinit_##name(c); }
ENTRY(OSSaveCoroutine)
ENTRY(OSSaveContext)
ENTRY(OSLoadCoroutine)
ENTRY(OSLoadContext)
ENTRY(__OSSetAndLoadContext)
#undef ENTRY

extern "C" void edit_registers(Cpu* c) {
    st32(a + 8 + 3*4, 17);
    c->r[1] = sp - 1024;
    c->r[31] = 0;
    c->f[14] = {0, 0};
    c->gqr[7] = 0;
    c->ctr = 0;
    ppc_mtcrf(c, 0xff, 0);
    ppc_mtxer(c, 0);
    if (c->r[5] == 2) st32(a + 0x98, 0x0200100c);
    if (c->r[5] == 3) st32(a + 12, sp - 8);
}
static void continuations() {
    auto& c = thread.cpu;
    for (unsigned mode = 0; mode < 4; ++mode) {
        CALL(OSSetCurrentContext,0);
        c.r[1] = sp;
        c.r[5] = mode;
        c.r[31] = 51;
        c.f[14] = {7.25, -9.5};
        c.gqr[7] = 231;
        c.ctr = 0x02004000;
        ppc_mtcrf(&c, 0xff, 0x11112222);
        ppc_mtxer(&c, 0xe0000065);
        try {
            f_02001000(&c);
            assert(mode < 2);
            assert(c.r[1] == sp && c.r[31] == 51 && c.ctr == 0x02004000);
            assert(c.f[14].ps0 == 7.25 && c.f[14].ps1 == -9.5 && c.gqr[7] == 231);
            assert(ppc_mfcr(&c) == 0x11112222 && ppc_mfxer(&c) == 0xe0000065);
            assert(c.pc == 0x02001004 && c.lr == c.pc);
            assert(CALL(OSGetCurrentContext) == (mode ? a : thread.guest));
        } catch (const GuestFatal&) { assert(mode >= 2); }
        assert(!jump && !cafe_resume::pending);
        // A matching guest image alone may never revive a returned C frame.
        try { f_02004000(&c); assert(false); } catch (const GuestFatal&) {}
    }
    CALL(OSSetCurrentContext,0);
    c.r[1] = sp;
    c.r[31] = 51;
    dispatch::entries[0x02003000] = f_02003000;
    CALL(OSInitCoroutine,b,0x02003000,sp - 0x400);
    f_02002000(&c);
    assert(!jump && !cafe_resume::pending);
    assert(c.r[3] == 6 && c.r[31] == 51 && c.r[1] == sp);
    assert(cafe_coroutine::stack_count == 1);
    ++jump_scope;
    try { f_02008000(&c); assert(false); } catch (const GuestFatal&) {}
    --jump_scope;
    assert(cafe_coroutine::stack_count == 1);
    CALL(OSInitCoroutine,b,0x02003000,sp - 0x400);
    assert(!cafe_coroutine::stack_count);
    dispatch::entries[0x02007000] = f_02007000;
    CALL(OSInitContext,b,0x02007000,sp - 0x400);
    st32(b + 8 + 3*4, 91);
    f_02006000(&c);
    assert(CALL(OSGetCurrentContext) == a);
    assert(!jump && !cafe_resume::pending && cafe_coroutine::stack_count == 1);
    cafe_coroutine::reset();
    assert(!cafe_coroutine::stack_count);
}
static void indirect_context() {
    auto& c = thread.cpu;
    c.r[1] = sp;
    c.r[31] = 78;
    c.ctr = 0xc0000010;
    dispatch::entries[c.ctr] = imp_coreinit_OSSaveContext;
    dispatch::entries[0xc0000020] = imp_coreinit_OSLoadContext;
    dispatch::entries[0xc0000030] = imp_coreinit___OSSetAndLoadContext;
    dispatch::entries[0xc2000000] = imp_coreinit_OSSaveCoroutine;
    dispatch::entries[0xc2000008] = imp_coreinit_OSLoadCoroutine;
    PpcFunc fn = nullptr;
    assert(!nexo_context_indirect(0xc0000021, &fn) && !fn);
    assert(!nexo_context_indirect(0xc0000040, &fn) && !fn);
    assert(nexo_context_indirect(0xc0000030, &fn)==3 && fn==imp_coreinit___OSSetAndLoadContext);
    f_02009000(&c);
    assert(c.r[1]==sp && c.r[31]==78 && c.lr==0x02009004 && !jump);
    f_0200B000(&c);
    assert(c.r[3]==99 && c.lr==0x0200b004 && !jump);
    c.ctr=0xc2000000;
    f_0200C000(&c);
    assert(c.r[3]==23 && c.r[30]==19999 && !jump);
    for(auto at:{0x02003000u,0xc2000030u}){
        dispatch::entries[at]=[](Cpu* cpu){cpu->r[3]=17;};
        c.ctr=at;
        f_02009000(&c);
        assert(c.r[3]==17 && !jump);
    }
}
static void calendar_dates() {
    const auto put=[](uint32_t year,uint32_t month,uint32_t day,uint32_t hour,uint32_t minute,uint32_t second) {
        st32(a,second);st32(a+4,minute);st32(a+8,hour);
        st32(a+12,day);st32(a+16,month);st32(a+20,year);
    };
    st32(a+24,0xface);st32(a+28,0xdead);st32(a+32,999);st32(a+36,999);
    put(1970,0,1,0,0,0);
    assert(!CALL(__OSCalendarTimeToPOSIXTime,a));
    put(1969,11,31,23,59,59);
    assert(CALL(__OSCalendarTimeToPOSIXTime,a)==UINT32_MAX);
    put(2000,1,29,12,34,56);
    assert(CALL(__OSCalendarTimeToPOSIXTime,a)==951827696);
    put(2038,0,19,3,14,8);
    assert(CALL(__OSCalendarTimeToPOSIXTime,a)==0x80000000u);
    put(2106,1,7,6,28,16);
    assert(!CALL(__OSCalendarTimeToPOSIXTime,a));
    assert(!CALL(__OSCalendarTimeToPOSIXTime,0xfffffff8u));
    put(2000,0,1,0,0,0);
    st32(a+32,500);st32(a+36,0);
    assert(CALL(__OSCalendarTimeToPOSIXTime,a)==946684800);
    assert(!CALL(OSCalendarTimeToTicks,a) && thread.cpu.r[4]==31078125);
    assert(ld32(a+24)==0xface && ld32(a+28)==0xdead && ld32(a+32)==500);
}
static void monitor_cycles() {
    auto& c = thread.cpu;
    constexpr uint32_t mm0 = 0x41, mm1 = (1u << 27) | (1u << 22);
    timebase::ticks = 100;
    CALL(OSSetPerformanceMonitor, 0x3f, mm0, mm1, 0xfffffff0, 3, 5, 7);
    timebase::ticks += 2;
    f_02005000(&c);
    assert(c.r[3] == mm0 && c.r[4] == 24 && c.r[5] == 43 && c.r[6] == 0);
    assert(c.r[7] == mm1 && c.r[8] == 45 && c.r[9] == 47);
    // Both FC and DU pause the cycle counters of a user-mode process.
    for (auto mask : {0x80000000u, 0x20000000u}) {
        CALL(OSSetPerformanceMonitor, 1, mm0 | mask);
        timebase::ticks += 7;
        f_02005000(&c);
        assert(c.r[3] == (mm0 | mask) && c.r[4] == 24 && c.r[9] == 47);
    }
    CALL(OSSetPerformanceMonitor, 1, 0x42); // Cycle counter plus an unsupported event.
    timebase::ticks += 1;
    assert(!CALL(OSSaveContext, a));
    assert(ld32(a + 0x308) == 44 && ld32(a + 0x30c) == 43);
    CALL(OSSetCurrentContext, a);
    timebase::ticks += 2;
    f_02005000(&c);
    assert(c.r[4] == 84 && c.r[5] == 43);
    CALL(OSSetCurrentContext, 0);
    f_02005000(&c);
    assert(c.r[4] == 44 && c.r[5] == 43);
}
static void monitor_blocks() {
    auto& c=thread.cpu;
    constexpr uint32_t first=(2u<<6) | 10, second=(4u<<27) | (11u<<22);
    CALL(OSSetPerformanceMonitor, 0x3f, first, second, 0xfffffffcu, 0, 0, 0);
    assert(c.pad_[0]);
    c.r[6]=0;
    f_0200D000(&c);
    assert(c.r[4]==1 && CALL(PPCMfpmc1)==3 && CALL(PPCMfpmc2)==2);
    assert(CALL(PPCMfpmc3)==7 && CALL(PPCMfpmc4)==1);
    c.r[6]=1;
    f_0200D000(&c);
    assert(c.r[4]==6 && CALL(PPCMfpmc1)==8 && CALL(PPCMfpmc2)==3);
    assert(CALL(PPCMfpmc3)==12 && CALL(PPCMfpmc4)==1);
    CALL(PPCMtmmcr0, 0x80000000u | first);
    assert(!c.pad_[0]);
    f_0200D000(&c);
    assert(CALL(PPCMfpmc1)==8 && CALL(PPCMfpmc3)==12);
    CALL(PPCMtmmcr0, 5u<<6);
    assert(c.pad_[0]);
    f_0200D000(&c);
    assert(CALL(PPCMfpmc1)==9 && CALL(PPCMfpmc2)==3 && CALL(PPCMfpmc3)==17);
    CALL(OSSetCurrentContext, a);
    assert(!c.pad_[0]);
    CALL(OSSetCurrentContext, 0);
    assert(c.pad_[0]);
}
static void ppc_accessors() {
    auto& c = thread.cpu;
    CALL(PPCMtfpscr, 0x11223343);
    assert(CALL(PPCMffpscr) == 0x11223343);
    CALL(PPCSetFpNonIEEEMode);
    assert(CALL(PPCMffpscr) == 0x11223347);
    CALL(PPCSetFpIEEEMode);
    assert(CALL(PPCMffpscr) == 0x11223343);
    CALL(PPCMtmmcr0, 0x41);
    CALL(PPCMtmmcr1, 0x08400000);
    CALL(PPCMtpmc1, 13);
    CALL(PPCMtpmc2, 14);
    CALL(PPCMtpmc3, 15);
    CALL(PPCMtpmc4, 16);
    ++timebase::ticks;
    CALL(PPCMtmmcr0, 0x80000041);
    ++timebase::ticks;
    assert(CALL(PPCMfmmcr0) == 0x80000041 && CALL(PPCMfmmcr1) == 0x08400000);
    assert(CALL(PPCMfpmc1) == 33 && CALL(PPCMfpmc2) == 34);
    assert(CALL(PPCMfpmc3) == 35 && CALL(PPCMfpmc4) == 36);
    f_02005000(&c);
    assert(c.r[4] == 33 && c.r[5] == 34 && c.r[8] == 35 && c.r[9] == 36);
    CALL(OSSetCurrentContext, a);
    CALL(PPCMtpmc1, 21);
    assert(CALL(PPCMfpmc1) == 21 && ld32(thread.guest+0x308) == 33);
    CALL(OSSetCurrentContext, 0);
    assert(CALL(PPCMfpmc1) == 33);
    CALL(PPCEieio);
    CALL(PPCSync);
    CALL(PPCIsync);
    assert(c.r[3] == 33 && c.fpscr == 0x11223343);
}
static void child(Cpu* c) {
    assert(!jump && c->r[1] == sp - 0x400 && c->r[2] == 23 && c->r[13] == 47);
    assert(c->r[3] == 1);
    jump = &jump_child;
    c->r[31] = 123;
    c->gqr[1] = 0x555;
    c->f[14] = {23.125, -17.5};
    ppc_mtcrf(c, 0xff, 0xa5318f92);
    for (uint32_t i = 1; i <= 50; ++i) {
        ++progress;
        c->lr = 0x300a0 + i * 4;
        CALL(OSSwitchCoroutine, b, a);
        assert(c->lr == 0x300a0 + i * 4 && jump == &jump_child);
        assert(c->r[31] == 123 && c->gqr[1] == 0x555 && ppc_mfcr(c) == 0xa5318f92);
        assert(c->f[14].ps0 == 23.125 && c->f[14].ps1 == -17.5);
    }
    ++progress;
}
static void register_images() {
    auto& c = thread.cpu;
    for (uint32_t i = 0; i < 32; ++i) {
        c.r[i] = 100+i;
        c.f[i] = {23.125+i, -17.5-i};
        if (i < 8) c.gqr[i] = 10+i;
    }
    c.lr = 0x02001000;
    c.ctr = 0x02001100;
    c.r[1] = sp;
    c.fpscr = 0x40000000;
    ppc_mtcrf(&c, 0xff, 0xa5318f92);
    ppc_mtxer(&c, 0xe0000065);
    st32(b + 0x180, 0x55);
    assert(!CALL(OSSaveCoroutine, b));
    assert(ld32(b) == c.lr && ld32(b+4) == 0xa5318f92 && ld32(b+8) == 11);
    assert(ld32(b+12) == sp && ld32(b+16) == 102 && ld32(b+20) == 113);
    for (unsigned i = 0; i < 18; ++i) {
        assert(ld32(b+0x18+4*i) == 114+i);
        assert(ldf64(b+0x60+8*i) == c.f[14+i].ps0);
        assert(ldf32(b+0xf0+8*i) == c.f[14+i].ps0);
        assert(ldf32(b+0xf4+8*i) == c.f[14+i].ps1);
    }
    assert(ld32(b+0x180) == 0x55 && CALL(OSSaveCoroutine, b+1) == UINT32_MAX);
    assert(CALL(OSSaveCoroutine, 0xfffffff8) == UINT32_MAX);
    st32(thread.guest + 0x304, 2);
    CALL(OSSetPerformanceMonitor, 0x3f, 101,102,103,104,105,106);
    CALL(OSSetPerformanceMonitor, 0x25, 201,202,203,204,205,206);
    assert(ld32(thread.guest+0x304)==2);
    st16(a+0x1b8, 9);
    st16(a+0x1ba, 8);
    st32(a+0x304, 7);
    st32(a+0x320, 0xfeed);
    assert(!CALL(OSSaveContext, a));
    assert(ld64(a)==cafe_context::tag && ld32(a+12)==sp && ld32(a+0x84)==131);
    assert(ld32(a+0x88)==0xa5318f92 && ld32(a+0x8c)==c.lr);
    assert(ld32(a+0x90)==c.ctr && ld32(a+0x94)==0xe0000065 && ld32(a+0x98)==c.lr);
    assert(ld32(a+0xb4)==c.fpscr && ldf64(a+0xb8)==23.125 && ldf64(a+0x2d8)==-48.5);
    assert(ld16(a+0x1b8)==9 && ld16(a+0x1ba)==24 && ld32(a+0x1d8)==17);
    assert(ld32(a+0x1dc)==1 && ld32(a+0x304)==7 && ld32(a+0x320)==0xfeed);
    const uint32_t registers[] = {203,104,105,206,201,102};
    for (int i=0; i<6; ++i) assert(ld32(a+0x308+4*i)==registers[i]);
    CALL(OSSetCurrentContext,a);
    CALL(OSSetPerformanceMonitor,0x02,0,900);
    assert(ld32(a+0x31c)==900 && ld32(thread.guest+0x31c)==102);
    assert(CALL(OSSaveContext, a+4)==UINT32_MAX && CALL(OSSaveContext, UINT32_MAX-7)==UINT32_MAX);
}
static void coroutine() {
    auto& c = thread.cpu;
    c.r[1] = sp;
    c.r[2] = 23;
    c.r[13] = 47;
    c.r[31] = 777;
    c.lr = 0x3aaaa;
    jump = &jump_main;
    st32(b + 0x180, 0x55);
    const auto fn = dispatch::register_host(child, "child");
    CALL(OSInitCoroutine, b, fn, sp - 0x400);
    assert(ld32(b) == fn && ld32(b + 12) == sp - 0x400 && ld32(b + 0x180) == 0x55);
    CALL(OSSwitchCoroutine, b, b);
    CALL(OSSwitchCoroutine, 0xf0000000, b);
    CALL(OSSwitchCoroutine, a, d);
    assert(progress == 0);
    for (int i = 1; i <= 51; ++i) {
        CALL(OSSwitchCoroutine, a, b);
        assert(progress == i && jump == &jump_main);
        assert(c.r[1] == sp && c.r[31] == 777 && c.lr == 0x3aaaa);
        assert(ld32(a + 0x5c) == 777 && ld32(b + 0x5c) == 123);
        assert(ldf64(b + 0x60) == 23.125 && ldf32(b + 0xf4) == -17.5);
    }
    assert(cafe_coroutine::stack_count == 0);
    // Reinitialization after a yield retires the previous continuation.
    CALL(OSInitCoroutine, b, fn, sp - 0x400);
    CALL(OSSwitchCoroutine, a, b);
    assert(cafe_coroutine::stack_count == 1);
    const auto throwing = dispatch::register_host([](Cpu*) { throw GuestExit{8}; }, "exit");
    CALL(OSInitCoroutine, b, throwing, sp - 0x400);
    assert(cafe_coroutine::stack_count == 0);
    try { CALL(OSSwitchCoroutine, a, b); assert(false); }
    catch (const GuestExit& e) { assert(e.value == 8); }
    assert(c.r[1] == sp && jump == &jump_main);
    cafe_coroutine::reset();
    assert(cafe_coroutine::stack_count == 0);
}

static void fiber() {
    auto& c = thread.cpu;
    c.r[1] = sp;
    assert(CALL(OSGetStackPointer) == sp);
    assert(CALL(OSSwitchStack, sp - 0x200) == sp && c.r[1] == sp - 0x200);
    assert(CALL(OSSwitchStack, 0xfffffff0) == 0 && c.r[1] == sp - 0x200);
    const auto fn = dispatch::register_host([](Cpu* x) {
        assert(x->r[1] == sp - 0x40);
        ret(x, 66);
    }, "fiber");
    assert(CALL(OSSwitchFiber, fn, sp) == 66 && c.r[1] == sp - 0x200);
    assert(CALL(OSSwitchFiber, fn, 12) == UINT32_MAX);
    const auto ex = dispatch::register_host([](Cpu* x) {
        assert(x->r[1] == sp - 0x40);
        ret(x, x->r[3] + x->r[4] + x->r[5] + x->r[6]);
    }, "fiber-ex");
    assert(CALL(OSSwitchFiberEx, 10, 20, 40, 80, ex, sp) == 150);
    assert(c.r[1] == sp - 0x200);
    for (uint32_t i = 0; i < 3; ++i) {
        thread.core = i;
        assert(CALL(OSIsMainCore) == (i == 1));
    }
    assert(CALL(OSIsThreadSuspended, thread.guest));
    thread.suspend = 0;
    assert(!CALL(OSIsThreadSuspended, thread.guest));
    assert(CALL(OSDisableInterrupts) && !CALL(OSIsInterruptEnabled));
    c.preempt = 1;
    assert(!CALL(OSEnableInterrupts) && CALL(OSIsInterruptEnabled) && preempts == 1);
}

static void sync_cases() {
    timebase::ticks = 0x100000005ull;
    assert(CALL(OSGetSystemTick) == 5);
    CALL(OSInitStopwatch, a, b);
    CALL(OSStartStopwatch, a);
    timebase::ticks += 50;
    CALL(OSStartStopwatch, a);
    timebase::ticks += 7;
    CALL(OSCheckStopwatch, a);
    assert(arg64(&thread.cpu, 3) == 7);
    CALL(OSStopStopwatch, a);
    CALL(OSStopStopwatch, a);
    CALL(OSStartStopwatch, a);
    timebase::ticks += 0x100000003ull;
    CALL(OSStopStopwatch, a);
    CALL(OSCheckStopwatch, a);
    assert(ld32(a+0x14) == 2 && arg64(&thread.cpu, 3) == 0x10000000aull);
    assert(ld64(a+0x20) == 7 && ld64(a+0x28) == 0x100000003ull);
    CALL(OSDumpStopwatch, a);
    CALL(OSResetStopwatch, a);
    assert(ld32(a+0x10) == b && !ld32(a+0x14) && !ld64(a+0x18));
    CALL(OSInitCondEx, a, b);
    assert(ld32(a+4) == b && ld32(a) == 0x634e6456);
    CALL(OSInitMutexEx, a, d);
    assert(ld32(a+4) == d && ld32(a+0x14) == a);
    CALL(OSInitSemaphoreEx, a, 13, b);
    assert(ld32(a+4) == b && ld32(a+12) == 13);
    CALL(OSInitEventEx, a, 1, 0, d);
    assert(ld32(a+4) == d && ld32(a+12) == 1 && g_events.get(a)->signaled);
    CALL(OSInitThreadQueueEx, a, d);
    assert(ld32(a+8) == d && !ld64(a));
    CALL(OSCreateAlarmEx, a, b);
    CALL(OSSetAlarmTag, a, 31);
    assert(ld32(a+4) == b && ld32(a+16) == 31 && ld32(a) == 0x614c724d);
    CALL(OSInitAlarmQueueEx, a, d);
    assert(ld32(a+4) == d && ld32(a+0x14) == a);
    CALL(OSInitAlarmQueue, a);
    assert(!ld32(a+4) && ld32(a) == 0x614c6d51);
}

static void spin() {
    CALL(OSInitSpinLock, a);
    assert(CALL(OSAcquireSpinLock, a) && ld32(a) == thread.guest);
    assert(CALL(OSTryAcquireSpinLock, a) && ld32(a+8) == 1);
    std::atomic<bool> ready{false};
    std::thread worker([&] {
        thread.guest += 0x400;
        assert(!CALL(OSTryAcquireSpinLock, a));
        assert(!CALL(OSTryAcquireSpinLockWithTimeout, a, 0, 0, 100000));
        assert(!CALL(OSReleaseSpinLock, a));
        ready = true;
        assert(CALL(OSAcquireSpinLock, a));
        assert(ld32(a) == thread.guest && CALL(OSReleaseSpinLock, a));
    });
    while (!ready || !waiting) std::this_thread::yield();
    assert(CALL(OSReleaseSpinLock, a) && ld32(a) == thread.guest);
    assert(CALL(OSReleaseSpinLock, a));
    worker.join();
    assert(CALL(OSUninterruptibleSpinLock_Acquire, a) && thread.irq_off);
    assert(CALL(OSUninterruptibleSpinLock_TryAcquire, a));
    assert(CALL(OSUninterruptibleSpinLock_Release, a) && thread.irq_off);
    assert(CALL(OSUninterruptibleSpinLock_Release, a) && !thread.irq_off);
    thread.irq_off = 1;
    assert(CALL(OSUninterruptibleSpinLock_TryAcquireWithTimeout, a, 0, 0, 0));
    assert(CALL(OSUninterruptibleSpinLock_Release, a) && thread.irq_off);
}

static void address_space() {
    st32(a, 1234);
    CALL(DCTouchRange, a, 300);
    CALL(ICInvalidateRange, a, 300);
    CALL(DCTouchRange, UINT32_MAX-7, 64);
    assert(ld32(a) == 1234);
    for (auto p : {a, nexo_code_end-1, mem::kMem2Start, mem::kMem2End-1,
                   mem::kMem1, mem::kFgBucket, 0xffc00001u, 0xffc83fffu}) {
        const auto physical = CALL(OSEffectiveToPhysical, p);
        assert(physical == p && CALL(OSQueryVirtAddr, p) == 2);
        assert(CALL(__OSPhysicalToEffectiveCached, physical) == p);
        assert(CALL(__OSPhysicalToEffectiveUncached, physical) == p);
    }
    for (auto p : {0u, a-1, nexo_code_end, mem::kMem2End, 0xffc84000u, UINT32_MAX}) {
        assert(!CALL(OSEffectiveToPhysical, p) && !CALL(OSQueryVirtAddr, p));
        assert(!CALL(__OSPhysicalToEffectiveCached, p) && !CALL(__OSPhysicalToEffectiveUncached, p));
    }
    assert(CALL(__OSValidateAddressSpaceRange, 55, 0x03fffffc, 8));
    assert(!CALL(__OSValidateAddressSpaceRange, 0, nexo_code_end-4, 8));
    assert(!CALL(__OSValidateAddressSpaceRange, 0, a, UINT32_MAX));
    assert(!CALL(__OSValidateAddressSpaceRange, 0, a, 0));
    assert(CALL(__OSValidateAddressSpaceRange, 0, 0xffc40000, 0x4000));
    assert(!CALL(__OSValidateAddressSpaceRange, 0, 0xffc40000, 0x4001));
    CALL(OSGetDataPhysAddrRange, a, b);
    assert(ld32(a) == mem::kMem2Start && ld32(b) == mem::kMem2End-mem::kMem2Start);
    CALL(OSGetAvailPhysAddrRange, a, UINT32_MAX);
    assert(ld32(a) == mem::kMem2Start);
    CALL(OSGetAvailPhysAddrRange, a, b);
    const auto physical = ld32(a), bytes = ld32(b);
    assert(physical && bytes);
    st32(a, 123); st32(b, 456);
    CALL(OSGetMapVirtAddrRange, a, b);
    assert(ld32(a) == physical && ld32(b) == bytes);
    assert(!CALL(OSAllocVirtAddr, 0, 0x20000, 0x20001));
    assert(!CALL(OSFreeVirtAddr, mem::kMem2Start, 0x20000));
    assert(!CALL(OSMapMemory, mem::kMem2Start, mem::kMem1, 0x20000, 2));
    assert(!CALL(OSUnmapMemory, mem::kMem2Start, 0x20000));
    st32(a, 123); st32(b, 456);
    CALL(OSGetCodegenVirtAddrRange, a, b);
    assert(!ld32(a) && !ld32(b));
    assert(!CALL(OSGetCodegenMode) && !CALL(OSGetSecCodeGenMode) && CALL(OSGetCodegenCore) == UINT32_MAX);
    st32(d, 456);
    assert(!CALL(OSSwitchSecCodeGenMode, 1));
    assert(!CALL(OSCodegenCopy, d, b, 4) && ld32(d) == 456);
}

static void vm() {
    g_mem1_heap = 0x21; g_fg_heap = 0x23; g_default_heap = 0x24;
    CALL(CoreInitDefaultHeap, a, b, d);
    assert(ld32(a) == 0x21 && ld32(b) == 0x23 && ld32(d) == 0x24);
    st32(a, 123);
    CALL(CoreInitDefaultHeap, a, UINT32_MAX, d);
    assert(ld32(a) == 123);
    constexpr uint32_t page = 128 * 1024;
    const auto top = mem::runtime_top();
    CALL(OSGetMapVirtAddrRange, a, b);
    const auto base = ld32(a), bytes = ld32(b);
    CALL(OSGetAvailPhysAddrRange, a, b);
    const auto physical = ld32(a);
    assert(base && bytes == ld32(b) && bytes >= page * 8 && physical);
    assert(CALL(OSQueryVirtAddr, base) == 3 && !CALL(OSIsAddressValid, base));
    assert(!CALL(OSAllocVirtAddr, base+1, 4, page) && !CALL(OSAllocVirtAddr, 0, 0, 0));
    assert(!CALL(OSAllocVirtAddr, 0, bytes+1, page) && !CALL(OSAllocVirtAddr, 0, 100, page+1));
    assert(mem::runtime_top() == top && mem::g_alloc_log.empty());
    CALL(OSGetOverlayArenaRange,a,b);
    assert(!ld32(a) && !ld32(b) && !CALL(OSIsEnabledOverlayArena));
    CALL(OSEnableOverlayArena,0,a,UINT32_MAX);
    assert(!CALL(OSIsEnabledOverlayArena) && mem::runtime_top()==top);
    const auto left = CALL(OSAllocVirtAddr, base, 2 * page, 0);
    const auto right = CALL(OSAllocVirtAddr, 0, page+10, page*4);
    assert(left == base && right == base + 4*page && CALL(OSQueryVirtAddr, right+1) == 4);
    assert(!CALL(OSAllocVirtAddr, base, 10, page) && !CALL(OSEffectiveToPhysical, left));
    assert(!CALL(OSMapMemory, left, physical, page, 1));
    assert(!CALL(OSMapMemory, left, physical, page*3, 2));
    assert(!CALL(OSMapMemory, left, physical+1, page, 2));
    assert(!CALL(OSMapMemory, left, UINT32_MAX-7, page, 2));
    assert(!CALL(OSMapMemory, left, physical, page-1, 2));
    assert(CALL(OSMapMemory, left, physical+page, page, 2));
    assert(!CALL(__OSValidateAddressSpaceRange, 0, left, page+1));
    assert(CALL(OSMapMemory, left+page, physical, page, 2));
    assert(CALL(OSQueryVirtAddr, left) == 2 && CALL(OSIsAddressValid, left+12));
    assert(CALL(__OSValidateAddressSpaceRange, 0, left, page*2));
    assert(!CALL(OSMapMemory, right, physical, 2*page, 2) && !CALL(OSFreeVirtAddr, left, 2*page));
    st32(left, 123); st32(left + page, 456);
    assert(CALL(OSEffectiveToPhysical, left + 12) == physical + page + 12);
    assert(CALL(__OSPhysicalToEffectiveUncached, physical+32) == left+page+32);
    assert(CALL(__OSPhysicalToEffectiveCached, physical+32) == left+page+32);
    assert(!CALL(OSUnmapMemory, left, 3*page));
    assert(CALL(OSUnmapMemory, left, 2*page) && !CALL(OSUnmapMemory, left, page));
    assert(!CALL(OSFreeVirtAddr, left, page) && !CALL(OSFreeVirtAddr, left+page, page));
    assert(CALL(OSFreeVirtAddr, left, 2*page) && CALL(OSQueryVirtAddr, left) == 3);
    assert(CALL(OSMapMemory, right, physical, page*2, 2));
    assert(ld32(right) == 456 && ld32(right+page) == 123);
    assert(CALL(OSUnmapMemory, right, 2*page) && CALL(OSFreeVirtAddr, right, page+10));
    CALL(OSEnableOverlayArena,0,a,b);
    const auto arena=ld32(a), length=ld32(b);
    assert(arena && length && CALL(OSIsEnabledOverlayArena) && CALL(OSIsAddressValid,arena));
    assert(!CALL(OSFreeVirtAddr,arena,length) && !CALL(OSUnmapMemory,arena,length));
    assert(CALL(__OSPhysicalToEffectiveCached,CALL(OSEffectiveToPhysical,arena+12))==arena+12);
    st32(arena+12,42);
    CALL(OSEnableOverlayArena,0,a,b);
    assert(ld32(a)==arena && ld32(b)==length && ld32(arena+12)==42);
    CALL(OSDisableOverlayArena);
    assert(!CALL(OSIsEnabledOverlayArena) && !CALL(OSIsAddressValid,arena));
    assert(mem::runtime_alloc(64, 16) >= base+bytes);
    assert(CALL(OSAllocVirtAddr, 0, bytes, 0) == base);
    CALL(OSEnableOverlayArena,0,a,b);
    assert(!ld32(a) && !ld32(b) && !CALL(OSIsEnabledOverlayArena));
    assert(!CALL(OSAllocVirtAddr, 0, page, 0) && mem::g_alloc_log.size() == 2);
}
static void vm_pressure() {
    const auto top = mem::runtime_top();
    assert(!mem::try_runtime_alloc(top-4, 4, 0));
    assert(!mem::try_runtime_alloc(top, UINT32_MAX, 0));
    assert(mem::runtime_top() == top);
    mem::g_runtime_top.store(mem::kHostStart - 128 * 1024);
    CALL(OSGetMapVirtAddrRange, a, b);
    assert(!ld32(a) && !ld32(b) && !CALL(OSAllocVirtAddr, 0, 128 * 1024, 0));
    assert(mem::g_alloc_log.empty());
}

static void memory() {
    assert(!CALL(OSGetMemBound, 1, a, b) && ld32(a) == mem::kMem1 && ld32(b) == mem::kMem1Size);
    assert(!CALL(OSGetMemBound, 2, a, b) && ld32(a) == mem::kMem2Start && ld32(b) == 0x40000000);
    assert(CALL(OSGetMemBound, 1, a, 0xffffffff) == UINT32_MAX && ld32(a) == mem::kMem2Start);
    assert(CALL(OSGetMemBound, 0, a, b) == UINT32_MAX && !ld32(a) && !ld32(b));
    assert(!CALL(OSGetMemBound, 2, 0, b) && ld32(b) == 0x40000000);
    assert(CALL(OSGetForegroundBucketFreeArea, a, b) && ld32(a) == mem::kFgBucket);
    assert(CALL(OSIsAddressValid, 0x04ffffff) && !CALL(OSIsAddressValid, 0x05000000));
    assert(CALL(OSIsAddressValid, 0xffc43fff) && !CALL(OSIsAddressValid, 0xffc44000));
    assert(!CALL(OSIsAddressValid, 0) && !CALL(OSIsAddressValid, mem::kMem2End));
    assert(CALL(MEMGetArena, mem::kMem1) == 0 && CALL(MEMGetArena, mem::kFgBucket) == 8);
    assert(CALL(MEMGetArena, mem::kMem2Start) == 1);
    assert(!CALL(MEMSetBaseHeapHandle, 1, b) && CALL(MEMGetBaseHeapHandle, 1) == b);
    assert(CALL(MEMSetBaseHeapHandle, 1, d) == b);
    g_default_heap = create_exp(0x70000, 0x1000);
    auto p = CALL(OSAllocFromSystem, 32, 32);
    assert(p && !(p & 31));
    CALL(OSFreeToSystem, p);
    assert(p == CALL(OSAllocFromSystem, 32, 32));
}

static void lists() {
    const uint32_t x = 0x10c00;
    CALL(MEMInitList, a, 12);
    CALL(MEMAppendListObject, a, b);
    CALL(MEMPrependListObject, a, d);
    CALL(MEMInsertListObject, a, b, x);
    assert(ld16(a+8) == 3 && ld16(a+10) == 12);
    assert(CALL(MEMGetNextListObject, a, 0) == d && CALL(MEMGetPrevListObject, a, 0) == b);
    assert(CALL(MEMGetNextListObject, a, d) == x && CALL(MEMGetPrevListObject, a, b) == x);
    assert(CALL(MEMGetNthListObject, a, 1) == x && !CALL(MEMGetNthListObject, a, 3));
    CALL(MEMRemoveListObject, a, x);
    CALL(MEMRemoveListObject, a, x);
    assert(ld16(a+8) == 2 && ld32(d+16) == b && ld32(b+12) == d);
    CALL(MEMRemoveListObject, a, d);
    CALL(MEMRemoveListObject, a, b);
    CALL(MEMAppendListObject, a, 0xfffffff8);
    assert(ld16(a+8) == 0 && !ld64(a));
}

static void unit() {
    thread.cpu.r[1] = sp;
    const auto size = CALL(MEMCalcHeapSizeForUnitHeap, 17, 3, 16);
    assert(size == 0x48+12+96);
    assert(!CALL(MEMCalcHeapSizeForUnitHeap, 17, UINT32_MAX, 16));
    assert(!CALL(MEMCreateUnitHeapEx, a, size, UINT32_MAX, 16, 0));
    const auto h = CALL(MEMCreateUnitHeapEx, a+4, size, 17, 16, 1);
    assert(h == a+4 && ld32(h) == 0x554e5448 && ld32(h+0x44) == 32);
    assert(CALL(MEMCountFreeBlockForUnitHeap, h) == 3);
    const auto first = CALL(MEMAllocFromUnitHeap, h);
    const auto second = CALL(MEMAllocFromUnitHeap, h);
    const auto third = CALL(MEMAllocFromUnitHeap, h);
    assert(first && !ld32(first) && !(first & 15) && first+32 == second && second+32 == third);
    assert(!CALL(MEMAllocFromUnitHeap, h));
    CALL(MEMFreeToUnitHeap, h, first+1);
    CALL(MEMFreeToUnitHeap, h, first);
    CALL(MEMFreeToUnitHeap, h, first);
    assert(CALL(MEMCountFreeBlockForUnitHeap, h) == 1);
    st32(first, 0xffffffff);
    assert(!CALL(MEMAllocFromUnitHeap, h));
    st32(first, 0);
    CALL(MEMInitAllocatorForUnitHeap, b, h);
    assert(!CALL(MEMAllocFromAllocator, b, 33));
    assert(CALL(MEMAllocFromAllocator, b, 32) == first);
    CALL(MEMFreeToAllocator, b, first);
    assert(CALL(MEMCountFreeBlockForUnitHeap, h) == 1);
    assert(CALL(MEMDestroyUnitHeap, h) == h && !CALL(MEMAllocFromUnitHeap, h));
    const auto frame = CALL(MEMCreateFrmHeapEx, a, 0x200, 0);
    assert(!CALL(MEMiGetFreeStartForFrmHeap, d) && !CALL(MEMiGetFreeEndForFrmHeap, d));
    assert(CALL(MEMiGetFreeStartForFrmHeap, frame) == a+0x4c);
    assert(CALL(MEMiGetFreeEndForFrmHeap, frame) == a+0x200);
    CALL(MEMInitAllocatorForFrmHeap, b, frame, 32);
    assert(CALL(MEMAllocFromAllocator, b, 16) == a+0x60);
    assert(CALL(MEMiGetFreeStartForFrmHeap, frame) == a+0x70);
    assert(CALL(MEMInitBlockHeap, d, 0x50000, 0x50100, 0, 0, 0) == d);
    CALL(MEMInitAllocatorForBlockHeap, b, d, 4);
    assert(CALL(MEMAllocFromAllocator, b, 0x100) == 0x50000);
    CALL(MEMFreeToAllocator, b, 0x50000);
    assert(CALL(MEMGetTotalFreeSizeForBlockHeap, d) == 0x100);
    g_default_heap = create_exp(0x70000, 0x1000);
    CALL(MEMInitAllocatorForDefaultHeap, b);
    const auto p = CALL(MEMAllocFromAllocator, b, 41);
    assert(p && !(p & 0x3f));
    CALL(MEMFreeToAllocator, b, p);
    assert(p == CALL(MEMAllocFromAllocator, b, 41));
}

static void heaps() {
    thread.cpu.r[1] = sp;
    CALL(MEMSetFillValForHeap, 1, 0x11223344);
    assert(CALL(MEMGetFillValForHeap, 1) == 0x11223344);
    assert(CALL(MEMCreateExpHeapEx, a, 0x400, 2) == a);
    assert(!CALL(MEMSetGroupIDForExpHeap, a, 42));
    auto first = CALL(MEMAllocFromExpHeapEx, a, 80, 4);
    assert(ld32(first) == 0x11223344 && CALL(MEMGetGroupIDForMBlockExpHeap, first) == 42);
    assert(CALL(MEMGetGroupIDForExpHeap, a) == 42);
    assert(CALL(MEMSetGroupIDForExpHeap, a, 13) == 42);
    auto second = CALL(MEMAllocFromExpHeapEx, a, 12, 4);
    auto third = CALL(MEMAllocFromExpHeapEx, a, 16, 4);
    auto fourth = CALL(MEMAllocFromExpHeapEx, a, 16, 4);
    auto high = CALL(MEMAllocFromExpHeapEx, a, 16, uint32_t(-16));
    assert(CALL(MEMGetAllocDirForMBlockExpHeap, high) == 1);
    assert(CALL(MEMGetSizeForMBlockExpHeap, high) == 16);
    assert(!CALL(MEMAdjustExpHeap, a));
    CALL(MEMFreeToExpHeap, a, high);
    CALL(MEMFreeToExpHeap, a, first);
    CALL(MEMFreeToExpHeap, a, third);
    assert(!CALL(MEMSetAllocModeForExpHeap, a, 1));
    assert(CALL(MEMGetAllocModeForExpHeap, a) == 1);
    assert(CALL(MEMAllocFromExpHeapEx, a, 12, 4) == third);
    assert(!CALL(MEMResizeForMBlockExpHeap, a, second, 20));
    assert(CALL(MEMResizeForMBlockExpHeap, a, fourth, 37) == 40);
    assert(CALL(MEMResizeForMBlockExpHeap, a, fourth, 11) == 12);
    assert(CALL(MEMCheckExpHeap, a, 1));
    assert(CALL(MEMCheckForMBlockExpHeap,fourth,a,0));
    assert(!CALL(MEMCheckForMBlockExpHeap,fourth+1,a,0) && !CALL(MEMCheckForMBlockExpHeap,fourth,b,0));
    assert(CALL(MEMAdjustExpHeap, a) == fourth + 12 - a);
    assert(CALL(MEMCheckHeap, a));
    CALL(MEMDumpHeap, a);
    const auto visit = dispatch::register_host([](Cpu* c) {
        assert(c->r[4] == a && c->r[5] == d);
        ++progress;
        const auto p = c->r[3];
        CALL(MEMFreeToExpHeap, a, p);
    }, "release");
    CALL(MEMVisitAllocatedForExpHeap, a, visit, d);
    assert(progress == 3 && CALL(MEMCheckExpHeap, a, 0));
    assert(!CALL(MEMCheckForMBlockExpHeap,fourth,a,0));
    assert(CALL(MEMCreateFrmHeapEx, b, 0x400, 0) == b);
    auto base = CALL(MEMAllocFromFrmHeapEx, b, 120, 4);
    assert(CALL(MEMResizeForMBlockFrmHeap, b, base, 128) == 128);
    assert(CALL(MEMCreateUserHeapHandle, base, 128) == base);
    assert(CALL(MEMFindParentHeap, base) == b && CALL(MEMFindContainHeap, base+88) == base);
    assert(CALL(MEMRecordStateForFrmHeap, b, 8));
    assert(CALL(MEMAllocFromFrmHeapEx, b, 80, uint32_t(-4)));
    assert(!CALL(MEMAdjustFrmHeap, b));
    assert(CALL(MEMRecordStateForFrmHeap, b, 10));
    assert(!CALL(MEMFreeByStateToFrmHeap, b, 9));
    assert(CALL(MEMFreeByStateToFrmHeap, b, 8));
    assert(ld32(b+0x40) == base + 128 && !ld32(b+0x48) && ld32(b+0x44) == b + 0x400);
    assert(CALL(MEMAdjustFrmHeap, b) == base + 128 - b);
    assert(CALL(MEMCheckHeap, b));
    st32(b+0x40, 0);
    assert(!CALL(MEMCheckHeap, b));
}

static void ipc() {
    assert(!CALL(IPCBufPoolCreate, a, 10, 64, d, 0));
    const auto h = CALL(IPCBufPoolCreate, a+3, 0x3fc, 75, d, 0);
    assert(h == a + 64 && ld32(d) > 2);
    assert(!CALL(IPCBufPoolGetAttributes, h, b));
    assert(ld32(b) == 128 && ld32(b+4) == ld32(d) && ld32(b+8) == ld32(d));
    assert(!CALL(IPCBufPoolAllocate, h, 129));
    std::vector<uint32_t> messages;
    while (auto p = CALL(IPCBufPoolAllocate, h, 75)) {
        assert(!(p & 63) && p + 128 <= b);
        messages.push_back(p);
    }
    assert(messages.size() == ld32(d));
    assert(CALL(IPCBufPoolFree, h, messages[0]+1));
    for (auto p : messages) assert(!CALL(IPCBufPoolFree, h, p));
    assert(CALL(IPCBufPoolFree, h, messages[0]));
    for (auto p : messages) assert(CALL(IPCBufPoolAllocate, h, 75) == p);
    st32(h + 0x28, UINT32_MAX);
    assert(CALL(IPCBufPoolFree, h, messages[0]));
}

static void context() {
    auto& c = thread.cpu;
    c.r[2] = 9;
    c.r[13] = 42;
    CALL(OSInitContext, a, 0x11220, sp);
    assert(ld32(a + 0x10) == 9 && ld32(a + 0x3c) == 42 && ld32(a + 0x98) == 0x11220);
    assert(CALL(OSGetCurrentContext) == thread.guest);
    CALL(OSSetCurrentContext, a);
    assert(CALL(OSGetCurrentContext) == a);
    c.f[31] = {23.5, 65.2};
    c.fpscr = 0xff;
    CALL(OSSaveFPUContext, a);
    c.f[31] = {};
    c.fpscr = 0;
    CALL(OSLoadFPUContext, a);
    assert(c.f[31].ps0 == 23.5 && c.f[31].ps1 == 65.2 && c.fpscr == 0xff);
    CALL(OSDumpContext, a);
    CALL(__OSSetCurrentUserContext, 0);
    assert(CALL(OSGetCurrentContext) == thread.guest);
    HostThread next;
    next.guest = thread.guest + 0x1000;
    g_threads[thread.guest] = &thread;
    g_threads[next.guest] = &next;
    assert(CALL(OSCheckActiveThreads) == 2);
    CALL(OSGetActiveThreadLink, thread.guest, b);
    assert(ld32(b) == next.guest && !ld32(b+4));
    CALL(OSWakeupThread, b);
    assert(woken == b);
    timebase::ticks = 100;
    CALL(OSStopWatchStart, b);
    timebase::ticks += 18;
    CALL(OSStopWatchLap, b);
    assert(arg64(&c, 3) == 18);
    CALL(OSStopWatchStop, b);
    assert(!ld64(b) && ld64(b+8) == 18);
    CALL(OSStopWatchReset, b);
    assert(arg64(&c, 3) == 18 && !ld64(b+8));
    CALL(OSFastMutex_Init, a, b);
    CALL(OSFastCond_Init, d, b);
    assert(ld32(a) == 0x664d7458 && ld32(d) == 0x664e6456);
    CALL(OSFastMutex_Lock, a);
    assert(CALL(OSFastMutex_TryLock, a) && ld32(a+32) == 2);
    std::thread signal([] {
        thread.guest += 0x1000;
        CALL(OSFastMutex_Lock, a);
        CALL(OSFastCond_Signal, d);
        CALL(OSFastMutex_Unlock, a);
    });
    CALL(OSFastCond_Wait, d, a);
    signal.join();
    assert(ld32(a+32) == 2 && ld32(a+28) == thread.guest);
    CALL(OSFastMutex_Unlock, a);
    CALL(OSFastMutex_Unlock, a);
    assert(!ld32(a + 32));
    assert(!CALL(OSWaitAlarm, a));
    g_alarm_serial[a] = 8;
    std::thread alarm([] {
        while (!waiting) std::this_thread::yield();
        std::lock_guard<std::mutex> hold(g_alarm_mutex);
        ++g_alarm_fired[a];
        g_alarm_cv.notify_all();
    });
    assert(CALL(OSWaitAlarm, a));
    alarm.join();
}

static void transfer() {
    CALL(__OSSetCrashRecovery, 8);
    assert(CALL(__OSGetCrashRecovery) == 8);
    st32(a, 0x12345678);
    assert(CALL(__OSAppendCopyData, a, 4) && CALL(__OSGetCopyDataSize) == 4);
    auto data = CALL(__OSGetCopyDataPtr);
    assert(ld32(data) == 0x12345678 && !CALL(__OSResizeCopyData, UINT32_MAX));
    assert(CALL(__OSResizeCopyData, 8) && !ld32(data+4));
    CALL(__OSClearCopyData);
    assert(!CALL(__OSGetCopyDataSize) && !ld32(data));
    assert(CALL(__OSSetSavedFrame, 2, a, 0x101) == UINT32_MAX);
    const auto slot = CALL(__OSGetSavedFramePtrForWrite, 2);
    assert(!CALL(__OSSetSavedFrame, 2, a, 4));
    assert(CALL(__OSGetSavedFramePtrForRead, 2) == slot);
    assert(CALL(__OSGetSavedFramePtr, 0, 2) == slot);
    thread.cpu.f[1].ps0 = 2.25;
    CALL(__OSSetSavedFrameGamma, 2);
    assert(CALL(__OSGetSavedFrameGammaA, 2, b) && ldf32(b) == 2.25);
    st32(a, 33);
    assert(!CALL(__OSSetSavedFrame, 2, a, 4) && !CALL(__OSSetSavedFrame, 4, a, 4));
    assert(CALL(__OSGetSavedFrames) == 6 && CALL(__OSGetSavedFramesA) == 6);
    assert(CALL(__OSGetSavedFramesB) == 2);
    CALL(__OSGetSavedFrameA, 2, b, 4);
    assert(ld32(b) == 0x12345678);
    CALL(__OSGetSavedFrameB, 2, b, 4);
    assert(ld32(b) == 33 && !CALL(__OSGetSavedFrameGammaB, 2, b));
    CALL(__OSClearSavedFrame, 1, 2);
    CALL(__OSGetSavedFrame, 2, b, 4);
    assert(ld32(b) == 0x12345678);
    CALL(__OSResetSavedFrame, 2);
    assert(CALL(__OSGetSavedFrames) == 4);
}

static void scheduler() {
    CALL(__OSLockScheduler, a);
    assert(CALL(OSIsSchedulerLocked, a) && !CALL(OSIsSchedulerLocked, b));
    assert(!CALL(__OSTryLockScheduler, a));
    std::atomic<bool> owned{false};
    std::thread other([&] {
        thread.guest += 0x2000;
        CALL(__OSUnlockScheduler, a);
        assert(!CALL(__OSTryLockScheduler, b));
        CALL(__OSLockScheduler, b);
        owned = true;
        assert(CALL(OSIsSchedulerLocked, b));
        CALL(__OSUnlockScheduler, b);
    });
    while (!waiting.load()) std::this_thread::yield();
    assert(!owned && CALL(OSIsSchedulerLocked, 0));
    CALL(__OSUnlockScheduler, a);
    other.join();
    assert(owned && !CALL(OSIsSchedulerLocked, 0));
    assert(CALL(__OSTryLockScheduler, d) && cafe_scheduler::release(&thread));
}
static void exceptions() {
    const auto fn = dispatch::register_host([](Cpu*) {}, "except");
    const auto other = dispatch::register_host([](Cpu*) {}, "except2");
    for (auto [kind, offset] : std::map<unsigned, unsigned>{{2,0x630},{3,0x63c},{5,0x680},{6,0x648},{11,0x654}}) {
        thread.core = 0;
        assert(!CALL(OSSetExceptionCallbackEx, 4, kind, fn));
        thread.core = 2;
        assert(CALL(OSSetExceptionCallbackEx, 0, kind, 0) == fn);
        assert(!CALL(OSSetExceptionCallbackEx, 3, kind, other));
        for (int i = 0; i < 3; ++i) assert(ld32(thread.guest + offset + i*4) == other);
        assert(CALL(OSSetExceptionCallbackEx, 0, kind, 0) == other);
        assert(CALL(OSSetExceptionCallback, kind, 0) == other);
        assert(ld32(thread.guest + offset) == other && !ld32(thread.guest + offset + 8));
        assert(CALL(OSSetExceptionCallbackEx, 0, kind, 0) == fn);
    }
    assert(!CALL(OSSetExceptionCallbackEx, 2, UINT32_MAX, fn));
}
static void control() {
    thread.cpu.r[1] = sp;
    thread.stack_bottom = a;
    thread.stack_top = sp + 0x80;
    thread.stack_bounds_valid = true;
    st32(a, 1234);
    st32(sp, 4321);
    assert(!CALL(OSSetThreadStackUsage, thread.guest));
    assert(CALL(OSSetThreadStackUsage, 0) && ld32(a) == 1234 && ld32(sp) == 4321);
    assert(CALL(OSCheckThreadStackUsage, thread.guest) == 128);
    st32(sp-64, 0);
    assert(CALL(OSCheckThreadStackUsage, 0) == 192);
    assert(ld8(thread.guest+0x325) & 0x20);
    CALL(OSClearThreadStackUsage, thread.guest);
    assert(!(ld8(thread.guest+0x325) & 0x20));
    thread.cpu.r[1] = a;
    assert(!CALL(OSSetThreadStackUsage, 0));
    assert(!CALL(OSSetThreadRunQuantum, thread.guest, 9));
    assert(!CALL(OSSetThreadRunQuantum, thread.guest, 0x100000));
    assert(CALL(OSSetThreadRunQuantum, thread.guest, 1000000));
    assert(ld64(thread.guest + 0x5f8) == timebase::kTicksPerSec && thread.quantumUs == 1000000);
    assert(CALL(OSSetThreadRunQuantum, thread.guest, 0) && !thread.quantumUs);
    CALL(__OSDisableScheduler);
    CALL(__OSDisableScheduler);
    thread.cpu.preempt = 1;
    CALL(__OSEnableScheduler);
    assert(thread.schedulerDepth == 1 && !preempts);
    CALL(__OSEnableScheduler);
    CALL(__OSEnableScheduler);
    assert(thread.schedulerDepth == 0 && preempts == 1 && !thread.irq_off);
    assert(CALL(OSSetThreadCancelState, 0));
    thread.cancelRequested = true;
    CALL(OSTestThreadCancel);
    assert(!CALL(OSSetThreadCancelState, 1));
    try { CALL(OSTestThreadCancel); assert(false); }
    catch (GuestExit e) { assert(e.value == UINT32_MAX); }
}

static void reporting() {
    thread.cpu.r[1] = sp;
    std::memcpy(mem::ptr(a), "%*.*s=%d", 9);
    std::memcpy(mem::ptr(b), "coffee", 7);
    for (auto fn : {hle_impl_coreinit_COSError, hle_impl_coreinit_COSInfo,
                    hle_impl_coreinit_COSWarn, hle_impl_coreinit_COSVerbose}) {
        invoke(fn, {1, a, 4, 3, b, 7});
        assert(captured == " cof=7");
    }
    CALL(COSVReport, 1, 2, a, 4, 3, b, 8);
    assert(captured == " cof=8");
    CALL(OSLogPrintf, 1, 2, 3, a, 4, 3, b, 5);
    assert(captured==" cof=5");
    assert(CALL(__os_snprintf, d, 4, a, 4, 3, b, 9) == 6 && mem::read_cstr(d) == " co");
    assert(CALL(__os_snprintf, 0, 0, a, 4, 3, b, 9) == 6);
    assert(CALL(__os_snprintf, d, 1024, a, 600, 3, b, 9) == 602 && ld8(d+601) == '9');
    assert(CALL(OSGetConsoleType) == 0x03000050 && !CALL(OSIsECOBoot) && !CALL(OSIsECOMode));
    assert(CALL(OSIsOffBoot));
    assert(!CALL(__OSGetProcessSDKVersion));
    cafe_process::sdk_version = 21400;
    assert(CALL(__OSGetProcessSDKVersion) == 21400);
    assert(cafe_process::app_sdk("<app><sdk_version type=\"unsignedInt\">0020801</sdk_version></app>")==20801);
    for (const auto* xml : {"<sdk_version>123X</sdk_version>", "<sdk_version>4294967296</sdk_version>",
                            "<sdk_version>1</sdk_version><sdk_version>2</sdk_version>",
                            "<sdk_version_id>12</sdk_version>", "<!--<sdk_version>12</sdk_version>-->"})
        assert(!cafe_process::app_sdk(xml));
    assert(!CALL(OSGetSecurityLevel));
    CALL(OSGetOSID);
    assert(arg64(&thread.cpu, 3) == 0x000500101000400aULL);
    const auto cb = dispatch::register_host([](Cpu* c) {
        assert(arg(c, 0) == 99);
        ++progress;
    }, "panic");
    CALL(OSSetPanicCallback, cb, 99);
    cafe_reports::panic(&thread.cpu);
    cafe_reports::panic(&thread.cpu);
    assert(progress == 1);
}

static void disassembly() {
    thread.cpu.r[1]=sp;
    struct Example { uint32_t word; const char* text; };
    for (auto test : {Example{0x60000000,"nop"},{0x4e800020,"blr"},{0x3860ffff,"li r3, -1"},
                      {0x9421ffe0,"stwu r1, -32(r1)"},{0x7c0802a6,"mflr r0"},{0x7c0803a6,"mtlr r0"},
                      {0x7c632214,"add r3, r3, r4"},{0x7c832378,"mr r3, r4"},
                      {0x4bfffffc,"b 0x0000FFFC"},{0xec22182a,"fadds f1, f2, f3"},
                      {0x1022182a,"ps_add f1, f2, f3"},{0xc021000c,"lfs f1, 12(r1)"}}) {
        st32(a,test.word);
        assert(CALL(DisassemblePPCOpcode,a,b,256,0,0) && mem::read_cstr(b)==test.text);
    }
    st32(b,0xaaaaaaaa);
    assert(!CALL(DisassemblePPCOpcode,a,b,3,0,0) && ld32(b)==0xaaaaaaaa);
    assert(!CALL(DisassemblePPCOpcode,UINT32_MAX,b,256,0,0));
    st32(a,0x48000011); st32(a+4,0);
    assert(!CALL(DisassemblePPCOpcode,a+4,b,256,0,0));
    auto symbol=dispatch::register_host([](Cpu* c){
        assert(arg(c,0)==a+16 && arg(c,2)>=8);
        std::memcpy(mem::ptr(arg(c,1)),"test%02",8);
        ret(c,a+12);
    },"find");
    static std::string listing;
    auto print=dispatch::register_host([](Cpu* c){
        assert(mem::read_cstr(arg(c,0))=="%s");
        listing+=mem::read_cstr(arg(c,1));
    },"print");
    assert(CALL(DisassemblePPCOpcode,a,b,256,symbol,0));
    assert(mem::read_cstr(b)=="bl 0x00010010 <test%02+0x4>");
    CALL(DisassemblePPCRange,a,a+3,print,symbol,0);
    assert(listing.empty());
    CALL(DisassemblePPCRange,a,a+8,print,symbol,0);
    assert(listing=="00010000: 48000011  bl 0x00010010 <test%02+0x4>\n00010004: 00000000  .long 0x00000000\n");
    assert(thread.cpu.r[1]==sp);
}
static void drivers() {
    thread.cpu.r[1]=sp;
    std::memcpy(mem::ptr(b),"guest",6);
    auto name=dispatch::register_host([](Cpu* c){ret(c,b);},"name");
    auto done=dispatch::register_host([](Cpu* c){
        assert(arg(c,0)==9);
        assert(!CALL(OSDriver_Deregister,7,9));
        ++progress;
    },"done");
    assert(CALL(OSDriver_Register,7,2,a,9,d,d+4,d+8)==0xbad70003);
    st32(a,name); st32(a+16,done);
    assert(!CALL(OSDriver_Register,7,2,a,9,d,d+4,d+8));
    assert(ld32(d)==15 && ld32(d+4)==15 && ld32(d+8)==1);
    st8(b,'G');
    assert(CALL(OSDriver_Register,7,2,a,11,0,0,0)==0xbad70005);
    assert(CALL(OSDriver_CopyFromSaveArea,9,d,4)==0xbad70003);
    assert(!CALL(OSDriver_CopyToSaveArea,9,b,6));
    st8(b,'X');
    assert(CALL(OSDriver_CopyToSaveArea,9,UINT32_MAX,4)==0xbad70003);
    assert(!CALL(OSDriver_CopyFromSaveArea,9,d,6) && mem::read_cstr(d)=="Guest");
    assert(CALL(OSDriver_CopyFromSaveArea,9,d,7)==0xbad70003);
    assert(CALL(OSDriver_Deregister,8,9)==0xbad70002);
    cafe_drivers::finish(&thread.cpu);
    cafe_drivers::finish(&thread.cpu);
    assert(progress==1 && CALL(OSDriver_CopyFromSaveArea,9,d,6)==0xbad70002);
    progress=0;
}

static void modules() {
    disassembly();
    drivers();
    std::memset(mem::ptr(a),0,20);
    thread.cpu.r[1] = sp;
    const auto cb = dispatch::register_host([](Cpu* c) {
        const auto info = arg(c, 3);
        static const auto handle = ld32(b);
        assert(arg(c, 0) == handle && arg(c, 1) == 12 && arg(c, 2) == uint32_t(!progress));
        assert(mem::read_cstr(ld32(info)) == "sample" && !ld32(info + 0x24));
        assert(CALL(OSDynLoad_GetNumberOfRPLs) == uint32_t(!progress));
        ++progress;
    }, "notify");
    assert(CALL(OSDynLoad_AddNotifyCallback, 0, 0) == 0xbad1000e);
    assert(CALL(OSDynLoad_AddNofifyCallback, 0, 0) == 0xbad1000e);
    assert(!CALL(OSDynLoad_AddNotifyCallback, cb, 12));
    std::memcpy(mem::ptr(a), "Sample.RPL", 11);
    assert(CALL(OSDynLoad_IsModuleLoaded, a, b) == 0xfffffffa);
    assert(!CALL(OSDynLoad_Acquire, a, b));
    const auto h = ld32(b);
    assert(!CALL(OSDynLoad_IsModuleLoaded, a, b) && ld32(b) == h);
    assert(CALL(OSDynLoad_GetNumberOfRPLs) == 1);
    assert(CALL(OSDynLoad_GetRPLInfo, 0, 1, b) && mem::read_cstr(ld32(b)) == "sample");
    st32(d, 1);
    assert(CALL(OSDynLoad_GetModuleName, h, b, d) == 0xbad1001f && ld32(d) == 7);
    assert(!CALL(OSDynLoad_GetModuleName, h, b, d) && mem::read_cstr(b) == "sample");
    CALL(OSDynLoad_Release, h);
    assert(CALL(OSDynLoad_GetNumberOfRPLs) == 1);
    CALL(OSDynLoad_Release, h);
    assert(!CALL(OSDynLoad_GetNumberOfRPLs));
    assert(progress == 2 && thread.cpu.r[1] == sp);
    assert(!CALL(OSDynLoad_DelNotifyCallback, cb, 12));
    assert(!CALL(OSDynLoad_Acquire, a, b));
    CALL(OSDynLoad_Release, h);
    assert(progress == 2);
    g_dyn_exports["sample.func"] = 0xc2000004;
    assert(!CALL(OSDynLoad_AcquireContainingModule,0xc2000004,1,d) && ld32(d)==h);
    assert(!CALL(OSDynLoad_AcquireContainingModule,0xc2000004,0,d));
    assert(CALL(OSDynLoad_AcquireContainingModule,0xc2000004,2,d)==0xbad10028);
    CALL(OSDynLoad_Release,h);
    assert(CALL(OSDynLoad_GetNumberOfRPLs)==1);
    CALL(OSDynLoad_Release,h);
    assert(!CALL(OSDynLoad_GetNumberOfRPLs));
    assert(!CALL(OSDynLoad_AcquireContainingModule,0xc0010000,2,d));
    CALL(OSDynLoad_Release,ld32(d));
    assert(CALL(OSDynLoad_AcquireContainingModule,0,1,d)==0xbad10027);
    assert(CALL(OSDynLoad_AcquireContainingModule,0xc0010000,1,d)==0xbad10028);
    assert(CALL(OSGetSymbolName, 0xc2000004, d, 32) == 0xc2000004 && mem::read_cstr(d) == "sample.func");
    assert(CALL(OSGetSymbolName, 100, d, 32) == 100 && mem::read_cstr(d) == "unknown");
    assert(CALL(OSGetSymbolName, 0xc0010000, d, 32) == 0xc0010000 && mem::read_cstr(d) == "os.test");
    st32(d + 24, 123);
    assert(!CALL(OSDynLoad_GetLoaderHeapStatistics, d) && !ld32(d) && ld32(d+24) == 123);
    assert(!CALL(OSDynLoad_GetAllocator, a, b) && dispatch::lookup(ld32(a)) && dispatch::lookup(ld32(b)));
    assert(!CALL(OSDynLoad_SetTLSAllocator, ld32(a), ld32(b)));
    assert(!CALL(OSDynLoad_GetTLSAllocator, d, d+4) && ld32(d) == ld32(a) && ld32(d+4) == ld32(b));
}

static void tls_case() {
    g_default_heap = create_exp(0x50000, 0x20000);
    auto& cpu = thread.cpu;
    cpu.r[1] = sp;
    st32(a, 1); st32(a+4, 0);
    assert(!CALL(__tls_get_addr, a)); // No loaded image.
    cafe_tls::image = {64, {1,2,3,4,0,0,0,0}};
    assert(!CALL(__tls_get_addr, UINT32_MAX-3) && !CALL(__tls_get_addr, a+1));
    st32(a, 2);
    assert(!CALL(__tls_get_addr, a));
    st32(a, 1); st32(a+4, 8);
    assert(!CALL(__tls_get_addr, a) && ld16(thread.guest+0x664)==0);
    st32(a+4, 0);
    const auto p = CALL(__tls_get_addr, a);
    assert(p && !(p & 63) && ld32(p)==0x01020304 && !ld32(p+4));
    assert(ld16(thread.guest+0x664)==2 && ld32(ld32(thread.guest+0x668)+8)==p);
    st32(p+4, 0x11112222);
    st32(b, 1); st32(b+4, 4);
    assert(CALL(__tls_get_addr, b) == p+4);
    std::thread second([p] {
        thread.guest = 0x85000;
        const auto q = CALL(__tls_get_addr, a);
        assert(q && q!=p && ld32(q)==0x01020304 && !ld32(q+4));
        st32(q+4, 0x33334444);
        cafe_tls::release(&thread.cpu);
        assert(!ld32(thread.guest+0x668));
    });
    second.join();
    assert(ld32(CALL(__tls_get_addr, b))==0x11112222);
    // Guest writes to the table pointer never redirect a release.
    st32(thread.guest+0x668, UINT32_MAX);
    cafe_tls::release(&cpu);
    assert(!ld16(thread.guest+0x664) && !ld32(thread.guest+0x668));
    assert(!ld32(CALL(__tls_get_addr, b))); // New job on the same host worker.
    cafe_tls::release(&cpu);
    const auto alloc = dispatch::register_host([](Cpu* c) {
        assert(arg(c,0)==72 && arg(c,1)==64);
        assert(!cafe_tls::address(c,a)); // Allocator must not recurse.
        st32(arg(c,2), 0x71000);
        ret(c, progress++ ? 0u : 1u);
    }, "tls.alloc");
    const auto free = dispatch::register_host([](Cpu* c) {
        assert(arg(c,0)==0x71000 && !ld32(thread.guest+0x668));
        ++progress;
        throw GuestExit{0};
    }, "tls.free");
    assert(CALL(OSDynLoad_SetTLSAllocator, alloc, 0xeeee0000));
    assert(!CALL(OSDynLoad_SetTLSAllocator, alloc, free));
    assert(!CALL(__tls_get_addr, a) && progress==1 && cpu.r[1]==sp);
    assert(CALL(__tls_get_addr, b)==0x71044 && progress==2 && !ld32(0x71044));
    // A changed global allocator does not own storage allocated by its predecessor.
    assert(!CALL(OSDynLoad_SetTLSAllocator, alloc, alloc));
    cafe_tls::release(&cpu);
    cafe_tls::release(&cpu);
    assert(progress==3 && cpu.r[1]==sp);
}

static void isolated() {
    assert(!CALL(OSGetSystemMode));
    assert(CALL(bspGetHardwareVersion, UINT32_MAX) == 0x4000);
    assert(!CALL(bspGetHardwareVersion, a) && ld32(a) == 0x26100028);
    CALL(OSSendFatalError, 0, 0, 0);
    try { CALL(OSSendFatalError, a, UINT32_MAX, 20); assert(false); }
    catch (GuestFatal&) {}
    thread.is_main = true;
    thread.argc = 5;
    thread.argv = d;
    g_threads[thread.guest] = &thread;
    CALL(OSGetArgcArgv, a, b);
    assert(ld32(a) == 5 && ld32(b) == d);
    thread.stack_bounds_valid = true;
    thread.stack_bottom = a;
    thread.stack_top = b;
    thread.cpu.r[1] = a + 0x80;
    st32(a + 0x80, 77);
    CALL(OSClearStack, 0xdeadbeef);
    assert(ld32(a) == 5 && ld32(a+4) == 0xdeadbeef && ld32(a+0x7c) == 0xdeadbeef && ld32(a+0x80) == 77);
    CALL(OSCoherencyBarrier);
    CALL(__OSLockScheduler, 13);
    CALL(__OSTouchSchedulerLock);
    assert(CALL(OSIsSchedulerLocked, 13));
    CALL(__OSUnlockScheduler);
    timebase::ticks = 45;
    assert(CALL(__OSSetAbsoluteSystemTime, 0, 15) && os_time::now() == 15);
    assert(CALL(__OSSetAbsoluteSystemTime, 1, 123) && os_time::now() == 0x10000007bull);
    assert(!CALL(__OSSetAbsoluteSystemTime, 0xffffffff, 2));
    assert(timebase::ticks == 45 && os_time::now() == 0x10000007bull);
    st32(a, 0x12345678);
    assert(CALL(OSCopyToClipboard, a, 4));
    assert(!CALL(OSCopyToClipboard, a, 2049));
    assert(CALL(OSCopyFromClipboard, 0, b) && ld32(b) == 4);
    st32(b, 2);
    st32(d, 1);
    assert(CALL(OSCopyFromClipboard, d, b) && ld32(b) == 4 && ld32(d) == 0x12340001);
    assert(CALL(OSCopyToClipboard, 0, 0) && CALL(OSCopyFromClipboard, 0, b) && !ld32(b));
    assert(CALL(LCHardwareIsAvailable));
    const auto cache = CALL(LCAlloc, 1024);
    assert(cache && CALL(LCAlloc, 512));
    assert(!CALL(LCDealloc, cache));
    assert(CALL(LCGetAllocatableSize) == 16384-1536 && CALL(LCGetUnallocated) == 16384-512);
    assert(!CALL(LCIsDMAEnabled) && !CALL(LCGetDMAQueueLength));
    CALL(LCEnableDMA);
    assert(CALL(LCIsDMAEnabled));
    thread.core = 0;
    assert(!CALL(LCIsDMAEnabled) && CALL(LCGetUnallocated) == 16384);
}
static void handles() {
    g_default_heap = create_exp(0x50000, 0x20000);
    const uint32_t p = 0x18000;
    assert(CALL(OSHandle_InitTable, 0) == 0xbad50002);
    st32(p + 0x2820, 123);
    assert(!CALL(OSHandle_InitTable, p) && ld32(p + 0x2820) == 123);
    assert(CALL(OSHandle_Alloc, p, 1, 2, p) == 0xbad50002);
    assert(!CALL(OSHandle_Alloc, p, 44, 66, a));
    const auto id = ld32(a);
    assert(id && !CALL(OSHandle_AddRef, p, id));
    assert(!CALL(OSHandle_TranslateAndAddRef, p, id, b, d) && ld32(b) == 44 && ld32(d) == 66);
    for (unsigned i=3; i; --i) assert(!CALL(OSHandle_Release, p, id, b) && ld32(b) == i-1);
    assert(CALL(OSHandle_AddRef, p, id) == 0xbad50004);
    for (unsigned i=0; i<513; ++i) assert(!CALL(OSHandle_Alloc, p, i, 2, a) && ld32(a) != id);
    assert(ld32(p+0x410) && !CALL(OSHandle_Release, p, ld32(a), 0) && !ld32(p+0x410));
    assert(!CALL(OSHandle_Alloc, p, 1, 2, a));
    const auto fresh = ld32(a);
    st32(p+0x410, a);
    assert(CALL(OSHandle_Release, p, fresh, 0) == 0xbad50004 && ld32(a) == fresh);
    assert(!CALL(OSHandle_InitTable, p) && !ld32(p+0x410) && ld32(p+12) == 512);
}
static void queued() {
    const uint32_t q = d, out = d+0x40, ctx = d+0x44;
    CALL(OSInitAlarmQueue, q);
    CALL(OSCreateAlarm, a);
    CALL(OSCreateAlarm, b);
    assert(!CALL(OSGetAlarmFromQueue, q, out, ctx, 1));
    assert(!CALL(OSSetAlarmEx, a, 0, 0, 4, 0, UINT32_MAX));
    timebase::ticks = 5;
    assert(CALL(OSSetAlarmEx, a, 0, 0, 4, 0, q));
    assert(CALL(OSSetAlarmEx, b, 0, 0, 6, 0, q));
    assert(g_alarm_queue.begin()->first == 9 && g_alarm_queue.rbegin()->first == 11);
    assert(cafe_alarms::expire(a) && cafe_alarms::expire(b));
    assert(ld32(q+0x1c) == a && ld32(q+0x20) == b && ld32(b+0x20) == a);
    assert(CALL(OSCancelAlarm, a) && ld32(q+0x1c) == b && !ld32(b+0x20));
    assert(CALL(OSGetAlarmFromQueue, q, out, ctx, 1) && ld32(out) == b && !ld32(ctx));
    assert(!CALL(OSGetAlarmFromQueue, q, out, ctx, 1) && !ld32(out));
    assert(CALL(OSSetPeriodicAlarmEx, a, 0, 0, 7, 0, 3, 0, q));
    timebase::ticks = 14;
    std::thread producer([&] {
        while (!waiting.load()) std::this_thread::yield();
        std::lock_guard<std::mutex> hold(g_alarm_mutex);
        assert(cafe_alarms::expire(a));
    });
    assert(CALL(OSGetAlarmFromQueue, q, out, ctx, 0));
    producer.join();
    assert(ld32(out) == a && ld64(a+0x18) == 16 && g_alarm_serial[a]);
    assert(CALL(OSCancelAlarm, a) && !g_alarm_serial[a] && !cafe_alarms::expire(a));
    assert(!CALL(OSSetPeriodicAlarmEx, a, 0, 0, 7, 0, 0, 0, q));
    assert(!CALL(OSSetAlarm, a, 0, 0, 1, 0xeeee0000));
    assert(!CALL(OSSetPeriodicAlarm, a, 0, 0, 7, 0, 0, 0));
    assert(CALL(OSSetAlarm, a, 0, 0, 1, 0));
    const auto first = g_alarm_serial.at(a);
    assert(first);
    CALL(OSCreateAlarm, a);
    assert(!g_alarm_serial.count(a) && !CALL(OSWaitAlarm, a));
    assert(CALL(OSSetAlarm, a, 0, 0, 1, 0) && first != g_alarm_serial.at(a));
    assert(CALL(OSSetAlarmEx, b, 0, 0, 2, 0, q));
    assert(cafe_alarms::expire(b) && ld32(q+0x1c)==b);
    CALL(OSCreateAlarm, b);
    assert(!ld32(q+0x1c) && !ld32(q+0x20));
}
static void interrupts() {
    const auto fn = dispatch::register_host([](Cpu* c) {
        assert(c->r[3] == 2 && c->r[4] == a);
        ++progress;
    }, "irq");
    const auto chain = dispatch::register_host([](Cpu* c) {
        assert(c->r[3] == 4 && c->r[4] == a && c->r[5] == b && c->r[1] == sp - 0x40);
        ++progress;
    }, "chain");
    thread.cpu.r[1] = sp + 0x200;
    assert(!CALL(__OSSetInterruptHandler, 2, fn));
    assert(!cafe_interrupt::deliver(&thread.cpu, 2, a));
    CALL(__OSClearAndEnableInterrupt, 2);
    assert(!cafe_interrupt::controllers[1].lines[2].pending);
    assert(cafe_interrupt::deliver(&thread.cpu, 2, a));
    thread.core = 0;
    assert(!cafe_interrupt::deliver(&thread.cpu, 2, a));
    thread.core = 1;
    st32(d, chain); st32(d + 4, sp); st32(d + 8, b);
    CALL(__KernelSetUserModeExHandler, 4, d, d);
    assert(!ld32(d) && cafe_interrupt::deliver(&thread.cpu, 2, a));
    assert(thread.cpu.r[1] == sp + 0x200);
    CALL(__KernelSetUserModeExHandler, 4, 0, d);
    assert(ld32(d) == chain && ld32(d+4) == sp && ld32(d+8) == b);
    CALL(__OSDisableInterrupt, 2);
    assert(!cafe_interrupt::deliver(&thread.cpu, 2, a));
    assert(!CALL(__OSSetInterruptHandler, 2, fn+1));
    assert(CALL(__OSSetInterruptHandler, 2, 0) == fn && progress == 2);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::map<std::string, void(*)()> tests{
        {"coroutine", coroutine}, {"fiber", fiber}, {"sync", sync_cases}, {"spin", spin},
        {"memory", memory}, {"address", address_space}, {"list", lists}, {"unit", unit},
        {"control", control}, {"reporting", reporting}, {"registers", register_images},
        {"resume", continuations}, {"indirect", indirect_context},
        {"monitor", monitor_cycles}, {"ppc", ppc_accessors},
        {"monitor_blocks", monitor_blocks}, {"calendar", calendar_dates},
        {"vm", vm}, {"vm_pressure", vm_pressure},
        {"scheduler", scheduler}, {"exceptions", exceptions},
        {"isolated", isolated}, {"handles", handles}, {"tls", tls_case},
        {"queue", queued},
        {"interrupts", interrupts},
        {"heaps", heaps}, {"ipc", ipc}, {"context", context}, {"transfer", transfer}, {"modules", modules},
    };
    tests.at(argv[1])();
}
