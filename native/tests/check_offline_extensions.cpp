// SPDX-License-Identifier: MPL-2.0
// Exercise the guest ABI with synthetic MEM2. No accounts or save mounts.
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include "../src/runtime.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/offline_olv.cpp"
extern "C" const unsigned long long nexo_title_id = 0x0005000012345600ull;
#include "../src/hle/fs.cpp"

HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
constexpr uint32_t base = mem::kMem2Start, bytes = 0x10000;
constexpr uint32_t borrowed = base + 0xe000;
uint32_t mem::runtime_alloc(uint32_t size, uint32_t align) {
    static unsigned calls = 0;
    assert(++calls == 1 && size == 256 && borrowed % align == 0);
    return borrowed;
}

// Probing another title must not even decode a path or a mode.
std::string mem::read_cstr(uint32_t) { std::abort(); }
void mem::write_cstr(uint32_t, const std::string&, uint32_t) { std::abort(); }

// Keep unrelated services unreachable, including asynchronous file operations.
namespace config { std::string game_dir, save_dir; }
bool g_trace_hle = false;
void log_msg(const char*, ...) { std::abort(); }
os_time::Calendar os_time::to_calendar(int64_t) { std::abort(); }
void wwatch::host_write_begin(uint32_t, uint32_t) { std::abort(); }
void wwatch::host_write_end(uint32_t, uint32_t) { std::abort(); }
void threads::block_begin() { std::abort(); }
void threads::block_end() { std::abort(); }
void threads::set_service_core(uint32_t) { std::abort(); }
Cpu* threads::make_service_cpu(const char*, uint32_t) { std::abort(); }
void threads::service_begin() { std::abort(); }
void threads::service_end() { std::abort(); }
bool threads::ensure_core() { std::abort(); }
void threads::release_core() { std::abort(); }
PpcFunc dispatch::lookup(uint32_t) { std::abort(); }
uint32_t guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t>) { std::abort(); }
extern "C" void imp_coreinit_OSSendMessage(Cpu*) { std::abort(); }

static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args) {
    Cpu cpu{};
    assert(args.size() <= 8);
    std::copy(args.begin(), args.end(), cpu.r + 3);
    fn(&cpu);
    return cpu.r[3];
}

static void check_community() {
    constexpr uint32_t object = base + 0x1000, out = base + 0x6000;
    constexpr uint32_t missing = 0xc1106800, offline = 0xc1106680;
    assert(call(imp_nn_olv_GetAppDataSize__Q3_2nn3olv18DownloadedDataBaseCFv, {object}) == 0);
    const auto id = call(imp_nn_olv_GetPostId__Q3_2nn3olv18DownloadedPostDataCFv, {object});
    assert(id == borrowed);
    assert(call(imp_nn_olv_GetPostId__Q3_2nn3olv18DownloadedDataBaseCFv, {object}) == id);
    for (unsigned i = 0; i < 32; ++i) assert(ld8(id + i) == 0);

    // Missing Mii data does not write to the 96-byte output or its guards.
    // A failed setter must never read the supplied buffers, even at MEM2's end.
    for (uint32_t p : {out, 0u, mem::kMem2End - 1u, 0xffffffffu}) {
        assert(call(imp_nn_olv_GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData,
                    {object, p}) == missing);
        assert(call(imp_nn_olv_SetSearchKey__Q3_2nn3olv19UploadPostDataParamFPCwUc,
                    {object, p, 0xff}) == offline);
        assert(call(imp_nn_olv_SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw,
                    {object, p}) == offline);
        assert(call(imp_nn_olv_SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw,
                    {object, p}) == offline);
        for (auto size : {0u, 256u, 0xffffffffu}) {
            assert(call(imp_nn_olv_AddStampData__Q3_2nn3olv28UploadPostDataByPostAppParamFPCUcUi,
                        {object, p, size}) == offline);
            assert(call(imp_nn_olv_SetWork__Q3_2nn3olv28UploadPostDataByPostAppParamFPUcUi,
                        {object, p, size}) == offline);
        }
    }
    assert(call(imp_nn_olv___dt__Q3_2nn3olv28UploadPostDataByPostAppParamFv, {object}) == 0);
    for (auto p = base; p < base + bytes; ++p)
        assert(ld8(p) == ((p >= borrowed && p < borrowed + 256) ? 0 : 0xa5));
}

static void check_other_saves() {
    constexpr uint32_t client = base + 4, block = base + 0x2008, out = base + 0x4000;
    constexpr uint32_t absent = uint32_t(-6), detail = uint32_t(-0x30017);
    constexpr uint32_t path = out + 0x100, mode = path + 0x80;
    std::memcpy(mem::ptr(path), "example.dat", sizeof("example.dat"));
    std::memcpy(mem::ptr(mode), "w", 2);
    for (uint32_t p : {path, 0u, 0xffffffffu}) {
        assert(call(imp_nn_save_SAVEGetStatOtherApplication,
                    {client, block, 0x50000, 0x123400, p, out, 8}) == absent);
        assert(call(imp_coreinit_FSGetLastError, {client}) == detail);
        for (auto slot : {1u, 2u, 0xfeu, 0xffu}) {
            assert(call(imp_nn_save_SAVEOpenFileOtherApplication,
                        {client, block, 0x50000, 0x123400, slot, p, mode, out}) == absent);
            assert(call(imp_coreinit_FSGetLastError, {client}) == detail);
            assert(call(imp_coreinit_FSGetErrorCodeForViewer, {client, block}) == 0);
        }
        for (auto a = out - 4; a < path; ++a) assert(ld8(a) == 0xa5);
    }
    assert(call(imp_nn_save_SAVEGetStatOtherApplication, {0, 0}) == absent);
    assert(call(imp_nn_save_SAVEOpenFileOtherApplication, {0, 0}) == absent);
}

int main() {
    auto* data = mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == data);
#else
    assert(mmap(data, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == data);
#endif
    std::memset(data, 0xa5, bytes);
    check_community();
    check_other_saves();
#ifdef _WIN32
    assert(VirtualFree(data, 0, MEM_RELEASE));
#else
    assert(munmap(data, bytes) == 0);
#endif
}
