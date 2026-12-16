// Linux host test for the generic Cafe file service. Link with hle/fs.cpp
// using -DNEXO_GENERIC -std=c++20 -pthread -Inative/include -Inative/src.
#include "runtime.h"
#include <cassert>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sys/mman.h>
#include <thread>

namespace config { std::string game_dir, save_dir; }
namespace mem {
std::string read_cstr(uint32_t addr) { return reinterpret_cast<char*>(ptr(addr)); }
void write_cstr(uint32_t addr, const std::string& value, uint32_t length) {
    assert(value.size() < length);
    std::memcpy(ptr(addr), value.c_str(), value.size() + 1);
}
}
namespace wwatch {
void host_write_begin(uint32_t, uint32_t) {}
void host_write_end(uint32_t, uint32_t) {}
}
bool g_trace_hle = false;
void log_msg(const char*, ...) {}
HleReg::HleReg(const char*, const char*, PpcFunc) {}

static std::mutex lock;
static std::condition_variable signal_cv;
static std::vector<std::vector<uint32_t>> results;
static bool pause_worker = false, running = false;
static const auto main_id = std::this_thread::get_id();
static constexpr uint32_t client = 0x10000000, block = client + 0x2004, async = client + 0x5000;
static constexpr uint32_t path = async + 0x10, mode = async + 0x100, output = async + 0x200;
static constexpr uint32_t buffer = output + 0x100, stack = buffer + 0x100;
static constexpr uint32_t callback = 0x2200000, queue = buffer + 0x200;
static uint32_t resubmit_handle;
static void resubmit_from_callback();

namespace threads {
void block_begin() {}
void block_end() {}
void set_service_core(uint32_t core) { assert(core == 2); }
Cpu* make_service_cpu(const char*, uint32_t) { static Cpu cpu{}; return &cpu; }
void service_begin() {
    std::unique_lock lk(lock);
    running = true;
    signal_cv.notify_all();
    signal_cv.wait(lk, [] { return !pause_worker; });
}
void service_end() {
    std::lock_guard lk(lock);
    running = false;
    signal_cv.notify_all();
}
bool ensure_core() { return true; }
void release_core() {}
}

uint32_t guest_call(Cpu*, uint32_t addr, std::initializer_list<uint32_t> args) {
    assert(addr == callback && std::this_thread::get_id() != main_id);
    std::lock_guard lk(lock);
    results.emplace_back(args);
    if (results.back().back() == 0xAA) resubmit_from_callback();
    signal_cv.notify_all();
    return 0;
}
extern "C" void imp_coreinit_FSGetAsyncResult(Cpu*);
extern "C" void imp_coreinit_FSGetFSMessage(Cpu*);
extern "C" void imp_coreinit_OSSendMessage(Cpu* c) {
    assert(arg(c, 0) == queue && arg(c, 2) == 1);
    const uint32_t message = arg(c, 1), result = ld32(message);
    assert(ld32(message + 12) == 8 && result + 12 == message);
    assert(ld32(result) == 0 && ld32(result + 8) == queue);
    Cpu probe{};
    probe.r[3] = ld32(result + 0x20);
    imp_coreinit_FSGetFSMessage(&probe);
    assert(probe.r[3] == message);
    // The guest receives a copy of the message, not necessarily its
    // address inside the command block.
    std::memcpy(mem::ptr(queue + 0x40), mem::ptr(message), 16);
    probe.r[3] = queue + 0x40;
    imp_coreinit_FSGetAsyncResult(&probe);
    assert(probe.r[3] == result);
    guest_call(c, callback, {ld32(result + 0x1C), ld32(result + 0x20),
                             ld32(result + 0x24), ld32(result + 4)});
    ret(c, 1);
}
static void check(uint32_t b, int32_t status, uint32_t ctx) {
    std::unique_lock lk(lock);
    assert(signal_cv.wait_for(lk, std::chrono::seconds(2), [] { return !results.empty(); }));
    assert((results.front() == std::vector<uint32_t>{client, b, uint32_t(status), ctx}));
    results.erase(results.begin());
}

