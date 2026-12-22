// SPDX-License-Identifier: MPL-2.0
#include <algorithm>
#include <cassert>
#include <cstring>
#include <mutex>
#include <thread>
#include "runtime.h"
#include "coreinit_generic_range.inc"
#undef HLE
#define HLE(lib, name) void name(Cpu* c)
#include "coreinit_mp.inc"

constexpr uint32_t queue = 0x10000, list = 0x10100, out = 0x10500, info = 0x10600;
constexpr uint32_t base = 0x11000, callback = 0x2000000;
static uint32_t task(unsigned i) { return base + i*0x40; }
static std::atomic<unsigned> calls[128], sleeps, logs;
static thread_local int core_id = 1;
namespace threads {
int current_core() { return core_id; }
void park_sleep_until(std::chrono::steady_clock::time_point t, bool, void(*)()) {
    ++sleeps;
    std::this_thread::sleep_until(t);
}
}
namespace timebase {
uint64_t guest_now() {
    static std::atomic<uint64_t> clock{0};
    return clock.fetch_add(0x100000005ull);
}
}
void log_msg(const char*, ...) { ++logs; }
namespace dispatch {
PpcFunc lookup(uint32_t f) { return f == callback ? +[](Cpu*) {} : nullptr; }
}
static uint32_t call(PpcFunc fn, uint32_t p, uint32_t a=0, uint32_t b=0, uint32_t d=0) {
    Cpu cpu{};
    cpu.r[1]=0x1f000;
    cpu.r[3]=p; cpu.r[4]=a; cpu.r[5]=b; cpu.r[6]=d;
    fn(&cpu);
    return cpu.r[3];
}
static bool stop, pause, abort_worker;
uint32_t guest_call(Cpu* cpu, uint32_t fn, std::initializer_list<uint32_t> args) {
    assert(fn == callback && args.size() == 2);
    const auto index = args.begin()[0], factor = args.begin()[1];
    ++calls[index];
    if (abort_worker && index == 1) throw GuestExit{17};
    // Reentrant calls must see the batch already claimed, with no locks held.
    if (stop && !index) {
        assert(call(MPGetTaskQInfo, queue, info));
        assert(ld32(info+12) == 2);
        assert(call(MPStopTaskQ, queue));
        assert(call(MPWaitTaskQ, queue, 4));
        assert(!call(MPResetTaskQ, queue));
    }
    if (pause) std::this_thread::sleep_for(std::chrono::microseconds(150));
    cpu->r[3]=cpu->r[4]=0; // the worker cannot retain arguments in volatile guest registers
    return 17 + index*factor;
}
static void setup(unsigned count) {
    call(MPInitTaskQ, queue, list, count);
    assert(ld32(queue)==queue && ld32(queue+4)==1 && ld32(queue+0x3c)==count);
    for (unsigned i=0; i<count; ++i) {
        const auto t=task(i);
        call(MPInitTask, t, callback, i, 9);
        assert(ld32(t)==t && ld32(t+8)==1 && ld32(t+0x1c)==3);
        assert(!call(MPRunTask, t));
        assert(call(MPEnqueTask, queue, t) && !call(MPEnqueTask, queue, t));
        assert(ld32(t+4)==queue && ld32(t+8)==2 && ld32(list+4*i)==t);
    }
    assert(!call(MPDequeTask, queue));
    assert(call(MPStartTaskQ, queue) && !call(MPStartTaskQ, queue));
}
static void replay() {
    setup(3);
    call(MPSetTaskUserData, base, 0x1234);
    assert(call(MPGetTaskUserData, base)==0x1234);
    assert(call(MPDequeTask, queue)==base);
    assert(call(MPDequeTasks, queue, out, 9)==2);
    assert(ld32(out)==task(1) && ld32(out+4)==task(2));
    assert(!call(MPDequeTask, queue) && !call(MPRunTasksFromTaskQ, queue, 3));
    assert(call(MPGetTaskQInfo, queue, info) && ld32(info+8)==3);
    for (unsigned i=0; i<3; ++i) {
        assert(call(MPRunTask, task(i)) && !call(MPRunTask, task(i)));
        assert(call(MPGetTaskInfo, task(i), info));
        assert(ld32(info)==8 && ld32(info+4)==17+i*9);
        assert(ld32(info+8)==1 && ld64(info+12)==0x100000005ull);
    }
    assert(call(MPWaitTaskQ, queue, 16));
    assert(call(MPPrintTaskQStats, queue) && logs==1);
    assert(call(MPResetTaskQ, queue));
    assert(call(MPGetTaskUserData, base)==0x1234);
    assert(!ld64(base+32) && !ld32(base+24) && ld32(base+28)==3);
    assert(call(MPStartTaskQ, queue));
    assert(call(MPRunTasksFromTaskQ, queue, 1));
    for (unsigned i=0; i<3; ++i) assert(calls[i]==2);
    assert(call(MPTermTask, base) && call(MPTermTaskQ, queue));
}
static void batch() {
    setup(5);
    stop=true;
    assert(call(MPRunTasksFromTaskQ, queue, 2));
    assert(call(MPGetTaskQInfo, queue, info));
    assert(ld32(info)==8 && ld32(info+8)==3 && !ld32(info+12) && ld32(info+16)==2);
    assert(!call(MPRunTask,task(2)));
    assert(call(MPStartTaskQ, queue));
    assert(call(MPRunTasksFromTaskQ, queue, 2));
    for (unsigned i=0; i<5; ++i) assert(calls[i]==1);
    assert(call(MPWaitTaskQWithTimeout, queue, 16, 0, 0));
    assert(!call(MPWaitTaskQWithTimeout, queue, 2, 0, 0) && !sleeps);
    assert(!call(MPWaitTaskQWithTimeout, queue, 2, 0, 500000) && sleeps);
}
static void workers() {
    setup(100);
    pause=true;
    auto worker=[](int id) {
        core_id=id;
        call(MPRunTasksFromTaskQ, queue, id+1);
    };
    std::thread a(worker,0), b(worker,1), d(worker,2);
    assert(call(MPWaitTaskQWithTimeout, queue, 16, 0, 2000000000));
    a.join(); b.join(); d.join();
    for (unsigned i=0; i<100; ++i) {
        assert(calls[i]==1 && ld32(task(i)+24)==17+i*9 && ld32(task(i)+28)<3);
    }
    assert(call(MPGetTaskQInfo, queue, info));
    assert(!ld32(info+8) && !ld32(info+12) && ld32(info+16)==100);
}
static void cancellation() {
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::now();
    assert(cafe_mp::deadline_for(now, 0) == now);
    assert(cafe_mp::deadline_for(now, -1) == now);
    assert(cafe_mp::deadline_for(now, 61000000000LL) - now == std::chrono::seconds(61));
    assert(cafe_mp::deadline_for(Clock::time_point::max() - std::chrono::seconds(1),
                                INT64_MAX) == Clock::time_point::max());
    setup(5);
    abort_worker=true;
    try {
        call(MPRunTasksFromTaskQ, queue, 3);
        assert(false);
    } catch (GuestExit error) {
        assert(error.value==17);
    }
    assert(call(MPGetTaskQInfo,queue,info));
    assert(ld32(info)==8 && ld32(info+8)==4 && !ld32(info+12) && ld32(info+16)==1);
    assert(ld32(task(0)+8)==8 && ld32(task(1)+8)==2 && ld32(task(2)+8)==2);
    assert(!calls[2] && call(MPResetTaskQ,queue) && call(MPStartTaskQ,queue));
    try {
        call(MPRunTask, task(1));
        assert(false);
    } catch (GuestExit error) {
        assert(error.value==17);
    }
    assert(!ld32(queue+16) && ld32(queue+12)==5);
    abort_worker=false;
    assert(call(MPResetTaskQ,queue) && call(MPStartTaskQ,queue));
    assert(call(MPRunTasksFromTaskQ,queue,UINT32_MAX));
    assert(call(MPWaitTaskQ,queue,16));
}
static void invalid() {
    setup(2);
    assert(!call(MPGetTaskQInfo, queue, UINT32_MAX-3));
    assert(!call(MPGetTaskInfo, UINT32_MAX-3, info));
    assert(!call(MPWaitTaskQ, queue, 0));
    assert(!call(MPWaitTaskQ, 0, 16));
    assert(!call(MPDequeTasks, queue, 0x03fffffc, 2));
    assert(!call(MPDequeTasks, queue, list, 2));
    assert(!ld32(queue+0x24));
    assert(!call(MPRunTasksFromTaskQ, queue, 0));
    st32(base+12, 0x34340000);
    assert(!call(MPRunTask, base) && !call(MPRunTasksFromTaskQ, queue, 2));
    assert(!calls[0] && !ld32(queue+0x24) && ld32(queue+12)==2);
    st32(base+12,callback);
    call(MPInitTask,task(2),callback,2,9);
    assert(!call(MPEnqueTask,queue,task(2)));
    assert(call(MPStopTaskQ,queue));
    st32(list+4,0xfffffff0);
    assert(!call(MPResetTaskQ,queue) && ld32(queue+4)==8);
    st32(queue+0x3c,UINT32_MAX);
    assert(!call(MPStartTaskQ,queue));
}
int main(int argc, char** argv) {
    assert(argc==2);
    if (!strcmp(argv[1],"replay")) replay();
    else if (!strcmp(argv[1],"batch")) batch();
    else if (!strcmp(argv[1],"workers")) workers();
    else if (!strcmp(argv[1],"invalid")) invalid();
    else if (!strcmp(argv[1],"cancellation")) cancellation();
    else std::abort();
}
