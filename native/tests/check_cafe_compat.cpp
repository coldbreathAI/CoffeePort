// Production Cafe services extracted by tests/test_cafe_compat.py.
// Single-threaded host schedule gives precise thread/flip interleavings.
#include <sys/stat.h>
#include "state.inc"
#include "hle/os_time.h"

static constexpr auto base = mem::kMem2Start, top = mem::kMem2End;
static constexpr uint32_t worker = 0x02001000, cleanup = worker+4, other = cleanup+4;
namespace dispatch {
static bool lookup(uint32_t pc) { return pc == worker || pc == cleanup || pc == other; }
}
static bool launch_ok = true, held = false;
static void park_gate(HostThread*) {}
static void core_acquire(HostThread*) { assert(!held); held = true; }
static void core_release(HostThread*) { assert(held); held = false; }
static bool start_host_thread(HostThread*) { return launch_ok; }
static uint32_t guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t>);
#include "thread.inc"
static unsigned mode, calls;
static uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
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

static void test_threads() {
    auto* ht = create_thread(base, worker, 3, 5, top, 4096, 16, 2);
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

namespace gx2::display { constexpr uint32_t timeout_ms = 25; }
static std::mutex g_flip_mutex;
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
    call(GX2WaitForFlip, {});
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
    else if (!strcmp(argv[1],"flip")) test_flip();
    else if (!strcmp(argv[1],"system")) test_system();
    else return 1;
}