extern "C" {
void imp_coreinit_FSGetClientNum(Cpu*);
void imp_coreinit_FSAddClient(Cpu*);
void imp_coreinit_FSDelClient(Cpu*);
void imp_coreinit_FSCancelAllCommands(Cpu*);
void imp_coreinit_FSOpenFileAsync(Cpu*);
void imp_coreinit_FSGetStatAsync(Cpu*);
void imp_coreinit_FSGetStatFileAsync(Cpu*);
void imp_coreinit_FSReadFileAsync(Cpu*);
void imp_coreinit_FSReadFileWithPosAsync(Cpu*);
void imp_coreinit_FSGetPosFile(Cpu*);
void imp_coreinit_FSGetPosFileAsync(Cpu*);
void imp_coreinit_FSSetPosFileAsync(Cpu*);
void imp_coreinit_FSCloseFileAsync(Cpu*);
void imp_coreinit_FSAppendFile(Cpu*);
void imp_coreinit_FSRemove(Cpu*);
void imp_coreinit_FSMakeDir(Cpu*);
void imp_coreinit_FSRename(Cpu*);
void imp_coreinit_FSCloseFile(Cpu*);
void imp_coreinit_FSGetStat(Cpu*);
void imp_coreinit_FSWriteFile(Cpu*);
void imp_nn_save_SAVEOpenFile(Cpu*);
void imp_nn_save_SAVEMakeDir(Cpu*);
void imp_nn_save_SAVERemove(Cpu*);
void imp_nn_save_SAVEGetFreeSpaceSize(Cpu*);
}
bool aoc_content_ready();
static int32_t call(PpcFunc fn, std::initializer_list<uint32_t> args = {}) {
    Cpu c{};
    c.core = 2;
    c.r[1] = stack;
    int i = 3;
    for (auto v : args) c.r[i++] = v;
    fn(&c);
    return int32_t(c.r[3]);
}
static void set_async(uint32_t ctx, bool use_queue = false) {
    st32(async, use_queue ? 0 : callback);
    st32(async + 4, ctx);
    st32(async + 8, use_queue ? queue : 0);
}
static void resubmit_from_callback() {
    // The callback sees the first result before it reuses its own block.
    const uint32_t message = call(imp_coreinit_FSGetFSMessage, {block});
    const uint32_t result = call(imp_coreinit_FSGetAsyncResult, {message});
    assert(message == ((block + 63) & ~63u) + 0x978 && result == message - 12);
    assert(ld32(result + 4) == 0xAA && ld32(result + 0x24) == 0);
    set_async(0xAB);
    assert(!call(imp_coreinit_FSGetStatFileAsync, {client, block, resubmit_handle, output, 0, async}));
}
static void check_busy_blocks() {
    // The existing command is active and the worker is paused. Two block
    // addresses mapping to the same aligned body must not race each other.
    for (auto addr : {block, block + 4}) {
        assert(call(imp_coreinit_FSCloseFileAsync, {client, addr, 0, 0, async}) == -0x400);
    }
    constexpr uint32_t pending = block + 0x1000;
    std::thread writers[8];
    int32_t statuses[8]{};
    for (unsigned i = 0; i < 8; ++i) {
        writers[i] = std::thread([&, i] {
            statuses[i] = call(imp_coreinit_FSOpenFileAsync,
                               {client, pending, path, mode, output, 0, async});
        });
    }
    for (auto& writer : writers) writer.join();
    int accepted = 0;
    for (auto status : statuses) {
        if (status == 0) ++accepted;
        else assert(status == -0x400);
    }
    assert(accepted == 1);
    assert(!call(imp_coreinit_FSCancelAllCommands, {client}));
    // Cancelled commands still owe their caller one completion.
    assert(call(imp_coreinit_FSCloseFileAsync, {client, pending, 0, 0, async}) == -0x400);
}
static void check_streaming(uint32_t handle) {
    constexpr uint32_t read_block = block + 0x1000, tell_block = block + 0x2000;
    constexpr uint32_t stat_block = block + 0x4000, position = output + 0x80;
    // Keep the worker paused until all requests have captured their inputs.
    { std::lock_guard lk(lock); pause_worker = true; }
    set_async(0x10);
    assert(!call(imp_coreinit_FSSetPosFileAsync, {client, block, handle, 2, 0, async}));
    set_async(0x11, true);
    st32(stack + 8, async);
    st32(stack + 12, 0xFFFFFFFFu);
    assert(!call(imp_coreinit_FSReadFileAsync, {client, read_block, buffer, 2, 3, handle, 0, 0}));
    set_async(0x12);
    assert(!call(imp_coreinit_FSGetPosFileAsync, {client, tell_block, handle, position, 0, async}));
    set_async(0x13, true);
    mem::write_cstr(path, "sample.bin", 32);
    st32(output + 0x10, 0);
    assert(!call(imp_coreinit_FSGetStatAsync, {client, stat_block, path, output, 0, async}));
    mem::write_cstr(path, "missing", 32);
    set_async(0x14);
    st32(stack + 8, 0);
    { std::lock_guard lk(lock); pause_worker = false; signal_cv.notify_all(); }
    check(block, 0, 0x10);
    check(read_block, 3, 0x11);
    check(tell_block, 0, 0x12);
    check(stat_block, 0, 0x13);
    assert(ld32(position) == 8 && ld32(output + 0x10) == 10);
    assert(!std::memcmp(mem::ptr(buffer), "234567", 6));
    assert(!call(imp_coreinit_FSGetStatAsync, {client, block, path, output, 0, async}));
    check(block, -6, 0x14);

    // At position 8 only two bytes remain. A short read and EOF are
    // successful completions and the latter must not advance the cursor.
    st32(stack + 8, async);
    for (auto expected : {2, 0}) {
        set_async(0x15);
        assert(!call(imp_coreinit_FSReadFileAsync, {client, block, buffer, 1, 8, handle, 0, 0}));
        check(block, expected, 0x15);
        assert(!std::memcmp(mem::ptr(buffer), "89", 2));
    }
    set_async(0x16, true);
    assert(!call(imp_coreinit_FSGetPosFileAsync, {client, block, handle, position, 0, async}));
    check(block, 0, 0x16);
    assert(ld32(position) == 10);
    set_async(0x17, true);
    assert(!call(imp_coreinit_FSSetPosFileAsync, {client, block, handle, 0, 0, async}));
    check(block, 0, 0x17);
    assert(!call(imp_coreinit_FSGetPosFile, {client, block, handle, position}) && !ld32(position));

    // Invalid submissions must leave the block free and enqueue no callback.
    set_async(0x18);
    for (auto bad : {0u, UINT32_MAX - 3}) {
        assert(call(imp_coreinit_FSGetStatAsync, {client, block, bad, output, 0, async}) == -0x400);
        assert(call(imp_coreinit_FSGetStatAsync, {client, block, path, bad, 0, async}) == -0x400);
        assert(call(imp_coreinit_FSGetPosFileAsync, {client, block, handle, bad, 0, async}) == -0x400);
        assert(call(imp_coreinit_FSSetPosFileAsync, {client, block, handle, 0, 0, bad}) == -0x400);
        assert(call(imp_coreinit_FSReadFileAsync, {client, block, bad, 2, 3, handle, 0, 0}) == -0x400);
        Cpu c{};
        c.r[1] = bad;
        imp_coreinit_FSReadFileAsync(&c);
        assert(int32_t(c.r[3]) == -0x400);
        imp_coreinit_FSReadFileWithPosAsync(&c);
        assert(int32_t(c.r[3]) == -0x400);
    }
    assert(call(imp_coreinit_FSReadFileAsync, {client, block, buffer, 0x80000000u, 3, handle, 0, 0}) == -0x400);
    // A valid request with a bad file handle fails asynchronously.
    assert(!call(imp_coreinit_FSReadFileAsync, {client, block, buffer, 1, 2, 0, 0, 0}));
    check(block, -9, 0x18);
    assert(!call(imp_coreinit_FSGetPosFileAsync, {client, block, 0, position, 0, async}));
    check(block, -9, 0x18);
    assert(!call(imp_coreinit_FSSetPosFileAsync, {client, block, 0, 0, 0, async}));
    check(block, -9, 0x18);
}
static void check_saves() {
    namespace fs = std::filesystem;
    config::save_dir = config::game_dir + "/save";
    fs::create_directory(config::save_dir);
    auto file = [&](const char* name) {
        return fs::path(config::save_dir) / "user" / name;
    };
    auto str = [](const char* value, uint32_t addr = path) {
        mem::write_cstr(addr, value, 128);
        return addr;
    };
    auto mutate = [&](PpcFunc op, const char* name, uint32_t slot = 1) {
        return call(op, {client, block, slot, str(name), 0});
    };
    auto rename = [&](const char* from, const char* to) {
        return call(imp_coreinit_FSRename, {client, block, str(from), str(to, mode), 0});
    };
    auto open = [&](const char* flags) {
        assert(!call(imp_nn_save_SAVEOpenFile, {client, block, 1, str("save.bin"), str(flags, mode), output, 0}));
        return ld32(output);
    };
    auto close = [&](uint32_t h) { return call(imp_coreinit_FSCloseFile, {client, block, h, 0}); };
    assert(!call(imp_nn_save_SAVEGetFreeSpaceSize, {client, block, 1, output}));
    assert(ld64(output) > 0 && ld64(output) <= fs::space(config::save_dir).capacity);
    assert(call(imp_nn_save_SAVEGetFreeSpaceSize, {client, block, 2, output}) == -6);
    assert(call(imp_nn_save_SAVEGetFreeSpaceSize, {client, block, 1, 0xFFFFFFFC}) == -0x400);
    assert(!mutate(imp_nn_save_SAVEMakeDir, "slot"));
    assert(mutate(imp_nn_save_SAVEMakeDir, "slot", 0xFE) == -5);
    assert(!mutate(imp_nn_save_SAVEMakeDir, "slot", 0xFF));
    assert(mutate(imp_nn_save_SAVERemove, "../common/slot") == -10);
    assert(mutate(imp_nn_save_SAVERemove, "slot", 0) == -6);
    assert(!mutate(imp_nn_save_SAVERemove, "slot", 0xFF));
    assert(fs::is_directory(file("slot")));
    assert(call(imp_coreinit_FSRemove, {client, block, str("/vol/save/user")}) == -10);
    assert(call(imp_coreinit_FSRemove, {client, block, str("/vol/content/sample.bin")}) == -10);
    assert(!call(imp_coreinit_FSMakeDir, {client, block, str("/vol/save/user/slot/test")}));
    assert(mutate(imp_nn_save_SAVERemove, "slot") < 0);
    assert(!call(imp_coreinit_FSRemove, {client, block, str("/vol/save/user/slot/test")}));
    assert(!mutate(imp_nn_save_SAVERemove, "slot"));
    assert(mutate(imp_nn_save_SAVERemove, "slot") == -6);
    auto h = open("w+");
    assert(call(imp_coreinit_FSWriteFile, {client, block, str("ABC", buffer), 1, 3, h}) == 3);
    assert(call(imp_coreinit_FSAppendFile, {client, block, 2, 5, h}) == 5);
    assert(!call(imp_coreinit_FSGetPosFile, {client, block, h, output}) && ld32(output) == 3);
    assert(mutate(imp_nn_save_SAVERemove, "save.bin") == -4);
    assert(mutate(imp_nn_save_SAVERemove, "save.bin.NEXO-WRITING") == -10);
    assert(!close(h));
    assert(fs::file_size(file("save.bin")) == 13);
    h = open("r");
    assert(call(imp_coreinit_FSAppendFile, {client, block, 2, 5, h}) == -9);
    assert(rename("/vol/save/80000001/save.bin", "/vol/save/user/new") == -4);
    assert(!close(h));
    h = open("w+");
    assert(call(imp_coreinit_FSAppendFile, {client, block, 0x80000000u, 2, h}) == -11);
    assert(close(h) < 0 && fs::file_size(file("save.bin")) == 13);
    h = open("w+");
    assert(call(imp_coreinit_FSWriteFile, {client, block, str("DEF", buffer), 1, 3, h}) == 3);
    assert(!close(h));
    assert(fs::file_size(file("save.bin.nexo-prev")) == 13);
    assert(rename("/vol/save/user/save.bin", "/vol/content/sample.bin") == -10);
    assert(rename("/vol/save/user/save.bin", "/vol/save/common/save.bin") == -10);
    assert(!rename("/vol/save/80000001/save.bin", "/vol/save/user/new"));
    assert(fs::file_size(file("new")) == 3 && fs::file_size(file("new.nexo-prev")) == 13);
    assert(call(imp_coreinit_FSGetStat, {client, block, str("/vol/save/user/save.bin"), output}) == -6);
    assert(!mutate(imp_nn_save_SAVERemove, "new"));
    assert(call(imp_coreinit_FSGetStat, {client, block, str("/vol/save/user/new"), output}) == -6);
    std::error_code ec;
    fs::create_directory_symlink(fs::absolute(config::game_dir + "/content"), file("link"), ec);
    if (!ec) assert(mutate(imp_nn_save_SAVERemove, "link/sample.bin") == -10);
    assert(fs::file_size(config::game_dir + "/content/sample.bin") == 10);
    std::puts("FS save: slot isolation, free space, append, rename, recovery and removal passed");
}
int main() {
    assert(mmap(mem::ptr(client), 0x10000, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == mem::ptr(client));
    char tmp[] = "./fs-sandbox-XXXXXX";
    assert(mkdtemp(tmp));
    config::game_dir = tmp;
    std::filesystem::create_directories(config::game_dir + "/content");
    std::ofstream(config::game_dir + "/content/sample.bin") << "0123456789";
    assert(!aoc_content_ready());
    std::filesystem::create_directories(config::game_dir + "/aoc/0002");
    assert(aoc_content_ready());
    assert(!call(imp_coreinit_FSGetClientNum));
    assert(!call(imp_coreinit_FSAddClient, {client}));
    assert(call(imp_coreinit_FSGetClientNum) == 1);
    for (auto bad : {0u, UINT32_MAX - 3}) {
        assert(!call(imp_coreinit_FSGetAsyncResult, {bad}));
        assert(!call(imp_coreinit_FSGetFSMessage, {bad}));
        st32(buffer, bad);
        assert(!call(imp_coreinit_FSGetAsyncResult, {buffer}));
    }
    check_saves();
    mem::write_cstr(path, "sample.bin", 32);
    mem::write_cstr(mode, "r", 4);
    set_async(1);
    { std::lock_guard lk(lock); pause_worker = true; }
    assert(!call(imp_coreinit_FSOpenFileAsync, {client, block, path, mode, output, 0, async}));
    // Simulate the end of the submitting function's stack frame.
    mem::write_cstr(path, "missing", 32);
    mem::write_cstr(mode, "w", 4);
    set_async(2);
    {
        std::unique_lock lk(lock);
        assert(signal_cv.wait_for(lk, std::chrono::seconds(2), [] { return running; }));
    }
    check_busy_blocks();
    { std::lock_guard lk(lock); pause_worker = false; signal_cv.notify_all(); }
    check(block, 0, 1);
    check(block + 0x1000, -1, 2);
    const uint32_t handle = ld32(output);
    assert(handle != 0);
    // Both the cancelled block and the active block become reusable.
    set_async(0xA9);
    assert(!call(imp_coreinit_FSGetStatFileAsync, {client, block + 0x1000, handle, output, 0, async}));
    check(block + 0x1000, 0, 0xA9);
    resubmit_handle = handle;
    set_async(0xAA);
    assert(!call(imp_coreinit_FSGetStatFileAsync, {client, block, handle, output, 0, async}));
    check(block, 0, 0xAA);
    check(block, 0, 0xAB);
    set_async(3, true);
    assert(!call(imp_coreinit_FSGetStatFileAsync, {client, block, handle, output, 0, async}));
    check(block, 0, 3);
    assert(ld32(output + 0x10) == 10);
    check_streaming(handle);
    set_async(4);
    st32(stack + 8, 0);
    st32(stack + 12, async);
    assert(!call(imp_coreinit_FSReadFileWithPosAsync, {client, block, buffer, 2, 3, 3, handle, 0}));
    check(block, 3, 4);
    assert(!std::memcmp(mem::ptr(buffer), "345678", 6));
    assert(!call(imp_coreinit_FSGetPosFile, {client, block, handle, output}));
    assert(ld32(output) == 9);
    set_async(5);
    assert(!call(imp_coreinit_FSCloseFileAsync, {client, block, handle, 0, async}));
    check(block, 0, 5);
    assert(call(imp_coreinit_FSGetPosFile, {client, block, handle, output}) < 0);
    set_async(6);
    mem::write_cstr(mode, "r", 4);
    assert(!call(imp_coreinit_FSOpenFileAsync, {client, block, path, mode, output, 0, async}));
    check(block, -6, 6);
    assert(!call(imp_coreinit_FSDelClient, {client}));
    assert(!call(imp_coreinit_FSGetClientNum));
    std::filesystem::remove_all(tmp);
    std::puts("FS async: block reuse, callbacks, queue, cancellation, ordered reads, seek, stat, EOF and errors passed");
}
