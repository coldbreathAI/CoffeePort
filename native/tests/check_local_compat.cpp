// SPDX-License-Identifier: MPL-2.0
// Guest-side ABI checks. Only the first 64 KiB of MEM2 are required.
#include <algorithm>
#include <cassert>
#include <cstring>
#include <string_view>
#define NEXO_GENERIC 1
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/local_services.cpp"
#include "../src/hle/offline_olv.cpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
extern "C" void imp_coreinit_OSGetTime(Cpu*) { std::abort(); }
extern "C" void imp_coreinit_OSTicksToCalendarTime(Cpu*) { std::abort(); }
uint32_t mem::runtime_alloc(uint32_t, uint32_t) { std::abort(); }
void mem::write_cstr(uint32_t, const std::string&, uint32_t) { std::abort(); }

constexpr uint32_t base = mem::kMem2Start, bytes = 0x10000, stack = base + 0x8000;
constexpr uint32_t sentinel = 0xa5a5a5a5u, error = 0xa0000000u, out = base + 0x104;
constexpr uint32_t callback = 0x02001000;
unsigned completions = 0;

PpcFunc dispatch::lookup(uint32_t fn) {
    return fn == callback || fn == callback + 4 ? +[](Cpu*) { std::abort(); } : nullptr;
}

uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    assert(fn == callback && args.size() == 2);
    const auto* v = args.begin();
    assert(v[1] == out && v[0] >= c->r[1]+8 && v[0] < stack && ld32(v[0]) == error);
    st32(v[1],ld32(v[0]));
    ++completions;
    return 42;
}

static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args = {}, uint32_t sp = stack) {
    Cpu cpu{};
    std::copy(args.begin(),args.end(),cpu.r + 3);
    cpu.r[1] = sp;
    fn(&cpu);
    assert(cpu.r[1] == sp);
    return cpu.r[3];
}

static void identity() {
    const auto avatar = imp_nn_act_GetMii__Q2_2nn3actFP12FFLStoreData;
    const auto by_slot = imp_nn_act_GetMiiEx__Q2_2nn3actFP12FFLStoreDataUc;
    const auto name = imp_nn_act_GetMiiName__Q2_2nn3actFPw;
    const auto by_slot_name = imp_nn_act_GetMiiNameEx__Q2_2nn3actFPwUc;
    constexpr uint32_t other = out + 128, text = out + 256;
    assert(call(avatar,{out}) == 0 && ld32(out-4) == sentinel && ld32(out+96) == sentinel);
    assert(ld8(out) == 3 && ld8(out+3) == 0x30);
    // Independent CRC residue of the full record including the checksum.
    unsigned rem = 0;
    for (unsigned i = 0; i < 96; ++i) {
        for (int j = 7; j >= 0; --j) {
            rem = rem*2 + ((ld8(out+i) >> j) & 1);
            if (rem & 0x10000) rem ^= 0x11021;
        }
    }
    assert(rem == 0);
    assert(call(name,{text}) == 0 && ld16(text+22) == 0xa5a5 && ld16(text-2) == 0xa5a5);
    for (unsigned i = 0; i < 11; ++i) {
        const unsigned ch = i < 6 ? "Player"[i] : 0;
        assert(ld16(text+i*2) == ch);
        if (i < 10) assert(ld16(out+0x1a+i*2) == (ch << 8));
    }
    for (auto slot : {1u,0xfeu}) {
        assert(call(by_slot,{other,slot}) == 0 && !std::memcmp(mem::ptr(out),mem::ptr(other),96));
        assert(call(by_slot_name,{other,slot}) == 0 && !std::memcmp(mem::ptr(text),mem::ptr(other),22));
    }
    assert(call(by_slot,{other,2}) == error && ld32(other) == 0);
    assert(call(by_slot_name,{other,0}) == error);
    assert(call(name,{text+1}) == error && ld16(text) == 'P');
    for (auto bad : {0u,0x10000u,0xfffffffeu,mem::kMem2End-16}) {
        assert(call(avatar,{bad}) == error && call(name,{bad}) == error);
    }
    assert(call(imp_nn_fp_Initialize__Q2_2nn2fpFv) == 0);
    assert(call(imp_nn_fp_GetMyMii__Q2_2nn2fpFP12FFLStoreData,{other}) == 0);
    assert(!std::memcmp(mem::ptr(other),mem::ptr(out),96));
    assert(call(imp_nn_fp_GetMyScreenName__Q2_2nn2fpFPw,{other}) == 0);
    assert(!std::memcmp(mem::ptr(text),mem::ptr(other),22));
    assert(call(imp_nn_fp_GetMyPrincipalId__Q2_2nn2fpFv) == 0);
    assert(call(imp_nn_fp_GetMyAccountId__Q2_2nn2fpFPc,{other}) == error && !ld8(other));
}
static void friends_offline() {
    const auto login = imp_nn_fp_LoginAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv;
    const auto list = imp_nn_fp_GetFriendList__Q2_2nn2fpFPUiT1UiT3;
    const auto all = imp_nn_fp_GetFriendListAll__Q2_2nn2fpFPUiT1UiT3;
    const auto ids = imp_nn_fp_GetFriendAccountId__Q2_2nn2fpFPA17_cPCUiUi;
    assert(call(login,{callback,out}) == error && !completions);
    assert(call(list,{out+4,out,0,100}) == error && !ld32(out));
    assert(call(imp_nn_fp_Initialize__Q2_2nn2fpFv) == 0);
    assert(call(login,{0,out}) == error && call(login,{callback+1,out}) == error);
    assert(call(login,{callback+8,out}) == error && call(login,{callback,out},0) == error);
    assert(!completions && !ld32(out));
    assert(call(login,{callback,out}) == 0 && completions == 1 && ld32(out) == error);
    assert(ld32(stack) == sentinel && ld32(out+4) == sentinel);
    assert(!call(imp_nn_fp_HasLoggedIn__Q2_2nn2fpFv) && !call(imp_nn_fp_IsOnline__Q2_2nn2fpFv));
    for (auto fn : {list, all}) {
        assert(call(fn,{out+4,out,0,100}) == 0 && !ld32(out) && ld32(out+4) == sentinel);
        assert(call(fn,{0,out,0,0}) == 0);
        assert(call(fn,{0,out,0,1}) == error && call(fn,{out+4,out+1,0,1}) == error);
    }
    assert(call(ids,{0,0,0}) == 0 && call(ids,{out+4,out+8,1}) == error && ld32(out+4) == sentinel);
    assert(call(imp_nn_fp_Logout__Q2_2nn2fpFv) == 0);
    assert(call(imp_nn_fp_Finalize__Q2_2nn2fpFv) == 0);
    assert(call(login,{callback,out}) == error && completions == 1);
}

