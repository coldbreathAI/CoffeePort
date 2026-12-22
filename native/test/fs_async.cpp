// Linux host test for the generic Cafe file service. Link with hle/fs.cpp
// using -DNEXO_GENERIC -std=c++20 -pthread -Inative/include -Inative/src.
#include "runtime.h"
#include "hle/save_root.h"
#include "coffee_return.h"
#include <cassert>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sys/mman.h>
#include <thread>

namespace config { std::string game_dir, save_dir; }
extern "C" const unsigned long long nexo_title_id = 0x0005000012345600ull;
namespace mem {
uint32_t runtime_alloc(uint32_t size, uint32_t align) {
    static uint32_t cursor = 0x1000c000;
    const auto base = (cursor + align - 1) & ~(align - 1);
    cursor = base + size;
    assert(cursor <= 0x10030000);
    return base;
}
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
static void delete_from_callback();

namespace threads {
void block_begin() {}
void block_end() {}
void set_service_core(uint32_t core) { assert(core == 2); }
Cpu* make_service_cpu(const char*, uint32_t) {
    static Cpu cpu{};
    cpu.r[1] = stack;
    cpu.r[13] = 0x1234;
    return &cpu;
}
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

PpcFunc dispatch::lookup(uint32_t addr) {
    return addr == callback ? +[](Cpu*) {} : nullptr;
}
uint32_t guest_call(Cpu* c, uint32_t addr, std::initializer_list<uint32_t> args) {
    assert(addr == callback && std::this_thread::get_id() != main_id);
    assert(c->r[1] == stack && c->r[13] == 0x1234);
    std::lock_guard lk(lock);
    results.emplace_back(args);
    if (results.back().back() == 0xAA) resubmit_from_callback();
    if (results.back().back() == 0xDC) delete_from_callback();
    signal_cv.notify_all();
    if (results.back().back() == 0xED) {
        c->r[1] -= 0x40;
        c->r[13] = 0;
        throw GuestExit{17};
    }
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
void imp_coreinit_FSCancelCommand(Cpu*);
void imp_coreinit_FSGetCurrentCmdBlock(Cpu*);
void imp_coreinit_FSGetUserData(Cpu*);
void imp_coreinit_FSSetUserData(Cpu*);
void imp_coreinit_FSGetCmdPriority(Cpu*);
void imp_coreinit_FSSetCmdPriority(Cpu*);
void imp_coreinit_FSInitCmdBlock(Cpu*);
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
void imp_coreinit_FSGetFreeSpaceSize(Cpu*);
void imp_coreinit_FSOpenFile(Cpu*);
void imp_coreinit_FSOpenFileExAsync(Cpu*);
void imp_nn_temp_TEMPInit(Cpu*);
void imp_nn_temp_TEMPShutdown(Cpu*);
void imp_nn_temp_TEMPCreateAndInitTempDir(Cpu*);
void imp_nn_temp_TEMPMountTempDir(Cpu*);
void imp_nn_temp_TEMPUnmountTempDir(Cpu*);
void imp_nn_temp_TEMPShutdownTempDir(Cpu*);
void imp_nn_temp_TEMPGetDirGlobalPath(Cpu*);
void imp_nn_temp_TEMPGetDirPath(Cpu*);
void imp_nn_temp_TEMPChangeDir(Cpu*);
void imp_nn_temp_TEMPChangeDirAsync(Cpu*);
void imp_nn_temp_TEMPMakeDir(Cpu*);
void imp_nn_temp_TEMPMakeDirAsync(Cpu*);
void imp_nn_temp_TEMPOpenFile(Cpu*);
void imp_nn_temp_TEMPOpenFileAsync(Cpu*);
void imp_nn_temp_TEMPOpenDir(Cpu*);
void imp_nn_temp_TEMPOpenDirAsync(Cpu*);
void imp_nn_temp_TEMPGetStat(Cpu*);
void imp_nn_temp_TEMPGetStatAsync(Cpu*);
void imp_nn_temp_TEMPGetFreeSpaceSize(Cpu*);
void imp_nn_temp_TEMPGetFreeSpaceSizeAsync(Cpu*);
void imp_nn_temp_TEMPRemove(Cpu*);
void imp_nn_temp_TEMPRemoveAsync(Cpu*);
void imp_nn_temp_TEMPRename(Cpu*);
void imp_nn_temp_TEMPRenameAsync(Cpu*);
void imp_nn_temp_TEMPOpenNewFile(Cpu*);
void imp_nn_temp_TEMPOpenNewFileAsync(Cpu*);
void imp_nn_temp_TEMPChangeOthersMode(Cpu*);
void imp_nn_temp_TEMPChangeOthersModeAsync(Cpu*);
void imp_nn_save_SAVEChangeGroupMode(Cpu*);
void imp_nn_save_SAVEChangeGroupModeAsync(Cpu*);
void imp_nn_save_SAVEChangeGroupAndOthersMode(Cpu*);
void imp_nn_save_SAVEChangeGroupAndOthersModeAsync(Cpu*);
void imp_coreinit_FSChangeMode(Cpu*);
void imp_coreinit_FSChangeModeAsync(Cpu*);
void imp_coreinit_FSAChangeMode(Cpu*);
void imp_coreinit_FSAInit(Cpu*);
void imp_coreinit_FSAShutdown(Cpu*);
void imp_coreinit_FSAAddClient(Cpu*);
void imp_coreinit_FSADelClient(Cpu*);
void imp_coreinit_FSAGetClientNum(Cpu*);
void imp_coreinit_FSAOpenFile(Cpu*);
void imp_coreinit_FSAOpenFileEx(Cpu*);
void imp_coreinit_FSACloseFile(Cpu*);
void imp_coreinit_FSAReadFile(Cpu*);
void imp_coreinit_FSAReadFileWithPos(Cpu*);
void imp_coreinit_FSAWriteFile(Cpu*);
void imp_coreinit_FSAWriteFileWithPos(Cpu*);
void imp_coreinit_FSAGetPosFile(Cpu*);
void imp_coreinit_FSASetPosFile(Cpu*);
void imp_coreinit_FSAIsEof(Cpu*);
void imp_coreinit_FSAGetStat(Cpu*);
void imp_coreinit_FSAGetStatFile(Cpu*);
void imp_coreinit_FSAAppendFile(Cpu*);
void imp_coreinit_FSAAppendFileEx(Cpu*);
void imp_coreinit_FSAFlushFile(Cpu*);
void imp_coreinit_FSATruncateFile(Cpu*);
void imp_coreinit_FSAOpenDir(Cpu*);
void imp_coreinit_FSAReadDir(Cpu*);
void imp_coreinit_FSARewindDir(Cpu*);
void imp_coreinit_FSACloseDir(Cpu*);
void imp_coreinit_FSAChangeDir(Cpu*);
void imp_coreinit_FSAGetCwd(Cpu*);
void imp_coreinit_FSAMakeDir(Cpu*);
void imp_coreinit_FSARemove(Cpu*);
void imp_coreinit_FSARename(Cpu*);
void imp_coreinit_FSAGetFreeSpaceSize(Cpu*);
void imp_coreinit_FSAFlushQuota(Cpu*);
void imp_coreinit_FSAFlushVolume(Cpu*);
void imp_coreinit_FSARollbackQuota(Cpu*);
void imp_coreinit_FSARollbackVolume(Cpu*);
void imp_coreinit_FSAGetVolumeInfo(Cpu*);
void imp_coreinit_FSGetVolumeInfo(Cpu*);
void imp_coreinit_FSGetVolumeInfoAsync(Cpu*);
void imp_coreinit_FSAOpenFileByStat(Cpu*);
void imp_coreinit_FSAGetDirSize(Cpu*);
void imp_coreinit_FSAGetEntryNum(Cpu*);
void imp_coreinit_FSAGetStatusStr(Cpu*);
void imp_coreinit_FSARollbackQuotaForce(Cpu*);
void imp_coreinit_FSAFlushMultiQuota(Cpu*);
void imp_coreinit_FSAMount(Cpu*);
void imp_coreinit_FSAUnmount(Cpu*);
void imp_coreinit_FSBindMount(Cpu*);
void imp_coreinit_FSBindUnmount(Cpu*);
void imp_coreinit_FSMount(Cpu*);
void imp_coreinit_FSUnmount(Cpu*);
void imp_coreinit_FSGetMountSource(Cpu*);
void imp_coreinit_FSAddClientEx(Cpu*);
void imp_coreinit_FSSetEmulatedError(Cpu*);
void imp_coreinit_FSGetEmulatedError(Cpu*);
void imp_nn_spm_Initialize__Q2_2nn3spmFv(Cpu*);
void imp_nn_spm_Finalize__Q2_2nn3spmFv(Cpu*);
void imp_nn_spm___ct__Q3_2nn3spm8VolumeIdFPCc(Cpu*);
void imp_nn_spm_Compare__Q3_2nn3spm8VolumeIdCFRCQ3_2nn3spm8VolumeId(Cpu*);
void imp_nn_spm_GetStorageList__Q2_2nn3spmFPQ3_2nn3spm15StorageListItemUi(Cpu*);
void imp_nn_spm_GetStorageInfo__Q2_2nn3spmFPQ3_2nn3spm11StorageInfoQ3_2nn3spm12StorageIndex(Cpu*);
void imp_nn_spm_FindStorageByVolumeId__Q2_2nn3spmFPQ3_2nn3spm12StorageIndexRCQ3_2nn3spm8VolumeId(Cpu*);
void imp_nn_spm_SetDefaultExtendedStorageVolumeId__Q2_2nn3spmFRCQ3_2nn3spm8VolumeId(Cpu*);
void imp_nn_spm_GetDefaultExtendedStorageVolumeId__Q2_2nn3spmFv(Cpu*);
void imp_nn_spm_GetPreviousExtendedStorageVolumeId__Q2_2nn3spmFPbPQ3_2nn3spm8VolumeId(Cpu*);
void imp_coreinit_FSGetMountSourceNext(Cpu*);
void imp_coreinit_FSGetMountSourceNextAsync(Cpu*);
void imp_coreinit_FSGetMountSourceAsync(Cpu*);
void imp_coreinit_FSMountAsync(Cpu*);
void imp_coreinit_FSUnmountAsync(Cpu*);
void imp_coreinit_FSGetDirSize(Cpu*);
void imp_coreinit_FSGetDirSizeAsync(Cpu*);
void imp_coreinit_FSBindMountAsync(Cpu*);
void imp_coreinit_FSBindUnmountAsync(Cpu*);
void imp_coreinit___FSAShimCheckClientHandle(Cpu*);
void imp_coreinit___FSAShimDecodeIosErrorToFsaStatus(Cpu*);
void imp_coreinit_FSAGetBadBlockInfo(Cpu*);
void imp_coreinit_FSAGetFragmentBlockInfo(Cpu*);
void imp_coreinit_FSAGetDeviceInfo(Cpu*);
void imp_coreinit_FSAGetFileSystemInfo(Cpu*);
void imp_coreinit_FSAGetJournalFreeSpaceSize(Cpu*);
void imp_coreinit_FSAGetTransactionBlockPoolAttributes(Cpu*);
void imp_coreinit___FSAShimAllocateBuffer(Cpu*);
void imp_coreinit___FSAShimFreeBuffer(Cpu*);
void imp_coreinit_FSAGetAsyncResult(Cpu*);
void imp_coreinit_FSAFreeAsyncResult(Cpu*);
void imp_coreinit_FSAMakeQuota(Cpu*);
void imp_coreinit_FSARegisterFlushQuota(Cpu*);
void imp_nn_save_SAVEGetFreeSpaceSizeOfDevice(Cpu*);
void imp_nn_save_SAVEGetNoDeleteGroupSaveDirPath(Cpu*);
void imp_nn_save_SAVEInitNoDeleteGroupSaveDir(Cpu*);
void imp_nn_save_SAVECheckSaveDirRequiredUpdate(Cpu*);
void imp_nn_save_SAVEUpdateSaveDir(Cpu*);
void imp_nn_save_SAVEInitSaveDirByAppMeta(Cpu*);
void imp_nn_save_SAVEGetNoDeleteSaveDataPath(Cpu*);
void imp_coreinit_FSOpenFileEx(Cpu*);
void imp_coreinit_FSRollbackQuota(Cpu*);
void imp_coreinit_FSWriteFile(Cpu*);
void imp_coreinit_FSWriteFileWithPos(Cpu*);
void imp_coreinit_FSWriteFileAsync(Cpu*);
void imp_coreinit_FSWriteFileWithPosAsync(Cpu*);
void imp_coreinit_FSFlushFileAsync(Cpu*);
void imp_coreinit_FSAppendFileAsync(Cpu*);
void imp_coreinit_FSTruncateFileAsync(Cpu*);
void imp_coreinit_FSIsEofAsync(Cpu*);
void imp_coreinit_FSOpenDirAsync(Cpu*);
void imp_coreinit_FSReadDirAsync(Cpu*);
void imp_coreinit_FSRewindDirAsync(Cpu*);
void imp_coreinit_FSCloseDirAsync(Cpu*);
void imp_coreinit_FSGetCwdAsync(Cpu*);
void imp_coreinit_FSChangeDirAsync(Cpu*);
void imp_coreinit_FSMakeDirAsync(Cpu*);
void imp_coreinit_FSRemoveAsync(Cpu*);
void imp_coreinit_FSRenameAsync(Cpu*);
void imp_coreinit_FSFlushQuotaAsync(Cpu*);
void imp_coreinit_FSRollbackQuotaAsync(Cpu*);
void imp_coreinit_FSGetFreeSpaceSizeAsync(Cpu*);
void imp_nn_save_SAVEOpenFile(Cpu*);
void imp_nn_save_SAVEMakeDir(Cpu*);
void imp_nn_save_SAVERemove(Cpu*);
void imp_nn_save_SAVEGetFreeSpaceSize(Cpu*);
void imp_nn_save_SAVEInitCommonSaveDir(Cpu*);
void imp_nn_save_SAVEInitAccountSaveDir(Cpu*);
void imp_nn_save_SAVEMakeDirAsync(Cpu*);
void imp_nn_save_SAVERemoveAsync(Cpu*);
void imp_nn_save_SAVERenameAsync(Cpu*);
void imp_nn_save_SAVEGetFreeSpaceSizeAsync(Cpu*);
void imp_nn_save_SAVEOpenFileAsync(Cpu*);
void imp_nn_save_SAVEGetStat(Cpu*);
void imp_nn_save_SAVEGetStatAsync(Cpu*);
void imp_nn_save_SAVEOpenDirAsync(Cpu*);
void imp_nn_save_SAVEChangeDirAsync(Cpu*);
void imp_nn_save_SAVEFlushQuotaAsync(Cpu*);
void imp_nn_save_SAVERollbackQuotaAsync(Cpu*);
void imp_nn_save_SAVEGetStatOtherNormalApplicationAsync(Cpu*);
void imp_nn_save_SAVEOpenDirOtherApplicationAsync(Cpu*);
void imp_nn_save_SAVEOpenFileOtherApplicationAsync(Cpu*);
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
static void delete_from_callback() {
    // The queued job still owns its client buffers. Deletion on the sole
    // worker must fail without cancelling the command or deadlocking.
    set_async(0xDD);
    assert(!call(imp_coreinit_FSGetStatFileAsync, {client, block, resubmit_handle, output, 0, async}));
    assert(call(imp_coreinit_FSDelClient, {client}) == -0x400);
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
static void check_profile_layout() {
    namespace fs = std::filesystem;
    const auto game = fs::path(config::game_dir);
    const auto save = fs::path(config::save_dir);
    auto str = [](const char* value, uint32_t address = path) {
        mem::write_cstr(address, value, 128);
        return address;
    };
    auto size = [&](const char* name) {
        assert(!call(imp_coreinit_FSGetStat, {client, block, str(name), output, 0}));
        return ld32(output + 0x10);
    };
    const auto pack = game / "content/RDashRes/course_res_pack";
    const auto generic = game / "aoc/0010/course_res_pack";
    fs::create_directories(pack);
    fs::create_directories(generic);
    std::ofstream(generic / "1-1.szs") << "data";
    fs::create_directories(save / "80000001");
    const auto legacy_file = save / "80000001/profile.bin";
    const auto slot_file = save / "user/profile.bin";
    std::ofstream(legacy_file) << "legacy";
    std::ofstream(slot_file) << "slot";
    const char* content_name = "/vol/aoc/0010/course_res_pack/1-1.szs";
    const char* legacy_name = "/vol/save/80000001/profile.bin";
    assert(size(content_name) == 4 && size(legacy_name) == 4);
    hle_fs::bundled_aoc = "/content/RDashRes";
    hle_fs::separate_persistent_id = true;
    assert(!aoc_content_ready());
    std::ofstream(pack / "1-1.szs") << "bundled";
    assert(aoc_content_ready() && size(content_name) == 7);
    assert(size(legacy_name) == 6 && size("/vol/save/user/profile.bin") == 4);
    assert(call(imp_coreinit_FSOpenFile,
                {client, block, str(content_name), str("w", mode), output, 0}) == -10);
    assert(call(imp_coreinit_FSRename,
                {client, block, str(legacy_name), str("/vol/save/user/moved", mode), 0}) == -10);
    assert(call(imp_coreinit_FSRemove, {client, block, str("/vol/save/80000001")}) == -10);
    assert(!call(imp_coreinit_FSOpenFile, {client, block, str(legacy_name), str("w", mode), output, 0}));
    auto handle = ld32(output);
    assert(call(imp_coreinit_FSWriteFile, {client, block, str("abc", buffer), 1, 3, handle}) == 3);
    assert(!call(imp_coreinit_FSRollbackQuota, {client, block, str("/vol/save/user"), 0}));
    assert(fs::exists(save / "80000001/profile.bin.nexo-writing"));
    assert(!call(imp_coreinit_FSRollbackQuota, {client, block, str("/vol/save/80000001"), 0}));
    assert(!fs::exists(save / "80000001/profile.bin.nexo-writing"));
    assert(fs::file_size(legacy_file) == 6 && fs::file_size(slot_file) == 4);
    hle_fs::bundled_aoc = nullptr;
    hle_fs::separate_persistent_id = false;
    assert(size(content_name) == 4 && size(legacy_name) == 4);
    std::puts("FS profile: bundled read-only mount and separate legacy save paths passed");
}

static void check_fsa() {
    namespace fs = std::filesystem;
    auto str = [](const char* value, uint32_t address = path) {
        mem::write_cstr(address, value, 128);
        return address;
    };
    const auto root = fs::path(config::save_dir) / "user/fsa";
    assert(call(imp_coreinit_FSAAddClient, {0}) == -0x30001);
    assert(!call(imp_coreinit_FSAInit));
    const auto a = uint32_t(call(imp_coreinit_FSAAddClient, {0}));
    const auto b = uint32_t(call(imp_coreinit_FSAAddClient, {0}));
    assert(a != b && call(imp_coreinit_FSAGetClientNum) == 2);
    assert(call(imp_coreinit_FSGetClientNum) == 1);
    assert(call(imp_coreinit_FSADelClient, {123}) == -0x30025);
    auto decode = [a](int32_t err) {
        return call(imp_coreinit___FSAShimDecodeIosErrorToFsaStatus, {a, uint32_t(err)});
    };
    assert(!decode(0) && decode(127) == 127 && decode(-1) == -0x30023);
    assert(decode(-4) == -0x30025 && decode(-6) == -0x30025 && decode(-8) == -0x30002);
    assert(decode(-12) == -12 && decode(-0x30017) == -0x30017);
    assert(decode(-0x70017) == -0x30017 && decode(-0x70400) == -0x400);
    assert(decode(-0x40017) == -0x40017);
    const auto record = uint32_t(call(imp_coreinit___FSAShimCheckClientHandle, {a}));
    assert(record && ld32(record) == 1 && ld32(record+4) == a);
    assert(!call(imp_coreinit___FSAShimCheckClientHandle, {0}));
    st32(record+4, b);
    assert(uint32_t(call(imp_coreinit___FSAShimCheckClientHandle, {a})) == record && ld32(record+4) == a);
    assert(mem::read_cstr(call(imp_coreinit_FSAGetStatusStr, {0})) == "FS_ERROR_OK");
    assert(mem::read_cstr(call(imp_coreinit_FSAGetStatusStr, {uint32_t(-0x30025)})) == "FS_ERROR_INVALID_CLIENTHANDLE");
    assert(mem::read_cstr(call(imp_coreinit_FSAGetStatusStr, {1234})) == "FS_ERROR_UNKNOWN");
    assert(!call(imp_coreinit_FSAGetVolumeInfo, {a, str("/vol/content"), output}));
    assert(mem::read_cstr(output + 0x13c) == "/vol/content" && !ld32(output + 4));
    assert(!call(imp_coreinit_FSGetVolumeInfo, {client, block, str("/vol/save/user"), output, 0}));
    assert(mem::read_cstr(output + 0x13c) == "/vol/save");
    assert(call(imp_coreinit_FSAGetVolumeInfo, {a, path, 0xfffffffe}) == -0x30023);
    st32(output, 0x1234);
    for (auto service : {imp_coreinit_FSAGetBadBlockInfo, imp_coreinit_FSAGetFragmentBlockInfo,
                         imp_coreinit_FSAGetDeviceInfo, imp_coreinit_FSAGetFileSystemInfo,
                         imp_coreinit_FSAMakeQuota}) {
        assert(call(service, {a, path, output}) == -0x30020);
        assert(call(service, {123, path, output}) == -0x30025);
    }
    assert(!call(imp_coreinit_FSAGetTransactionBlockPoolAttributes, {buffer,buffer+4,buffer+8}));
    assert(ld32(buffer)==0x938 && ld32(buffer+4)==0x940 * ld32(buffer+8));
    std::vector<uint32_t> pool;
    for (unsigned i=0; i < ld32(buffer+8); ++i) {
        assert(!call(imp_coreinit___FSAShimAllocateBuffer, {buffer+12}));
        pool.push_back(ld32(buffer+12));
    }
    assert(call(imp_coreinit___FSAShimAllocateBuffer, {buffer+12}) == -0x3002c);
    const auto result = pool[0] + 0x90c;
    st32(result + 4, result);
    st32(result + 0x10, 4);
    st32(result + 0x28, 987);
    std::memcpy(mem::ptr(buffer+16), mem::ptr(result+4), 16);
    assert(uint32_t(call(imp_coreinit_FSAGetAsyncResult, {buffer+16})) == result);
    assert(uint32_t(call(imp_coreinit_FSAGetAsyncResult, {buffer+32,buffer+16})) == buffer+32);
    assert(ld32(buffer+32+0x28)==987);
    call(imp_coreinit_FSAFreeAsyncResult, {result+1});
    assert(ld32(result+0x28)==987);
    call(imp_coreinit_FSAFreeAsyncResult, {result});
    assert(!call(imp_coreinit_FSAGetAsyncResult, {buffer+16}));
    assert(!call(imp_coreinit___FSAShimAllocateBuffer, {buffer+12}));
    assert(ld32(buffer+12)==pool[0] && !ld32(result+0x28));
    for (auto p : pool) call(imp_coreinit___FSAShimFreeBuffer, {p});
    assert(call(imp_coreinit_FSAMount, {a, str("/dev/sdcard01"), str("/vol/external", mode), 0, 0, 0}) == -0x3001a);
    assert(call(imp_coreinit_FSAUnmount, {a, mode, 2}) == -0x3001a);
    for (auto service : {imp_coreinit_FSBindMount, imp_coreinit_FSBindUnmount, imp_coreinit_FSUnmount})
        assert(call(service, {client, block, path, mode}) == -10);
    assert(call(imp_coreinit_FSMount, {client, block, path, mode}) == -0x400);
    assert(call(imp_coreinit_FSGetMountSource, {client, block, 0, output}) == -2);
    assert(!call(imp_nn_save_SAVEGetFreeSpaceSizeOfDevice, {1}));
    assert(!call(imp_nn_save_SAVEGetFreeSpaceSizeOfDevice, {3}));
    assert(call(imp_nn_save_SAVEGetFreeSpaceSizeOfDevice, {4}) == -6);
    assert(call(imp_nn_save_SAVEGetNoDeleteGroupSaveDirPath, {output,8}) == -6);
    assert(call(imp_nn_save_SAVECheckSaveDirRequiredUpdate, {output,output+2}) == -6);
    assert(!call(imp_nn_save_SAVEUpdateSaveDir));
    assert(call(imp_nn_save_SAVEInitSaveDirByAppMeta, {1,path,output,128,mode,buffer,128}) == -6);
    assert(call(imp_nn_save_SAVEGetNoDeleteSaveDataPath, {0x50000,1,str("../escape"),output,128}) == -6);
    assert(ld32(output) == 0x1234);
    assert(!call(imp_nn_save_SAVECheckSaveDirRequiredUpdate, {output,output+4}));
    assert(!ld32(output) && !ld64(output+4));
    assert(!call(imp_coreinit_FSAGetJournalFreeSpaceSize, {a,str("/vol/save/user"),output}));
    assert(ld64(output) > 0);
    assert(call(imp_coreinit_FSAGetJournalFreeSpaceSize, {a,str("/vol/content"),output}) == -0x30020);
    assert(call(imp_coreinit_FSAGetJournalFreeSpaceSize, {a,str("/vol/save/user"),0}) == -0x30023);
    assert(!call(imp_nn_save_SAVEGetNoDeleteSaveDataPath, {0x50000,1,str("a/b"),output,128}));
    assert(mem::read_cstr(output) == "/vol/storage_mlc01/usr/save/system/no_delete/00050000/00000001/a/b");
    assert(call(imp_coreinit_FSOpenFile, {client,block,output,str("w",mode),buffer,0}) == -10);
    assert(!call(imp_nn_save_SAVEGetNoDeleteGroupSaveDirPath, {output,128}));
    assert(mem::read_cstr(output) == "/vol/storage_mlc01/usr/save/system/no_delete/00050000/12345600");
    call(imp_nn_save_SAVEInitNoDeleteGroupSaveDir);
    assert(!call(imp_coreinit_FSGetStat, {client,block,output,buffer,0}) && ld32(buffer+4)==0x600);
    assert(!call(imp_nn_save_SAVEGetNoDeleteSaveDataPath, {0x50000,0x12345600,str("current.bin"),output,128}));
    assert(!call(imp_coreinit_FSOpenFile, {client,block,output,str("w",mode),buffer,0}));
    assert(!call(imp_coreinit_FSCloseFile, {client,block,ld32(buffer),0}));
    call(imp_nn_save_SAVEInitNoDeleteGroupSaveDir);
    assert(!call(imp_coreinit_FSGetStat, {client,block,output,buffer,0}) && ld32(buffer+16)==0);
    assert(!call(imp_coreinit_FSBindMount, {client, block, str("/vol/content"), str("/vol/alias",mode),0}));
    assert(call(imp_coreinit_FSBindMount, {client, block, path, mode,0}) == -5);
    assert(call(imp_coreinit_FSBindMount, {client, block, path, str("/vol/save",mode),0}) == -10);
    assert(call(imp_coreinit_FSBindMount, {client, block, str("/vol/save/user"), str("/vol/x",mode),0}) == -10);
    assert(!call(imp_coreinit_FSGetVolumeInfo, {client, block, str("/vol/alias"),output,0}));
    assert(mem::read_cstr(output+0x13c) == "/vol/alias");
    assert(!call(imp_coreinit_FSOpenFile, {client,block,str("/vol/alias/sample.bin"),str("r",mode),output,0}));
    const auto alias_file = ld32(output);
    assert(call(imp_coreinit_FSBindUnmount, {client,block,str("/vol/alias"),0}) == -4);
    assert(!call(imp_coreinit_FSCloseFile, {client,block,alias_file,0}));
    assert(call(imp_coreinit_FSOpenFile, {client,block,str("/vol/alias/sample.bin"),str("w",mode),output,0}) == -10);
    assert(!call(imp_coreinit_FSBindUnmount, {client,block,str("/vol/alias"),0}));
    assert(call(imp_coreinit_FSGetStat, {client,block,str("/vol/alias/sample.bin"),output,0}) == -6);
    assert(!call(imp_coreinit_FSAMount, {a, str("/vol/content"), str("/vol/alias",mode), 1, 0, 0}));
    assert(!call(imp_coreinit_FSAGetStat, {a, str("/vol/alias/sample.bin"), output}) && ld32(output+16)==10);
    assert(!call(imp_coreinit_FSAUnmount, {a, mode, 0x80000000u}));
    assert(call(imp_coreinit_FSAGetStat, {a, path, output}) == -0x30022);
    assert(!call(imp_coreinit_FSAOpenFile, {a, str("sample.bin"), str("r", mode), output}));
    auto h = ld32(output);
    assert(call(imp_coreinit_FSAReadFile, {a, buffer, 2, 2, h, 0}) == 2);
    assert(!std::memcmp(mem::ptr(buffer), "0123", 4));
    assert(call(imp_coreinit_FSAReadFileWithPos, {a, buffer, 2, 1, 8, h, 0}) == 1);
    assert(!std::memcmp(mem::ptr(buffer), "89", 2));
    assert(call(imp_coreinit_FSAIsEof, {a, h}) == -0x30005);
    assert(!call(imp_coreinit_FSAGetPosFile, {a, h, output}) && ld32(output) == 10);
    assert(!call(imp_coreinit_FSASetPosFile, {a, h, 0}));
    assert(call(imp_coreinit_FSAReadFile, {b, buffer, 1, 2, h, 0}) == -0x30026);
    assert(call(imp_coreinit_FSAReadFile, {a, 0xfffffffe, 2, 2, h, 0}) == -0x30023);
    assert(call(imp_coreinit_FSAReadFile, {a, buffer, 0x80000000u, 2, h, 0}) == -0x30021);
    assert(call(imp_coreinit_FSADelClient, {a}) == -0x30002);
    assert(call(imp_coreinit_FSCloseFile, {client, block, h, 0}) < 0);
    assert(!call(imp_coreinit_FSACloseFile, {a, h}));
    assert(call(imp_coreinit_FSACloseFile, {a, h}) == -0x30026);
    assert(call(imp_coreinit_FSAOpenFile, {a, path, str("w", mode), output}) == -0x3001A);
    assert(call(imp_coreinit_FSAMakeDir, {a, str("/vol/save/user/../common/escape"), 0x777}) == -0x30022);
    assert(call(imp_coreinit_FSAMakeDir, {a, str("/vol/save/80000002/escape"), 0x777}) == -0x3001A);
    assert(!call(imp_coreinit_FSAMakeDir, {a, str("/vol/save/user/fsa"), 0x777}));
    assert(!call(imp_coreinit_FSAChangeDir, {a, path}));
    assert(!call(imp_coreinit_FSAGetCwd, {b, output, 0x80}) && mem::read_cstr(output) == "/vol/content");
    assert(!call(imp_coreinit_FSAGetCwd, {a, output, 0x80}) && mem::read_cstr(output) == "/vol/save/user/fsa");
    assert(!call(imp_coreinit_FSAOpenFileEx, {a, str("trial"), str("w+", mode), 0x666, 2, 16, output}));
    h = ld32(output);
    assert(!call(imp_coreinit_FSAGetStatFile, {a, h, output}) && ld32(output + 16) == 16);
    assert(call(imp_coreinit_FSAWriteFile, {a, str("1234", buffer), 2, 2, h, 0}) == 2);
    assert(call(imp_coreinit_FSAWriteFileWithPos, {a, str("XY", buffer), 1, 2, 1, h, 0}) == 2);
    assert(call(imp_coreinit_FSAAppendFile, {a, h, 1, 3}) == 3);
    assert(call(imp_coreinit_FSAAppendFileEx, {a, h, 1, 1, 0}) == 1);
    assert(!call(imp_coreinit_FSAGetStatFile, {a, h, output}) && ld32(output + 16) == 20);
    assert(!call(imp_coreinit_FSATruncateFile, {a, h}));
    assert(!call(imp_coreinit_FSAFlushFile, {a, h}));
    assert(!call(imp_coreinit_FSAFlushQuota, {a, str("/vol/save/user")}));
    assert(!call(imp_coreinit_FSAFlushVolume, {a, str("/vol/save")}));
    assert(!call(imp_coreinit_FSARollbackQuota, {b, str("/vol/save/user")}));
    assert(!call(imp_coreinit_FSACloseFile, {a, h}));
    assert(!call(imp_coreinit_FSAGetStat, {a, str("trial"), output}) && ld32(output + 16) == 3);
    assert(!call(imp_coreinit_FSAChangeMode, {a, path, 0x440}));
    assert(!call(imp_coreinit_FSAGetStat, {a, path, output}) && ld32(output + 4) == 0x440);
    assert(call(imp_coreinit_FSAOpenFile, {a, path, str("w", mode), buffer}) == -0x3001a);
    assert(call(imp_coreinit_FSAChangeMode, {a, path, 0x888}) == -0x30021);
    assert(!call(imp_coreinit_FSAChangeMode, {a, path, 0x640}));
    assert(!call(imp_coreinit_FSAOpenFileByStat, {a, output, str("r", mode), path, buffer}));
    assert(!call(imp_coreinit_FSACloseFile, {a, ld32(buffer)}));
    st32(output + 16, 5);
    assert(call(imp_coreinit_FSAOpenFileByStat, {a, output, mode, path, buffer}) == -0x30017);
    assert(call(imp_coreinit_FSAOpenFileByStat, {a, output, str("w",mode), path, buffer}) == -0x30020);
    fs::create_directory(root / "subdir");
    std::ofstream(root / "subdir/sample") << "hello";
    std::ofstream(root / "subdir/sample.nexo-prev") << "hidden";
    assert(!call(imp_coreinit_FSAGetEntryNum, {a, str("."), output}) && ld32(output)==2);
    assert(!call(imp_coreinit_FSAGetDirSize, {a, path, output}) && ld64(output)==8);
    assert(call(imp_coreinit_FSAGetDirSize, {a, str("trial"), output}) == -0x30029);
    fs::remove(root / "subdir/sample");
    fs::remove(root / "subdir/sample.nexo-prev");
    fs::remove(root / "subdir");
    assert(!call(imp_coreinit_FSAFlushMultiQuota, {a, str("/vol/save/user")}));
    assert(!call(imp_coreinit_FSARollbackQuotaForce, {a, path}));
    assert(!call(imp_coreinit_FSAOpenDir, {a, str("."), output}));
    const auto dir = ld32(output);
    assert(call(imp_coreinit_FSAReadDir, {b, dir, output}) == -0x30027);
    assert(!call(imp_coreinit_FSAReadDir, {a, dir, output}) && mem::read_cstr(output + 0x64) == "trial");
    assert(call(imp_coreinit_FSAReadDir, {a, dir, output}) == -0x30004);
    assert(!call(imp_coreinit_FSARewindDir, {a, dir}));
    assert(!call(imp_coreinit_FSAReadDir, {a, dir, output}));
    assert(!call(imp_coreinit_FSACloseDir, {a, dir}));
    assert(!call(imp_coreinit_FSAGetFreeSpaceSize, {a, str("/vol/save/user"), output}) && ld64(output));
    assert(!call(imp_coreinit_FSAOpenFile, {a, str("trial"), str("w", mode), output}));
    assert(!call(imp_coreinit_FSARollbackVolume, {a, str("/vol/save")}));
    assert(!fs::exists(root / "trial.nexo-writing"));
    std::string contents;
    std::ifstream(root / "trial") >> contents;
    assert(contents == "1XY");
    assert(call(imp_coreinit_FSARename, {a, str("trial"), str("/vol/save/common/new", mode)}) == -0x3001A);
    assert(!call(imp_coreinit_FSARename, {a, str("trial"), str("new", mode)}));
    assert(!call(imp_coreinit_FSAGetStat, {a, str("new"), output}) && ld32(output + 4) == 0x640);
    assert(!call(imp_coreinit_FSARemove, {a, str("new")}));
    assert(!call(imp_coreinit_FSAOpenFile, {a, str("test-failure"), str("w",mode), output}));
    const auto bad_writer = ld32(output);
    assert(call(imp_coreinit_FSAAppendFile, {a, bad_writer, 0x80000000u, 2}) == -0x3002a);
    assert(call(imp_coreinit_FSARegisterFlushQuota, {a, str("/vol/content")}) == -0x3001a);
    assert(!call(imp_coreinit_FSARegisterFlushQuota, {a, str("/vol/save/user")}));
    assert(!call(imp_coreinit_FSARegisterFlushQuota, {a, path}));
    assert(!call(imp_coreinit_FSAFlushMultiQuota, {b, str("/vol/save/common")}));
    assert(call(imp_coreinit_FSAFlushMultiQuota, {a, path}) == -0x30019);
    assert(!call(imp_coreinit_FSARollbackQuota, {a, str("/vol/save/user")}));
    assert(!call(imp_coreinit_FSAFlushMultiQuota, {a, str("/vol/save/common")}));
    assert(!fs::exists(root / "test-failure") && !fs::exists(root / "test-failure.nexo-writing"));
    assert(!call(imp_coreinit_FSADelClient, {a}));
    assert(!ld32(record) && !ld32(record+4));
    assert(!call(imp_coreinit___FSAShimCheckClientHandle, {a}));
    assert(!call(imp_coreinit_FSADelClient, {b}));
    assert(!call(imp_coreinit_FSAGetClientNum));
    call(imp_coreinit_FSAShutdown);
    assert(call(imp_coreinit_FSAGetCwd, {a, output, 0x80}) == -0x30001);
    assert(!call(imp_coreinit_FSOpenFileEx, {client, block, str("/vol/save/user/fsa/test"), str("w", mode),
                                              0x666, 2, 24, output}));
    assert(!call(imp_coreinit_FSCloseFile, {client, block, ld32(output), 0}));
    assert(fs::file_size(root / "test") == 24);
    set_async(0x7f);
    st32(stack + 8, 0);
    st32(stack + 12, async);
    assert(!call(imp_coreinit_FSOpenFileExAsync, {client, block, path, mode, 0x666, 2, 8, output}));
    check(block, 0, 0x7f);
    assert(!call(imp_coreinit_FSCloseFile, {client, block, ld32(output), 0}));
    assert(fs::file_size(root / "test") == 8);
    std::puts("FSA: private clients, files, directories, quota isolation and extended opens passed");
}

static void check_storage(bool mounted) {
    constexpr uint32_t ids = client + 0xb000, info = ids + 128;
    constexpr uint32_t first = info + 0x300, second = first + 16, flag = second + 16;
    const auto init = imp_nn_spm_Initialize__Q2_2nn3spmFv;
    const auto finish = imp_nn_spm_Finalize__Q2_2nn3spmFv;
    const auto list = imp_nn_spm_GetStorageList__Q2_2nn3spmFPQ3_2nn3spm15StorageListItemUi;
    const auto describe = imp_nn_spm_GetStorageInfo__Q2_2nn3spmFPQ3_2nn3spm11StorageInfoQ3_2nn3spm12StorageIndex;
    const auto find = imp_nn_spm_FindStorageByVolumeId__Q2_2nn3spmFPQ3_2nn3spm12StorageIndexRCQ3_2nn3spm8VolumeId;
    const auto make = imp_nn_spm___ct__Q3_2nn3spm8VolumeIdFPCc;
    const auto compare = imp_nn_spm_Compare__Q3_2nn3spm8VolumeIdCFRCQ3_2nn3spm8VolumeId;
    const auto set = imp_nn_spm_SetDefaultExtendedStorageVolumeId__Q2_2nn3spmFRCQ3_2nn3spm8VolumeId;
    const auto get = imp_nn_spm_GetDefaultExtendedStorageVolumeId__Q2_2nn3spmFv;
    const auto previous = imp_nn_spm_GetPreviousExtendedStorageVolumeId__Q2_2nn3spmFPbPQ3_2nn3spm8VolumeId;
    assert(call(list,{ids,1}) == -1);
    call(init);
    call(init);
    assert(!call(list,{0,0}) && call(list,{0,1}) == -1);
    st32(ids+16, 0x1234);
    assert(call(list,{ids,1}) == 1 && ld32(ids+16) == 0x1234);
    assert(call(list,{ids,UINT32_MAX}) == (mounted ? 2 : 1));
    assert(ld64(ids)==1 && ld32(ids+12)==1);
    assert(call(describe,{UINT32_MAX,ids}) == -1);
    st32(info + 0x2a8, 0x12345678);
    assert(!call(describe,{info,ids}));
    assert(ld32(info + 0x2a8) == 0x12345678);
    assert(mem::read_cstr(info)=="/vol/storage_mlc01" && mem::read_cstr(info+0x288)=="wfs");
    assert(ld32(info+0x294)==1 && call(find,{ids+64,info+0x298}) && ld64(ids+64)==1);
    if (mounted) {
        assert(!call(describe,{info,ids+16}));
        assert(mem::read_cstr(info)=="/vol/external01" && !ld32(info+0x294));
        assert(call(find,{ids+64,info+0x298}) && ld64(ids+64)==ld64(ids+16));
    } else {
        st64(ids+64,4);
        assert(call(describe,{info,ids+64}) == -1 && mem::read_cstr(info)=="/vol/storage_mlc01");
    }
    mem::write_cstr(ids+32, "12345678901234567", 32);
    assert(uint32_t(call(make,{first,ids+32}))==first);
    call(make,{second,ids+32});
    assert(!call(compare,{first,second}) && ld8(second+15)=='6');
    st8(first+15,'5');
    assert(call(compare,{first,second}) < 0 && !call(find,{ids+64,first}));
    call(get,{ids+32});
    assert(!ld64(ids+32) && !ld64(ids+40));
    call(set,{first});
    call(set,{second});
    call(finish);
    call(get,{ids+32});
    assert(!call(compare,{second,ids+32}));
    assert(call(previous,{flag,ids+32}) && ld8(flag)==1 && !call(compare,{first,ids+32}));
    assert(!call(previous,{ids+32,ids+32}) && !call(make,{first,UINT32_MAX}));
    call(finish);
    assert(call(list,{ids,1}) == -1);
}
static void check_media() {
    namespace fs = std::filesystem;
    constexpr uint32_t extra = client + 0x8000, source = client + 0xa000;
    auto str = [](const char* name, uint32_t address = path) {
        mem::write_cstr(address, name, 128);
        return address;
    };
    uint32_t ctx = 0x100;
    auto run = [&](PpcFunc op, std::initializer_list<uint32_t> args, int32_t expected = 0) {
        set_async(++ctx, false);
        assert(!call(op, args));
        check(block, expected, ctx);
    };
    assert(!call(imp_coreinit_FSAddClientEx, {extra, 0, 0}));
    assert(call(imp_coreinit_FSAddClientEx, {extra, 0, 0}) == -0x400);
    assert(!call(imp_coreinit_FSDelClient, {extra}));
    assert(call(imp_coreinit_FSAddClientEx, {extra, UINT32_MAX, 0}) == -0x400);
    assert(!call(imp_coreinit_FSGetEmulatedError, {client}));
    assert(call(imp_coreinit_FSSetEmulatedError, {client,uint32_t(-0x30040)}) == -0x400);
    assert(!call(imp_coreinit_FSSetEmulatedError, {client,uint32_t(-0x3001c)}));
    assert(call(imp_coreinit_FSGetEmulatedError, {client}) == -0x3001c);
    assert(call(imp_coreinit_FSOpenFile, {client,block,str("/vol/save/user/probe"),str("w",mode),output,0}) == -12);
    assert(!fs::exists(fs::path(config::save_dir)/"user/probe.nexo-writing"));
    run(imp_coreinit_FSGetMountSourceAsync, {client,block,0,source,0,async}, -12);
    assert(!call(imp_coreinit_FSSetEmulatedError, {client,0}));
    run(imp_coreinit_FSGetMountSourceAsync, {client,block,0,source,0,async}, -2);
    check_storage(false);
    const auto root = fs::path(config::game_dir) / "content/.coffee-external01";
    fs::create_directory_symlink(fs::absolute(config::save_dir), root);
    assert(call(imp_coreinit_FSGetMountSource, {client,block,0,source,0}) == -2);
    assert(fs::remove(root));
    fs::create_directories(root / "sub");
    std::ofstream(root / "sub/ok") << "hello";
    fs::create_directory_symlink(fs::absolute(config::save_dir), root / "link");
    fs::create_hard_link(fs::path(config::game_dir)/"content/sample.bin",root/"other");
    assert(!call(imp_coreinit_FSGetMountSource, {client,block,0,source,0}));
    assert(!ld32(source) && mem::read_cstr(source+4) == "external01");
    assert(call(imp_coreinit_FSGetMountSourceNext, {client,block,source,0}) == -2);
    run(imp_coreinit_FSGetMountSourceNextAsync, {client,block,source,0,async}, -2);
    run(imp_coreinit_FSGetMountSourceAsync, {client,block,1,source,0,async}, -2);
    run(imp_coreinit_FSGetMountSourceAsync, {client,block,0,source,0,async});
    assert(call(imp_coreinit_FSMount, {client,block,source,output,124,0}) == -0x400);
    run(imp_coreinit_FSMountAsync, {client,block,source,output,128,0,async});
    assert(mem::read_cstr(output) == "/vol/external01");
    check_storage(true);
    assert(call(imp_coreinit_FSMount, {client,block,source,output,128,0}) == -5);
    assert(!call(imp_coreinit_FSGetDirSize, {client,block,str("/vol/external01"),output,0}));
    assert(ld64(output) == 5);
    assert(call(imp_coreinit_FSGetStat, {client,block,str("/vol/external01/link/user"),output,0}) < 0);
    assert(call(imp_coreinit_FSGetStat, {client,block,str("/vol/external01/other"),output,0}) < 0);
    assert(call(imp_coreinit_FSGetStat, {client,block,str("/vol/content/.coffee-external01/link/user"),output,0}) < 0);
    assert(call(imp_coreinit_FSGetStat, {client,block,str("/vol/external01/../save/user"),output,0}) < 0);
    assert(call(imp_coreinit_FSOpenFile, {client,block,str("/vol/external01/sub/ok"),str("w",mode),output,0}) == -10);
    assert(!call(imp_coreinit_FSOpenFile, {client,block,path,str("r",mode),output,0}));
    const auto h = ld32(output);
    assert(call(imp_coreinit_FSUnmount, {client,block,str("/vol/external01"),0}) == -4);
    assert(!call(imp_coreinit_FSCloseFile, {client,block,h,0}));
    run(imp_coreinit_FSUnmountAsync, {client,block,path,0,async});
    check_storage(false);
    std::puts("SPM: virtual volume list, IDs, lookup, unmount and session preferences passed");
    assert(call(imp_coreinit_FSGetStat, {client,block,str("/vol/external01/sub/ok"),output,0}) < 0);
    assert(!call(imp_coreinit_FSAInit));
    const auto id = uint32_t(call(imp_coreinit_FSAAddClient,{0}));
    assert(!call(imp_coreinit_FSAMount,{id,str("/dev/sdcard01"),str("/vol/external01",mode),0,0,0}));
    assert(!call(imp_coreinit_FSAGetStat,{id,str("/vol/external01/sub/ok"),output}));
    assert(!call(imp_coreinit_FSAUnmount,{id,mode,0}));
    assert(!call(imp_coreinit_FSADelClient,{id}));
    call(imp_coreinit_FSAShutdown);
    assert(fs::file_size(root / "sub/ok") == 5);
    run(imp_coreinit_FSBindMountAsync, {client,block,str("/vol/content/.coffee-external01/sub"),str("/vol/bound",mode),0,async});
    run(imp_coreinit_FSGetDirSizeAsync, {client,block,mode,output,0,async});
    assert(ld64(output) == 5);
    run(imp_coreinit_FSBindUnmountAsync, {client,block,mode,0,async});
    run(imp_coreinit_FSGetDirSizeAsync, {client,block,mode,output,0,async}, -6);
    std::puts("FS mounts: isolated read-only media, symlinks, directory size and async bind passed");
}

static void check_meta() {
    namespace fs = std::filesystem;
    constexpr uint32_t xml = client + 0x30000, icon = client + 0x38000;
    const auto root = fs::path(config::game_dir) / "meta";
    const auto local = fs::path(config::game_dir) / "test-account";
    hle_fs::set_save_root(local.string());
    fs::create_directory(root);
    mem::write_cstr(path, "/vol/meta/meta.xml", 128);
    mem::write_cstr(mode, "/vol/meta/iconTex.tga", 128);
    auto init = [&](uint32_t slot, uint32_t ptr = client + 0x30000, uint32_t size = 0x10040) {
        return call(imp_nn_save_SAVEInitSaveDirByAppMeta, {slot,path,ptr,0x8000,mode,icon,size});
    };
    st32(xml, 0x1234);
    st32(icon, 0x4321);
    std::ofstream(root / "meta.xml") << "<menu><title_id>0005000000010000</title_id></menu>";
    std::string tga(65536+18, 0);
    tga[2]=2; tga[12]=tga[14]=char(128); tga[16]=32;
    std::ofstream(root / "iconTex.tga",std::ios::binary) << tga;
    assert(init(1) == -6 && !fs::exists(local));
    const char* text = "<menu><title_id type=\"hexBinary\">0005000012345600</title_id></menu>";
    std::ofstream(root / "meta.xml") << text;
    assert(init(1, xml+1) == -6 && init(1,xml,0x10000) == -6 && init(2) == -6);
    assert(ld32(xml)==0x1234 && ld32(icon)==0x4321 && !fs::exists(local));
    assert(!init(1) && fs::is_directory(local/"user"));
    assert(mem::read_cstr(xml) == text && !std::memcmp(mem::ptr(icon),tga.data(),tga.size()));
    assert(call(imp_nn_save_SAVECheckSaveDirRequiredUpdate, {output,output+4}) == -6);
    std::ofstream(local/"user/keep") << "preserved";
    assert(!call(imp_nn_save_SAVEUpdateSaveDir) && fs::is_directory(local/"common"));
    assert(!call(imp_nn_save_SAVECheckSaveDirRequiredUpdate, {output,output+4}));
    assert(!ld32(output) && !ld64(output+4) && fs::file_size(local/"user/keep")==9);
    hle_fs::set_save_root("");
    std::puts("SAVE metadata: title identity, size, alignment and non-destructive directory updates passed");
}

static void check_temp() {
    auto str = [](const char* value, uint32_t address = path) {
        mem::write_cstr(address, value, 128);
        return address;
    };
    auto run = [](PpcFunc op, std::initializer_list<uint32_t> args, int32_t expected = 0) {
        set_async(0x91, true);
        assert(!call(op, args));
        check(block, expected, 0x91);
    };
    assert(call(imp_nn_temp_TEMPCreateAndInitTempDir, {8, 0, output}) == -0x400);
    assert(!call(imp_nn_temp_TEMPInit));
    assert(call(imp_nn_temp_TEMPCreateAndInitTempDir, {8, 2, output}) == -0x400);
    assert(!call(imp_nn_temp_TEMPCreateAndInitTempDir, {8, 0, output}));
    const uint32_t hi = ld32(output), lo = ld32(output + 4);
    assert(!call(imp_nn_temp_TEMPGetDirGlobalPath, {hi, lo, output, 128}));
    assert(mem::read_cstr(output).starts_with("/vol/storage_mlc01/usr/tmp/app/"));
    assert(!call(imp_nn_temp_TEMPGetDirPath, {hi, lo, output, 128}));
    const auto prefix = mem::read_cstr(output);
    assert(prefix.starts_with("/vol/temp/"));
    assert(!call(imp_nn_temp_TEMPGetFreeSpaceSize, {client, block, hi, lo, output, 0}) && ld64(output) == 8);
    assert(!call(imp_coreinit_FSAInit));
    const auto id = uint32_t(call(imp_coreinit_FSAAddClient,{0}));
    assert(!call(imp_coreinit_FSAGetVolumeInfo, {id,str(prefix.c_str()),output}));
    assert(mem::read_cstr(output+0x13c) == prefix);
    assert(call(imp_coreinit_FSAGetDeviceInfo, {id,path,output}) == -0x30020);
    assert(!call(imp_nn_temp_TEMPCreateAndInitTempDir, {8192,0,output}));
    const auto disk_hi = ld32(output), disk_lo = ld32(output+4);
    assert(!call(imp_nn_temp_TEMPGetDirGlobalPath, {disk_hi,disk_lo,path,128}));
    assert(!call(imp_coreinit_FSAGetDeviceInfo, {id,path,output}));
    assert(ld64(output+8)==16 && ld32(output+16)==512);
    assert(!call(imp_coreinit_FSAGetFreeSpaceSize, {id,path,output}) && ld64(output)==8192);
    assert(!call(imp_nn_temp_TEMPShutdownTempDir, {disk_hi,disk_lo}));
    assert(call(imp_coreinit_FSAGetDeviceInfo, {id,path,output}) == -0x30022);
    const auto quota = prefix + "/cache";
    assert(call(imp_coreinit_FSAMakeQuota, {id,str(quota.c_str()),0x600,0,1,1}) == -0x3001c);
    assert(!call(imp_coreinit_FSAMakeQuota, {id,path,0x640,0,0,4}));
    assert(call(imp_coreinit_FSAMakeQuota, {id,path,0x640,0,0,4}) == -0x30016);
    assert(!call(imp_coreinit_FSAGetStat, {id,path,output}));
    assert(ld32(output)==0xe0000000u && ld64(output+0x18)==4 && ld32(output+4)==0x640);
    assert(!call(imp_coreinit_FSAGetFreeSpaceSize, {id,path,output}) && ld64(output)==4);
    assert(!call(imp_nn_temp_TEMPOpenFile, {client,block,hi,lo,str("cache/a"),str("w",mode),output,0}));
    const auto cached = ld32(output);
    assert(call(imp_coreinit_FSWriteFile, {client,block,str("abcde",buffer),1,5,cached}) == -12);
    assert(call(imp_coreinit_FSWriteFile, {client,block,buffer,1,3,cached}) == 3);
    assert(!call(imp_coreinit_FSCloseFile, {client,block,cached,0}));
    assert(!call(imp_coreinit_FSGetFreeSpaceSize, {client,block,str(quota.c_str()),output,0}) && ld64(output)==1);
    assert(call(imp_nn_temp_TEMPRename, {client,block,hi,lo,str("cache/a"),str("outside",mode),0}) == -10);
    assert(!call(imp_nn_temp_TEMPRemove, {client,block,hi,lo,str("cache/a"),0}));
    assert(!call(imp_nn_temp_TEMPRemove, {client,block,hi,lo,str("cache"),0}));
    assert(!call(imp_coreinit_FSADelClient, {id}));
    call(imp_coreinit_FSAShutdown);
    assert(call(imp_nn_temp_TEMPMakeDir, {client, block, hi, lo, str("../user/escape"), 0}) == -10);
    run(imp_nn_temp_TEMPMakeDirAsync, {client, block, hi, lo, str("scratch"), 0, async});
    run(imp_nn_temp_TEMPChangeDirAsync, {client, block, hi, lo, str("scratch"), 0, async});
    st32(stack + 8, async);
    run(imp_nn_temp_TEMPOpenFileAsync, {client, block, hi, lo, str("scratch/test"), str("w+", mode), output, 0});
    const auto h = ld32(output);
    assert(call(imp_nn_temp_TEMPShutdownTempDir, {hi, lo}) == -4);
    assert(call(imp_coreinit_FSWriteFile, {client, block, str("ABCDEF", buffer), 1, 6, h}) == 6);
    assert(call(imp_coreinit_FSWriteFile, {client, block, buffer, 1, 3, h}) == -12);
    assert(!call(imp_coreinit_FSCloseFile, {client, block, h, 0}));
    run(imp_nn_temp_TEMPGetFreeSpaceSizeAsync, {client, block, hi, lo, output, 0, async});
    assert(ld64(output) == 2);
    assert(!call(imp_nn_temp_TEMPGetStat, {client, block, hi, lo, str("scratch/test"), output, 0}));
    assert(ld32(output + 16) == 6);
    assert(!call(imp_coreinit_FSGetStat, {client, block, str("test"), output, 0}));
    run(imp_nn_temp_TEMPRenameAsync, {client, block, hi, lo, str("scratch/test"), str("scratch/new", mode), 0, async});
    run(imp_nn_temp_TEMPGetStatAsync, {client, block, hi, lo, str("scratch/new"), output, 0, async});
    assert(ld32(output + 16) == 6);
    assert(!call(imp_nn_temp_TEMPOpenFile, {client, block, hi, lo, path, str("r", mode), output, 0}));
    assert(!call(imp_coreinit_FSCloseFile, {client, block, ld32(output), 0}));
    run(imp_nn_temp_TEMPOpenDirAsync, {client, block, hi, lo, str("scratch"), output, 0, async});
    run(imp_coreinit_FSCloseDirAsync, {client, block, ld32(output), 0, async});
    assert(call(imp_nn_temp_TEMPOpenNewFile, {}) == -14);
    assert(call(imp_nn_temp_TEMPOpenNewFileAsync, {}) == -14);
    run(imp_nn_temp_TEMPChangeOthersModeAsync, {client, block, hi, lo, str("scratch/new"), 0, 0, async});
    assert(!call(imp_nn_temp_TEMPGetStat, {client, block, hi, lo, path, output, 0}));
    assert(ld32(output + 4) == 0x662);
    assert(call(imp_nn_temp_TEMPChangeOthersMode, {client, block, hi, lo, path, 2, 0}) == -10);
    assert(!call(imp_nn_temp_TEMPChangeOthersMode, {client, block, hi, lo, path, 4, 0}));
    run(imp_nn_save_SAVEChangeGroupModeAsync, {client, block, 1, path, 4, 0, async}, -10);
    run(imp_coreinit_FSChangeModeAsync, {client, block, str("new"), 0x400, 0x777, 0, async});
    assert(call(imp_nn_temp_TEMPOpenFile, {client, block, hi, lo, str("scratch/new"), str("w",mode), output, 0}) == -10);
    assert(!call(imp_coreinit_FSChangeMode, {client, block, str("new"), 0x600, 0x600, 0}));
    assert(!call(imp_coreinit_FSGetStat, {client, block, path, output, 0}) && ld32(output+4)==0x600);
    assert(call(imp_coreinit_FSChangeMode, {client, block, str("/vol/content/sample.bin"), 0x600, 0x600, 0}) == -10);
    run(imp_coreinit_FSChangeDirAsync, {client, block, str("/vol/content"), 0, async});
    assert(!call(imp_nn_temp_TEMPUnmountTempDir, {hi, lo}));
    assert(call(imp_nn_temp_TEMPGetStat, {client, block, hi, lo, str("scratch/new"), output, 0}) == -6);
    assert(!call(imp_nn_temp_TEMPMountTempDir, {hi, lo}));
    run(imp_nn_temp_TEMPRemoveAsync, {client, block, hi, lo, str("scratch/new"), 0, async});
    assert(!call(imp_nn_temp_TEMPRemove, {client, block, hi, lo, str("scratch"), 0}));
    assert(!call(imp_nn_temp_TEMPShutdownTempDir, {hi, lo}));
    assert(call(imp_nn_temp_TEMPMountTempDir, {hi, lo}) == -6);
    call(imp_nn_temp_TEMPShutdown);
    for (const auto& entry : std::filesystem::directory_iterator("."))
        assert(!entry.path().filename().string().starts_with(".coffee-temp-"));
    std::puts("TEMP: private mount lifecycle, quota, path isolation and queued operations passed");
}

static void check_selective_cancellation() {
    constexpr uint32_t first = block + 0x1000, second = block + 0x2000, third = block + 0x4000;
    for (auto cmd : {block, first, second, third}) {
        call(imp_coreinit_FSInitCmdBlock, {cmd});
        assert(call(imp_coreinit_FSGetCmdPriority, {cmd}) == 16);
    }
    call(imp_coreinit_FSSetUserData, {second, 0xABC123});
    assert(!call(imp_coreinit_FSSetCmdPriority, {third, 1}));
    assert(call(imp_coreinit_FSSetCmdPriority, {third, 32}) == -0x400);
    assert(call(imp_coreinit_FSGetCmdPriority, {third}) == 1);
    {
        std::unique_lock lk(lock);
        assert(signal_cv.wait_for(lk, std::chrono::seconds(2), [] { return !running; }));
        pause_worker = true;
    }
    set_async(0x20);
    assert(!call(imp_nn_save_SAVEGetFreeSpaceSizeAsync, {client, block, 1, output, 0, async}));
    {
        std::unique_lock lk(lock);
        assert(signal_cv.wait_for(lk, std::chrono::seconds(2), [] { return running; }));
    }
    assert(uint32_t(call(imp_coreinit_FSGetCurrentCmdBlock, {client})) == block);
    assert(!call(imp_coreinit_FSGetCurrentCmdBlock, {client + 0x8000}));
    for (auto cmd : {first, second, third}) {
        set_async(0x21, true);
        assert(!call(imp_nn_save_SAVEGetFreeSpaceSizeAsync, {client, cmd, 1, output, 0, async}));
    }
    assert(!call(imp_coreinit_FSCancelCommand, {client, block})); // Already active.
    assert(!call(imp_coreinit_FSCancelCommand, {client + 0x8000, first}));
    assert(!call(imp_coreinit_FSCancelCommand, {client, second + 4}));
    { std::lock_guard lk(lock); pause_worker = false; signal_cv.notify_all(); }
    check(block, 0, 0x20);
    check(third, 0, 0x21);
    check(first, 0, 0x21);
    check(second, -1, 0x21);
    assert(ld64(output) > 0);
    assert(call(imp_coreinit_FSGetUserData, {second}) == 0xABC123);
    call(imp_coreinit_FSInitCmdBlock, {second});
    assert(!call(imp_coreinit_FSGetUserData, {second}));
    assert(!call(imp_coreinit_FSSetCmdPriority, {third, 16}));
}

static void check_async_saves() {
    namespace fs = std::filesystem;
    const auto user = fs::path(config::save_dir) / "user";
    const auto common = fs::path(config::save_dir) / "common";
    const auto item = user / "slot/data";
    auto str = [](const char* s, uint32_t address = path) {
        mem::write_cstr(address, s, 128);
        return address;
    };
    auto content = [](const fs::path& file) {
        std::ifstream stream(file, std::ios::binary);
        assert(stream);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    uint32_t ctx = 0x30;
    auto run = [&](PpcFunc op, std::initializer_list<uint32_t> args, int32_t expected = 0) {
        ++ctx;
        set_async(ctx, ctx % 2 == 0);
        assert(!call(op, args));
        check(block, expected, ctx);
    };
    auto open = [&](uint32_t slot, const char* name) {
        run(imp_nn_save_SAVEOpenFileAsync, {client, block, slot, str(name), str("w+", mode), output, 0, async});
        return ld32(output);
    };
    assert(!call(imp_nn_save_SAVEInitCommonSaveDir));
    assert(!call(imp_nn_save_SAVEInitAccountSaveDir, {1}));
    run(imp_coreinit_FSGetVolumeInfoAsync, {client, block, str("/vol/content"), output, 0, async});
    assert(mem::read_cstr(output + 0x13c) == "/vol/content");
    run(imp_coreinit_FSGetVolumeInfoAsync, {client, block, str("/vol/unknown"), output, 0, async}, -6);
    assert(call(imp_nn_save_SAVEInitAccountSaveDir, {2}) == -6);
    run(imp_nn_save_SAVEMakeDirAsync, {client, block, 1, str("slot"), 0, async});
    assert(!call(imp_nn_save_SAVEChangeGroupMode, {client, block, 1, path, 0x40, 0}));
    assert(!call(imp_nn_save_SAVEGetStat, {client, block, 1, path, output, 0}) && ld32(output+4)==0x646);
    assert(call(imp_nn_save_SAVEChangeGroupMode, {client, block, 1, path, 0x600, 0}) == -10);
    run(imp_nn_save_SAVEChangeGroupAndOthersModeAsync, {client, block, 1, path, 0x24, 0, async});
    assert(!call(imp_nn_save_SAVEGetStat, {client, block, 1, path, output, 0}) && ld32(output+4)==0x624);
    assert(!call(imp_nn_save_SAVEChangeGroupAndOthersMode, {client, block, 1, path, 0x66, 0}));
    run(imp_nn_save_SAVEMakeDirAsync, {client, block, 0xFE, str("slot"), 0, async}, -5);
    run(imp_nn_save_SAVEMakeDirAsync, {client, block, 1, str("../common/escape"), 0, async}, -10);
    assert(!fs::exists(common / "escape"));
    run(imp_nn_save_SAVEOpenFileAsync,
        {client, block, 2, str("slot/data"), str("w+", mode), output, 0, async}, -6);
    assert(call(imp_nn_save_SAVEOpenFile, {client, block, 2, path, mode, output, 0}) == -6);
    assert(!fs::exists(item));
    const auto h = open(1, "slot/data");
    st32(stack + 8, async);
    st32(stack + 12, 0);
    run(imp_coreinit_FSWriteFileAsync, {client, block, str("abcdef", buffer), 2, 3, h, 0, 0}, 3);
    assert(call(imp_coreinit_FSWriteFileWithPos, {client, block, str("UV", buffer), 1, 2, 2, h, 0}) == 2);
    st32(stack + 8, 0);
    st32(stack + 12, async);
    run(imp_coreinit_FSWriteFileWithPosAsync, {client, block, str("XY", buffer), 2, 1, 1, h, 0}, 1);
    assert(!call(imp_coreinit_FSGetPosFile, {client, block, h, output}) && ld32(output) == 3);
    run(imp_coreinit_FSAppendFileAsync, {client, block, 1, 4, h, 0, async}, 4);
    run(imp_coreinit_FSGetStatFileAsync, {client, block, h, output, 0, async});
    assert(ld32(output + 0x10) == 10);
    run(imp_coreinit_FSIsEofAsync, {client, block, h, 0, async});
    run(imp_coreinit_FSSetPosFileAsync, {client, block, h, 5, 0, async});
    run(imp_coreinit_FSTruncateFileAsync, {client, block, h, 0, async});
    run(imp_coreinit_FSIsEofAsync, {client, block, h, 0, async}, -2);
    run(imp_coreinit_FSFlushFileAsync, {client, block, h, 0, async});
    run(imp_nn_save_SAVEFlushQuotaAsync, {client, block, 1, 0, async});
    assert(!fs::exists(item) && content(user / "slot/data.nexo-writing") == "aXYVe");
    run(imp_coreinit_FSCloseFileAsync, {client, block, h, 0, async});
    assert(content(item) == "aXYVe");
    run(imp_nn_save_SAVEGetStatAsync, {client, block, 1, str("slot/data"), output, 0, async});
    assert(ld32(output + 0x10) == 5);
    run(imp_nn_save_SAVEGetStatAsync, {client, block, 1, output, 0, async});
    assert(ld32(output) == 0x80000000u);

    // Discard one pending write without changing a different slot, the last
    // committed file, or the backup from a previously successful close.
    std::ofstream(user / "slot/data.nexo-prev") << "backup";
    const auto abandoned = open(1, "slot/data"), keep = open(0xFF, "data");
    assert(call(imp_coreinit_FSWriteFile, {client, block, str("new", buffer), 1, 3, abandoned}) == 3);
    assert(call(imp_coreinit_FSWriteFile, {client, block, str("safe", buffer), 1, 4, keep}) == 4);
    run(imp_nn_save_SAVERollbackQuotaAsync, {client, block, 2, 0, async}, -6);
    run(imp_nn_save_SAVERollbackQuotaAsync, {client, block, 0xFE, 0, async});
    run(imp_coreinit_FSCloseFileAsync, {client, block, abandoned, 0, async}, -9);
    run(imp_coreinit_FSCloseFileAsync, {client, block, keep, 0, async});
    assert(content(common / "data") == "safe" && content(item) == "aXYVe");
    assert(content(user / "slot/data.nexo-prev") == "backup");
    assert(!fs::exists(user / "slot/data.nexo-writing"));
    run(imp_nn_save_SAVEOpenDirAsync, {client, block, 1, str("slot"), output, 0, async});
    const auto dir = ld32(output);
    run(imp_coreinit_FSReadDirAsync, {client, block, dir, output, 0, async});
    assert(mem::read_cstr(output + 0x64) == "data" && ld32(output + 0x10) == 5);
    run(imp_coreinit_FSReadDirAsync, {client, block, dir, output, 0, async}, -2);
    run(imp_coreinit_FSRewindDirAsync, {client, block, dir, 0, async});
    run(imp_coreinit_FSReadDirAsync, {client, block, dir, output, 0, async});
    assert(mem::read_cstr(output + 0x64) == "data");
    run(imp_coreinit_FSCloseDirAsync, {client, block, dir, 0, async});
    run(imp_coreinit_FSReadDirAsync, {client, block, dir, output, 0, async}, -8);
    // Both paths must survive stack reuse. The second command resolves its
    // relative path only after the first command changes the working directory.
    { std::lock_guard lk(lock); pause_worker = true; }
    set_async(0x71);
    assert(!call(imp_nn_save_SAVEChangeDirAsync, {client, block, 1, str("slot"), 0, async}));
    set_async(0x72, true);
    assert(!call(imp_coreinit_FSMakeDirAsync, {client, block + 0x1000, str("empty"), 0, async}));
    str("unrelated");
    { std::lock_guard lk(lock); pause_worker = false; signal_cv.notify_all(); }
    check(block, 0, 0x71);
    check(block + 0x1000, 0, 0x72);
    assert(fs::is_directory(user / "slot/empty"));
    run(imp_coreinit_FSGetCwdAsync, {client, block, output, 128, 0, async});
    assert(mem::read_cstr(output) == "/vol/save/user/slot");
    run(imp_coreinit_FSOpenDirAsync, {client, block, str("."), output, 0, async});
    run(imp_coreinit_FSCloseDirAsync, {client, block, ld32(output), 0, async});
    run(imp_coreinit_FSRenameAsync, {client, block, str("empty"), str("renamed", mode), 0, async});
    run(imp_coreinit_FSRemoveAsync, {client, block, str("renamed"), 0, async});
    run(imp_coreinit_FSChangeDirAsync, {client, block, str("/vol/content"), 0, async});
    run(imp_coreinit_FSGetFreeSpaceSizeAsync, {client, block, str("/vol/save/user"), output, 0, async});
    assert(ld64(output) > 0);
    run(imp_coreinit_FSFlushQuotaAsync, {client, block, str("/vol/save/80000001"), 0, async});
    run(imp_coreinit_FSRollbackQuotaAsync, {client, block, str("/vol/content"), 0, async}, -10);
    run(imp_nn_save_SAVERenameAsync, {client, block, 1, str("slot/data"), str("slot/new", mode), 0, async});
    assert(content(user / "slot/new") == "aXYVe");
    run(imp_nn_save_SAVERemoveAsync, {client, block, 1, str("slot/new"), 0, async});
    run(imp_nn_save_SAVERemoveAsync, {client, block, 1, str("slot"), 0, async});
    assert(!fs::exists(user / "slot"));

    st32(output, 0x1234);
    run(imp_nn_save_SAVEGetStatOtherNormalApplicationAsync,
        {client, block, 0, 1, str("data"), output, 0, async}, -6);
    st32(stack + 8, async);
    run(imp_nn_save_SAVEOpenDirOtherApplicationAsync, {client, block, 0, 0, 1, path, output, 0}, -6);
    st32(stack + 8, 0);
    st32(stack + 12, async);
    run(imp_nn_save_SAVEOpenFileOtherApplicationAsync,
        {client, block, 0, 0, 0xFF, path, str("w", mode), output}, -6);
    assert(ld32(output) == 0x1234 && content(common / "data") == "safe");
    for (uint32_t bad : {0u, UINT32_MAX - 3}) {
        assert(call(imp_coreinit_FSReadDirAsync, {client, block, dir, bad, 0, async}) == -0x400);
        assert(call(imp_coreinit_FSWriteFileWithPosAsync, {client, block, bad, 2, 3, 0, h, 0}) == -0x400);
        assert(call(imp_nn_save_SAVEGetStatAsync, {client, block, 1, path, bad, 0, async}) == -0x400);
        assert(call(imp_nn_save_SAVEOpenFileAsync, {client, block, 1, path, bad, output, 0, async}) == -0x400);
        assert(call(imp_nn_save_SAVEMakeDirAsync, {client, block, 1, bad, 0, async}) == -0x400);
    }
    std::puts("FS async saves: positional writes, quotas, slot rollback, directory handles and isolation passed");
}

int main() {
    assert(mmap(mem::ptr(client), 0x50000, PROT_READ | PROT_WRITE,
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
    check_profile_layout();
    check_fsa();
    check_media();
    check_meta();
    check_temp();
    check_selective_cancellation();
    check_async_saves();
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
    using coffee_return::schedule;
    using coffee_return::Status;
    auto never = []() -> bool { assert(false); return false; };
    // A worker is executing and cannot be interrupted by a controller hold.
    std::this_thread::sleep_for(std::chrono::milliseconds(1050));
    assert(schedule(never) == Status::busy);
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
    for (auto bad : {callback + 1, callback + 4}) {
        st32(async, bad);
        assert(call(imp_coreinit_FSGetStatFileAsync, {client, block, handle, output, 0, async}) == -0x400);
    }
    set_async(0, true);
    st32(async+8, 0xfffffffc);
    assert(call(imp_coreinit_FSGetStatFileAsync, {client, block, handle, output, 0, async}) == -0x400);
    set_async(0xED);
    assert(!call(imp_coreinit_FSGetStatFileAsync, {client, block, handle, output, 0, async}));
    check(block, 0, 0xED);
    set_async(0xDC);
    assert(!call(imp_coreinit_FSGetStatFileAsync, {client, block, handle, output, 0, async}));
    check(block, 0, 0xDC);
    check(block, 0, 0xDD);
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
    // Drain callbacks before checking the idle state. A failed next-load must
    // leave the title running with full access to the same save directory.
    auto fail_load = [] { return false; };
    for (int i = 0; i < 200 && schedule(fail_load) == Status::busy; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    assert(schedule(fail_load) == Status::unavailable);
    auto open_slot = [] {
        mem::write_cstr(path, "handoff.bin", 32);
        mem::write_cstr(mode, "w", 4);
        return call(imp_nn_save_SAVEOpenFile, {client, block, 1, path, mode, output, 0});
    };
    assert(!open_slot());
    const auto slot = ld32(output);
    assert(schedule(never) == Status::busy);
    assert(!call(imp_coreinit_FSCloseFile, {client, block, slot, 0}));
    assert(schedule(never) == Status::busy);
    std::this_thread::sleep_for(std::chrono::milliseconds(1050));
    assert(schedule([] { return true; }) == Status::leaving);
    assert(open_slot() < 0);
    assert(!std::filesystem::exists(config::save_dir + "/user/handoff.bin.nexo-writing"));
    assert(!call(imp_coreinit_FSDelClient, {client}));
    assert(call(imp_coreinit_FSDelClient, {client}) == -0x400);
    set_async(7);
    assert(call(imp_coreinit_FSGetStatFileAsync, {client, block, handle, output, 0, async}) == -0x400);
    assert(!call(imp_coreinit_FSGetClientNum));
    std::filesystem::remove_all(tmp);
    std::puts("FS async: block reuse, callbacks, queue, cancellation, ordered reads, seek, stat, EOF and errors passed");
}
