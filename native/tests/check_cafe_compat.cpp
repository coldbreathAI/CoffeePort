// Production Cafe services extracted by tests/test_cafe_compat.py.
// Single-threaded host schedule gives precise thread/flip interleavings.
#include <sys/stat.h>
#include "state.inc"
#include "hle/os_time.h"

static constexpr auto base = mem::kMem2Start, top = mem::kMem2End;
static constexpr uint32_t worker = 0x02001000, cleanup = worker+4, other = cleanup+4, deallocate = other+4;
namespace dispatch {
static bool lookup(uint32_t pc) { return pc == worker || pc == cleanup || pc == other || pc == deallocate; }
}
static bool launch_ok = true, held = false;
static void park_gate(HostThread*) {}
static void core_acquire(HostThread*) { assert(!held); held = true; }
static void core_release(HostThread*) { assert(held); held = false; }
static bool start_host_thread(HostThread*) { return launch_ok; }
static uint32_t guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t>);
#include "thread.inc"
static unsigned mode, calls, flip_callbacks, pipe_callbacks;
static std::vector<uint32_t> pipe_sequence;
static std::mutex g_flip_mutex;
static uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    if (fn == deallocate) {
        assert(!held && c->r[1] == base + 0x2000);
        assert(args.size() == 2 && args.begin()[0] == base && args.begin()[1] == top-4096);
        assert(ld8(base + osthread::kState) == osthread::NONE);
        auto* target = host_thread(base);
        assert(target && target->m.try_lock());
        target->m.unlock();
        return ++calls;
    }
    if (fn == other) {
        if (args.size() == 2 && args.begin()[0] < 2) {
            assert(args.begin()[1] == 100 + args.begin()[0]);
            pipe_sequence.push_back(args.begin()[0]);
            assert(g_flip_mutex.try_lock());
            g_flip_mutex.unlock();
            pipe_callbacks += 1 << args.begin()[0];
            return 0;
        }
        assert(args.size() == 2 && args.begin()[0] == 3 && args.begin()[1] == 42);
        assert(g_flip_mutex.try_lock());
        g_flip_mutex.unlock();
        return ++flip_callbacks;
    }
    auto* ht = c->thread;
    assert(held && ht == t_self && !ht->exited.load() && args.size() == 2);
    if (fn == worker) {
        if (mode == 3) {
            assert(!ld32(base + 0x5cc));
            return 91;
        }
        if (mode == 1) {
            c->r[1] -= 0x100;
            call(OSExitThread, {42});
        }
        if (mode == 2) call(OSCancelThread, {base});
        return 81;
    }
    assert(fn == cleanup && args.begin()[0] == base && args.begin()[1] == top-4096);
    assert(c->r[1] == top-0x20 && ht->cleaning.load());
    assert(ld8(base + osthread::kState) != osthread::MORIBUND);
    assert(ht->m.try_lock()); ht->m.unlock();
    call(OSTestThreadCancel, {});
    call(OSCancelThread, {base});
    ++calls;
    if (mode == 1) call(OSExitThread, {75});
    return 17;
}

static void test_deallocate() {
    for (unsigned kind = 0; kind < 4; ++kind) {
        t_self = nullptr;
        auto* ht = create_thread(base, worker, 3, 5, top, 4096, 16, kind == 1 || kind == 3 ? 10 : 2);
        assert(!call(OSSetThreadDeallocator, {base, other}).r[3]);
        assert(call(OSSetThreadDeallocator, {base, deallocate}).r[3] == other);
        assert(ld32(base + 0x5d0) == deallocate);
        if (kind == 3) call(OSCancelThread, {base});
        else {
            ht->started = true;
            ht->suspend = 0;
            execute(ht);
            t_self = nullptr;
        }
        assert(ht->exited && !held);
        if (kind == 0 || kind == 2) {
            assert(cafe_deallocation::jobs.empty());
            if (kind == 0) assert(call(OSJoinThread, {base, 0}).r[3]);
            else call(OSDetachThread, {base});
        }
        assert(cafe_deallocation::jobs.size() == 1);
        auto task = cafe_deallocation::jobs.front();
        cafe_deallocation::jobs.pop_front();
        assert(!call(OSRunThread, {base, worker, 0, 0}).r[3]);
        assert(!create_thread(base, worker, 0, 0, top, 4096, 16, 2));
        Cpu service{};
        service.r[1] = base + 0x2000;
        cafe_deallocation::deliver(&service, task);
        cafe_deallocation::deliver(&service, task);
        assert(calls == kind + 1 && !ht->deallocating);
        assert(!ht->initialized && !call(OSRunThread, {base, worker, 0, 0}).r[3]);
        g_threads.clear();
        delete ht;
    }
}