static void microphone() {
    for (uint32_t instance : {0u,1u,99u}) {
        assert(call(imp_mic_MICInit,{instance,0,out+32,out}) == ~0u);
        assert(ld32(out) == uint32_t(-8) && ld32(out+32) == sentinel);
    }
    assert(call(imp_mic_MICInit,{0,0,0,out+1}) == ~0u && ld32(out+4) == sentinel);
    assert(call(imp_mic_MICInit,{0,0,0,0}) == ~0u);
    for (auto fn : {imp_mic_MICOpen,imp_mic_MICClose,imp_mic_MICUninit,
                    imp_mic_MICSetState,imp_mic_MICSetDataConsumed})
        assert(call(fn,{~0u}) == uint32_t(-2));
    assert(call(imp_mic_MICGetStatus,{~0u,out}) == uint32_t(-2));
    assert(!ld32(out) && !ld32(out+4) && !ld32(out+8) && ld32(out+12) == sentinel);
    assert(call(imp_mic_MICGetStatus,{0,mem::kMem2End-4}) == uint32_t(-2));
    assert(call(imp_mic_MICGetState,{~0u,1,out+12}) == uint32_t(-2));
    assert(!ld32(out+12) && ld32(out+16) == sentinel);
}

static void external_data() {
    const auto download = imp_nn_olv_DownloadExternalBinaryData__Q3_2nn3olv18DownloadedDataBaseCFPvPUiUi;
    assert(!call(imp_nn_olv_GetExternalBinaryDataSize__Q3_2nn3olv18DownloadedDataBaseCFv,{out+4}));
    assert(call(download,{out+4,out+8,out,32}) == error && !ld32(out));
    assert(call(download,{out+4,out+8,~0u,32}) == error);
    assert(call(imp_nn_olv_SetExternalBinaryData__Q3_2nn3olv15UploadParamBaseFPCUcUi,{out+4,out+8,32}) == error);
    assert(call(imp_nn_olv_SetFlags__Q3_2nn3olv19UploadPostDataParamFUi,{out+4,1}) == error);
    for (unsigned i = 4; i < 40; ++i) assert(ld8(out+i) == 0xa5);
}

static void resolver() {
    const auto fn = imp_nsysnet_set_resolver_allocator;
    assert(call(fn,{0,0}) == 0);
    assert(call(fn,{callback,0}) == ~0u && call(fn,{callback,callback+1}) == ~0u);
    assert(call(fn,{callback,callback+8}) == ~0u);
    assert(call(fn,{callback,callback+4}) == 0);
    assert(!call(imp_nsysnet_gethostbyname,{out}) && call(imp_nsysnet_socketlasterr) == 38);
    assert(!completions && ld32(out) == sentinel);
}

int main(int argc,char** argv) {
    assert(argc == 2);
    auto* data = mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE) == data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0) == data);
#endif
    std::memset(data,0xa5,bytes);
    const std::string_view mode = argv[1];
    if (mode == "identity") identity();
    else if (mode == "friends") friends_offline();
    else if (mode == "mic") microphone();
    else if (mode == "external") external_data();
    else if (mode == "resolver") resolver();
    else return 1;
}
