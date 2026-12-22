// Host regression harness for the generic Cafe services. The .inc files come
// from the production source. Only guest memory, call dispatch and scheduling
// hooks are substituted, so this needs neither an RPX nor a console.
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
using HANDLE = void*;
#else
#include <pthread.h>
#endif
#ifdef __APPLE__
#include <mach/mach.h>
#endif

#define NEXO_GENERIC 1
#define LOG(...)
#define TRACE(...)
#define HLE(lib, fn) static void fn(Cpu* c)
using namespace std::chrono_literals;
struct HostThread;
struct Cpu {
    uint32_t r[32], gqr[8], fpscr, core;
    HostThread* thread;
};
struct GuestExit { uint32_t value; };
namespace mem {
constexpr uint32_t kMem2Start = 0x10000000, kMem2End = kMem2Start + 0x10000;
constexpr uint32_t kRuntimeStart = 0x50000000, kHostStart = 0x50100000, kRuntimeEnd = 0x50200000;
constexpr uint32_t kFgBucket = 0xE0000000, kFgBucketSize = 4096, kMem1 = 0xF0000000, kMem1Size = 4096;
static uint8_t bytes[kMem2End - kMem2Start];
static uint8_t* ptr(uint32_t p) {
    assert(p >= kMem2Start && p < kMem2End);
    return bytes + (p - kMem2Start);
}
}
#include "hle/coreinit_generic_range.inc"
static uint8_t ld8(uint32_t p) { return *mem::ptr(p); }
static void st8(uint32_t p, uint8_t b) { *mem::ptr(p) = b; }
static void st16(uint32_t p, uint16_t v) { st8(p,v>>8); st8(p+1,v); }
static void st32(uint32_t p, uint32_t v) { st16(p,v>>16); st16(p+2,v); }
static void st64(uint32_t p, uint64_t v) { st32(p,v>>32); st32(p+4,v); }
static uint32_t ld32(uint32_t p) { return uint32_t(ld8(p))<<24 | ld8(p+1)<<16 | ld8(p+2)<<8 | ld8(p+3); }
static uint64_t ld64(uint32_t p) { return uint64_t(ld32(p))<<32 | ld32(p+4); }
static uint32_t arg(Cpu* c, int i) { return c->r[3+i]; }
static uint64_t arg64(Cpu* c, int r) { return uint64_t(c->r[r])<<32 | c->r[r+1]; }
static void ret(Cpu* c, uint32_t v) { c->r[3]=v; }
static void ret64(Cpu* c, uint64_t v) { c->r[3]=v>>32; c->r[4]=v; }
static Cpu call(void (*api)(Cpu*), std::initializer_list<uint32_t> args) {
    Cpu cpu{};
    std::copy(args.begin(), args.end(), cpu.r+3);
    api(&cpu);
    return cpu;
}