static void test_threads() {
    auto* ht = create_thread(base, worker, 3, 5, top, 4096, 16, 2);
    ht->is_main = true;
    assert(call(OSGetDefaultThread, {1}).r[3] == base);
    assert(!call(OSGetDefaultThread, {3}).r[3]);
    ht->is_main = false;
    for (auto core : {0u, 2u}) {
        const auto p = call(OSGetDefaultThread, {core}).r[3];
        auto* idle = host_thread(p);
        assert(idle && idle->exited.load() && idle->core == core && idle->stack_bounds_valid);
        assert(call(OSGetDefaultThread, {core}).r[3] == p);
        g_threads.erase(p);
        delete idle;
    }
    ht->started = true;
    ht->suspend = 0;
    for (mode = 0; mode < 4; ++mode) {
        t_self = nullptr;
        if (mode) {
            launch_ok = false;
            assert(!call(OSRunThread, {base, worker, 0, 0}).r[3]);
            assert(ld32(base+0x5cc) == cleanup);
            launch_ok = true;
            assert(call(OSRunThread, {base, worker, 0, 0}).r[3]);
        }
        assert(!ld32(base+0x5cc));
        if (mode < 3) {
            assert(!call(OSSetThreadCleanupCallback, {base, other}).r[3]);
            assert(call(OSSetThreadCleanupCallback, {base, 0}).r[3] == other);
            assert(!call(OSSetThreadCleanupCallback, {base, cleanup}).r[3]);
            assert(call(OSSetThreadCleanupCallback, {base, 123}).r[3] == cleanup);
            assert(ld32(base+0x5cc) == cleanup);
        }
        execute(ht);
        assert(ht->exited && !ht->cleaning && !held);
        assert(ht->exit_value == (mode == 0 ? 81u : mode == 1 ? 42u : mode == 2 ? UINT32_MAX : 91u));
        assert(ld32(base + osthread::kExitValue) == ht->exit_value);
        assert(calls == std::min(mode+1, 3u));
    }
    assert(!call(OSSetThreadCleanupCallback, {0, cleanup}).r[3]);
    t_self = nullptr;
    g_threads.clear();
    delete ht;
}

namespace coffee_files { struct Blob { size_t size; }; struct Record; }
namespace host {
int file_seek(FILE* fp, uint64_t pos, int whence) { return fseek(fp, long(pos), whence); }
int64_t file_tell(FILE* fp) { return ftell(fp); }
}
#include "files.inc"
static std::mutex g_fs_mutex;
static std::unordered_map<uint32_t, OpenFile> g_files;
struct HostFsCall {};
static void fs_result(Cpu* c, int32_t status) { ret(c, status); }

#include "gx2/generic_display.h"
namespace gx2 {
static uint64_t flips;
static uint64_t flips_presented() { return flips; }
}
struct Pending { uint64_t swap; };
static std::deque<Pending> g_pending_flips;
static unsigned sleeps;
static bool ready = false;
static bool uncapped_benchmark() { return mode == 2; }
static uint64_t flip_due(const Pending& pending) { return pending.swap; }
static auto tick_time(uint64_t) { return std::chrono::steady_clock::now() - 1ms; }
static void update_flips() {
    if (ready && !g_pending_flips.empty()) {
        g_pending_flips.pop_front();
        ++gx2::flips;
        ready = false;
    }
}
namespace threads {
static int current_core() { return 1; }
static void park_sleep_until(std::chrono::steady_clock::time_point deadline) {
    ++sleeps;
    assert(g_flip_mutex.try_lock());
    if (mode == 1) {
        g_pending_flips.pop_front();
        g_pending_flips.push_back({3});
    } else if (mode == 2) ready = true;
    g_flip_mutex.unlock();
    if (mode == 3) std::this_thread::sleep_until(deadline);
}
}
#include "apis.inc"
static void test_flip() {
    gx2::events::callbacks[0] = {other, 100};
    gx2::events::callbacks[1] = {other, 101};
    gx2::display::timeout_ms = 25;
    for (auto type : {1, 0, 0, 1, 0}) assert(gx2::display::pending_pipe_events.push(type));
    gx2::events::callbacks[3] = {other, 42};
    call(GX2WaitForFlip, {});
    assert(pipe_sequence == std::vector<uint32_t>({1, 0, 0, 1, 0}));
    assert(pipe_callbacks == 7 && !gx2::display::pending_pipe_events.size());
    assert(!sleeps);
    g_pending_flips = {{1},{2}};
    ready = true;
    call(GX2WaitForFlip, {});
    assert(!sleeps && g_pending_flips.front().swap == 2);
    mode = 1;
    call(GX2WaitForFlip, {});
    assert(sleeps == 1 && g_pending_flips.front().swap == 3);
    mode = 2;
    call(GX2WaitForFlip, {});
    assert(sleeps == 2 && g_pending_flips.empty());
    mode = 3;
    g_pending_flips = {{4}};
    call(GX2WaitForFlip, {});
    assert(sleeps > 2 && g_pending_flips.front().swap == 4);
    assert(flip_callbacks == 2 && pipe_callbacks == 7);
    assert(gx2::display::misc[0] == 1);
    gx2::display::timeout_ms = UINT32_MAX;
    gx2::display::stopping = true;
    const auto previous = sleeps;
    call(GX2WaitForFlip, {});
    assert(sleeps == previous);
}

static void test_files() {
    auto eof = [](unsigned handle) { return int32_t(call(FSIsEof, {0,0,handle,0}).r[3]); };
    assert(eof(99) == FS_ACCESS_ERROR);
    auto* fp = fopen("data.bin", "wb+");
    assert(fp);
    auto& file = g_files[1];
    file.f = fp;
    assert(eof(1) == FS_END);
    assert(fwrite("abc",1,3,fp) == 3 && !fflush(fp) && file.seek(0));
    assert(eof(1) == FS_OK && file.tell() == 0);
    char buf[3];
    assert(fread(buf,1,3,fp) == 3 && !feof(fp));
    assert(eof(1) == FS_END && file.tell() == 3);
    assert(file.seek(5) && eof(1) == FS_END);
    assert(file.seek(2) && eof(1) == FS_OK);
    coffee_files::Blob resident{3};
    file.resident = &resident;
    assert(file.seek(3) && eof(1) == FS_END && ftell(fp)==2 && file.tell()==3);
    file.cursor=UINT64_MAX; assert(eof(1) == FS_END);
    file.cursor=2; assert(eof(1) == FS_OK);
    fclose(fp);
    auto date = [](uint64_t us) { call(FSTimeToCalendarTime, {uint32_t(us>>32), uint32_t(us), base}); };
    date(0);
    assert(ld32(base+12)==1 && ld32(base+16)==0 && ld32(base+20)==1980 && ld32(base+24)==2);
    date(UINT64_MAX); assert(ld32(base+20)==1980);
    struct stat s{}; s.st_mtime=951827696;  // 2000-02-29 12:34:56 UTC
    fill_stat(base+128,s);
    auto us=ld64(base+128+0x2c);
    assert(us == 636294896000000ull);
    date(us+987654);
    assert(ld32(base)==56 && ld32(base+4)==34 && ld32(base+8)==12);
    assert(ld32(base+12)==29 && ld32(base+16)==1 && ld32(base+20)==2000);
    assert(ld32(base+24)==2 && ld32(base+28)==59 && ld32(base+32)==987 && ld32(base+36)==654);
    call(FSTimeToCalendarTime, {0,0,top-39});
}

static void test_system() {
    assert(call(OSIsHomeButtonMenuEnabled, {}).r[3] == 1);
    call(OSEnableHomeButtonMenu, {0});
    assert(call(OSIsHomeButtonMenuEnabled, {}).r[3] == 0);
    call(OSEnableHomeButtonMenu, {1});
    assert(call(OSIsHomeButtonMenuEnabled, {}).r[3] == 1);
    assert(call(LCGetMaxSize, {}).r[3] == 16384);
    auto first = cafe_lc::allocate(1,16384);
    assert(first && !cafe_lc::allocate(1,1));
    assert(call(LCGetMaxSize, {}).r[3] == 16384);
    assert(cafe_lc::release(1,first));
}
int main(int argc, char** argv) {
    assert(argc==2);
    if (!strcmp(argv[1],"files")) test_files();
    else if (!strcmp(argv[1],"threads")) test_threads();
    else if (!strcmp(argv[1],"deallocate")) test_deallocate();
    else if (!strcmp(argv[1],"flip")) test_flip();
    else if (!strcmp(argv[1],"system")) test_system();
    else return 1;
}