#include "state.inc"
#include "rpx_preinit.h"
namespace cafe_tls { static void release(Cpu* c) { assert(c->thread == t_self); } }
// This fixture only runs worker threads. Startup must stay on the main thread.
namespace mem { static uint32_t runtime_alloc(uint32_t, uint32_t) { std::abort(); } }
template<class P>
static bool park_wait(std::unique_lock<std::mutex>& lk, std::condition_variable& cv, P pred,
                      uint8_t, uint32_t, const std::chrono::steady_clock::time_point* deadline = nullptr,
                      const uint64_t* = nullptr) {
    return cv.wait_until(lk, deadline ? *deadline : std::chrono::steady_clock::now()+5s, pred);
}
static bool fail_start;
namespace threads { static uint32_t current_thread() { return t_self ? t_self->guest : 0; } }
#include "mutex.inc"
static constexpr uint32_t standard=mem::kMem2Start+0x2000, fast=standard+0x40, reused=fast+0x40;
static constexpr uint32_t opaque=0xc0ffee00;
static unsigned lock_job;
static std::atomic<bool> locked;
static std::atomic<bool> release_guest;
static std::vector<std::thread> jobs;
namespace dispatch {
static bool lookup(uint32_t entry) { return entry == 0x02001000; }
}
static void park_gate(HostThread*) {}
static void core_acquire(HostThread*) {}
static void core_release(HostThread*) {}
static uint32_t guest_call(Cpu* c, uint32_t entry, std::initializer_list<uint32_t> args) {
    assert(dispatch::lookup(entry));
    assert(c->r[1] == mem::kMem2End-0x20 && c->r[31] == 0 && c->thread == t_self);
    c->r[31] = 123;  // next run must have fresh registers
    if (lock_job) {
        mutex_lock(c,standard,true);
        assert(mutex_trylock(c,standard,true));
        mutex_lock(c,fast,true);
        mutex_lock(c,reused,true);
        mutex_lock(c,opaque);
        assert(t_self->owned_mutexes.size()==4);
        locked=true;
    }
    while (!release_guest.load()) std::this_thread::yield();
    if (lock_job==2) throw GuestExit{17};
    return args.begin()[0] + args.begin()[1];
}
static void* execute(HostThread* ht) {
    t_self = ht;
#include "execute.inc"
static bool start_host_thread(HostThread* ht) {
    if (fail_start) return false;
    jobs.emplace_back(execute, ht);
    return true;
}
#include "services.inc"

// Exercise the real read/write completion paths without a failing physical disk.
struct HostFsCall {};
namespace wwatch { struct HostWrite { HostWrite(uint32_t, uint32_t) {} }; }
namespace coffee_files {
struct Usage {
    void note(int, size_t, bool) { errno = 0; }  // a profiler can clobber errno
} usage;
struct Blob { size_t read(void*, uint64_t, size_t) { std::abort(); } };
}
struct File {
    bool failed = false;
    FILE* f = nullptr;
    std::string destination = "staged-save";
    coffee_files::Blob* resident = nullptr;
    uint64_t cursor = 0;
    int usage = 0;
    bool seek(uint64_t) { return true; }
};
static std::mutex g_fs_mutex;
static std::unordered_map<uint32_t, File> g_files{{1,{}}};
#define fread(...) (errno = EIO, size_t(0))
#define ferror(...) 1
#define fwrite(...) (errno = ENOSPC, size_t(0))
#include "io.inc"
#undef fread
#undef ferror
#undef fwrite

constexpr uint32_t base = mem::kMem2Start;
static void worker() {
    constexpr uint32_t entry = 0x02001000, out = base+0x1000;
    auto query = [](auto fn, std::initializer_list<uint32_t> args) { return call(fn, args).r[3]; };
    assert(!query(OSCreateThread, {0,0,0,0,mem::kMem2End,4096,16,2}));
    assert(query(OSCreateThread, {base,0,0,0,mem::kMem2End,4096,16,0}));
    assert(ld32(base+0x5bc)==2 && !query(OSGetUserStackPointer,{base}));
    Cpu typed{};
    typed.r[1]=base+0x1100;
    auto start=[&](auto fn,uint32_t t,uint32_t type) {
        uint32_t args[]={t,entry,3,7,mem::kMem2End,4096,16,2};
        std::copy(args,args+8,typed.r+3);
        st32(typed.r[1]+8,type);
        fn(&typed);
        return typed.r[3];
    };
    const auto io=base+0x4000, driver=base+0x5000;
    assert(!start(OSCreateThreadType,io,0) && !start(OSCreateThreadType,io,3));
    assert(start(OSCreateThreadType,io,1) && ld32(io+0x5bc)==1 && host_thread(io)->prio==-16);
    assert(!start(OSCreateThreadType,io,2) && ld32(io+0x5bc)==1);
    t_self = host_thread(io);
    call(OSSetThreadSpecific,{15,42});
    call(OSSetThreadSpecific,{16,73});
    call(OSSetThreadSpecific,{0x4000000f,75});
    assert(query(OSGetThreadSpecific,{15})==42 && !query(OSGetThreadSpecific,{16}));
    assert(ld32(io+0x5bc)==1);
    t_self = nullptr;
    assert(start(__OSCreateThreadType,driver,0) && !ld32(driver+0x5bc) && host_thread(driver)->prio==-48);
    assert(query(OSGetUserStackPointer,{io})==mem::kMem2End-0x20);
    st32(io+0x5c8,base+0x1200);
    assert(query(OSGetUserStackPointer,{io})==base+0x1200);
    st32(io+0x5c8,0);
    auto* peer=host_thread(io);
    peer->started=true;
    peer->suspendRequested=true;
    peer->cpu.r[1]=mem::kMem2End-0x200;
    assert(!query(OSGetUserStackPointer,{io}));
    std::thread parked([peer]{wait_for_resume(peer);});
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(!query(OSGetUserStackPointer,{io})) {
        assert(std::chrono::steady_clock::now()<deadline);
        std::this_thread::yield();
    }
    assert(query(OSGetUserStackPointer,{io})==mem::kMem2End-0x200);
    assert(query(OSResumeThread,{io})==1);
    parked.join();
    assert(!query(OSGetUserStackPointer,{io}));
    assert(query(OSIsThreadTerminated, {base}) && !query(OSResumeThread, {base}));
    assert(!query(OSJoinThread, {base,out}));
    assert(query(OSGetThreadAffinity, {base}) == 2);
    assert(query(OSSetThreadAffinity, {base,4}) == 1);
    assert(!query(OSSetThreadAffinity, {base,8}));
    call(OSSetThreadName, {base,base+0x2100});
    assert(!query(OSGetThreadName, {0xFFFFFFFEu}));
    assert(!query(OSRunThread,{base,0,1,2}) && !query(OSRunThread,{base,entry+4,1,2}));
    fail_start = true;
    assert(!query(OSRunThread,{base,entry,1,2}) && query(OSIsThreadTerminated, {base}));
    fail_start = false;
    HostThread* original = host_thread(base);
    for (uint32_t i=0; i<24; ++i) {
        release_guest = false;
        assert(query(OSRunThread,{base,entry,i,7}));
        assert(!query(OSCreateThread, {base, entry, 0, 0, mem::kMem2End, 4096, 8, 2}));
        assert(host_thread(base)==original && ld32(base + osthread::kName)==base+0x2100);
        assert(!query(OSRunThread,{base,entry,9,10}));
        assert(!query(OSIsThreadTerminated, {base}));
        release_guest = true;
        assert(query(OSJoinThread,{base,out}) && ld32(out) == i+7);
        assert(!query(OSJoinThread,{base,out}) && query(OSIsThreadTerminated, {base}));
        assert(host_thread(base) == original && host_thread(base)->core == 2);
        assert(query(OSGetThreadName, {base}) == base+0x2100);
        assert(query(OSGetThreadAffinity, {base}) == 4);
    }
    constexpr uint32_t other = base+0x3000;
    assert(query(OSCreateThread, {other,entry,3,7,mem::kMem2End,4096,16,2}));
    assert(!query(OSRunThread,{other,entry,14,28}));  // first job still suspended
    assert(query(OSResumeThread,{other}));
    jobs.back().join();
    assert(query(OSRunThread,{other,entry,14,28}));   // reuse before joining
    jobs.back().join();
    fail_start = true;
    assert(!query(OSRunThread,{other,entry,3,7}));
    assert(query(OSJoinThread,{other,out}) && ld32(out)==42);
    auto* retired = host_thread(other);
    const auto id = retired->run_id;
    assert(query(OSCreateThread, {other, 0, 0, 0, mem::kMem2End,4096,16,2}));
    assert(host_thread(other)!=retired && retired->run_id!=id && !retired->initialized);
    for (auto& job : jobs) if (job.joinable()) job.join();
}

static void exit_unlock() {
    constexpr uint32_t entry=0x02001000, out=base+0x1000;
    assert(call(OSCreateThread,{base,0,0,0,mem::kMem2End,4096,16,2}).r[3]);
    HostThread next{};
    next.guest=base+0x5000;
    next.cpu.thread=&next;
    t_self=&next;
    for (lock_job=1;lock_job<=2;++lock_job) {
        locked=false;
        release_guest=false;
        for (auto addr:{standard,fast,reused}) call(OSInitMutex,{addr});
        st32(fast,0x664d7458);
        assert(call(OSRunThread,{base,entry,3,7}).r[3]);
        while (!locked.load()) std::this_thread::yield();
        assert(ld32(standard+0x1c)==base && ld32(standard+0x20)==2);
        call(OSInitMutex,{reused});
        mutex_lock(&next.cpu,reused,true);
        std::thread waiter([]{
            HostThread other{};
            other.guest=base+0x4000;
            other.cpu.thread=&other;
            t_self=&other;
            mutex_lock(&other.cpu,standard,true);
            assert(ld32(standard+0x1c)==other.guest && ld32(standard+0x20)==1);
            mutex_unlock(standard,&other.cpu);
            assert(other.owned_mutexes.empty());
        });
        auto* mx=g_mutexes.get(standard);
        for (;;) {
            std::lock_guard hold(mx->m);
            if (mx->waiters) break;
        }
        release_guest=true;
        assert(call(OSJoinThread,{base,out}).r[3] && ld32(out)==(lock_job==2?17u:10u));
        waiter.join();
        jobs.back().join();
        assert(!ld32(standard+0x20) && !ld32(fast+0x20) && !ld32(fast+0x1c));
        assert(ld32(reused+0x1c)==next.guest && ld32(reused+0x20)==1);
        assert(mutex_trylock(&next.cpu,opaque));
        mutex_unlock(opaque);
        mutex_unlock(reused,&next.cpu);
        assert(next.owned_mutexes.empty() && host_thread(base)->owned_mutexes.empty());
    }
}

static void atomic64() {
    constexpr uint32_t p = base+3;  // packed big-endian word
    st64(p, 0xAABBCCDD11223344ull);
    auto value = call(OSGetAtomic64, {p});
    assert(value.r[3] == 0xAABBCCDDu && value.r[4] == 0x11223344u);
    assert(call(OSGetAtomic64, {mem::kMem2End-4}).r[3] == 0);
    st64(p, 0);
    std::thread writer([] {
        for (int i=0;i<10000;++i) call(OSAddAtomic64, {p,0,1,1});
    });
    for (int i=0;i<10000;++i) {
        auto current = call(OSGetAtomic64, {p});
        assert(current.r[3] == current.r[4]);
    }
    writer.join();
    assert(ld64(p) == 10000ull * 0x100000001ull);
}

static void broadcast() {
    constexpr uint32_t e = base+0x400;
    for (unsigned automatic : {0u,1u}) {
        call(OSInitEvent, {e,0,automatic});
        std::atomic<int> passed{0};
        std::vector<std::thread> waiters;
        for (int i=0;i<4;i++) waiters.emplace_back([&,i]{
            HostThread th;
            t_self = (i<2)? &th : nullptr;
            if (event_wait(e,nullptr)) ++passed;
        });
        auto* ev = g_events.get(e);
        auto until = std::chrono::steady_clock::now()+3s;
        for (;;) {
            std::lock_guard lk(ev->m);
            if (ev->waiters.size()==2 && ev->hostWaiters.size()==2) break;
            assert(std::chrono::steady_clock::now()<until);
        }
        call(OSSignalEventAll,{e});
        assert(ld32(e+0x0C) == !automatic);
        call(OSResetEvent,{e});
        for (auto& w : waiters) w.join();
        assert(passed==4);
        auto now = std::chrono::steady_clock::now();
        assert(!event_wait(e,&now));
        call(OSSignalEventAll,{e});
        assert(event_wait(e,&now));
        assert(event_wait(e,&now) == !automatic);
    }
    call(OSSignalEventAll,{0xFFFFFFF0u});
}

static void fs() {
    constexpr uint32_t client = base+8, block = base+0x2104, second = base+0x3000;
    const auto async=base+0x4100, info=fs_errors::body(client)+0x145c;
    st32(async,0); st32(async+4,0xabcd); st32(async+8,base+0x5000);
    call(FSSetStateChangeNotification,{client,async});
    assert(ld32(info-4)==1 && ld32(info+4)==0xabcd && ld32(info+8)==base+0x5000);
    assert(ld32(info+0x18)==11 && ld32(info+0x1c)==client && ld32(info+0x20)==1);
    assert(call(FSGetStateChangeInfo,{info+0xc}).r[3]==info);
    assert(!call(FSGetStateChangeInfo,{0xfffffffe}).r[3]);
    st32(async,mem::kMem2End-16);
    assert(!call(FSGetStateChangeInfo,{async}).r[3]);
    call(FSSetStateChangeNotification,{client,0});
    assert(!ld32(info-4));
    auto viewer = [](uint32_t owner, uint32_t cmd) {
        return int32_t(call(FSGetErrorCodeForViewer,{owner,cmd}).r[3]);
    };
    auto c = call(FSReadFile,{client,block,base+0x5000,1,16,1});
    assert(int32_t(c.r[3]) == FS_MEDIA_ERROR && viewer(client,block)==-0x30041);
    assert(!viewer(client+0x100,block) && !viewer(0,block) && !viewer(client,0xFFFFFFF0u));
    fs_errors::record(client,second,fs_error(ENOENT));
    assert(!viewer(client,second) && viewer(client,block)==-0x30041);
    assert(int32_t(call(FSGetLastError,{client}).r[3]) == -0x30017);
    assert(!call(FSGetLastErrorCodeForViewer,{client}).r[3]);
    c = call(FSWriteFile,{client,second,base+0x5000,1,16,1});
    assert(int32_t(c.r[3]) == FS_STORAGE_FULL && g_files.at(1).failed);
    assert(int32_t(call(FSGetLastErrorCodeForViewer,{client}).r[3]) == -0x3001C);
    call(FSInitCmdBlock,{block});
    assert(!viewer(client,block));
    fs_errors::record(client,second,8192);
    assert(!viewer(client,second) && !call(FSGetLastError,{client}).r[3]);
}
int main(int argc, char** argv) {
    if (argc != 2) return 1;
    if (!std::strcmp(argv[1],"worker")) worker();
    else if (!std::strcmp(argv[1],"unlock")) exit_unlock();
    else if (!std::strcmp(argv[1],"atomic")) atomic64();
    else if (!std::strcmp(argv[1],"broadcast")) broadcast();
    else if (!std::strcmp(argv[1],"fs")) fs();
    else return 1;
}
