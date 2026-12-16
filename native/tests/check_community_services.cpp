// SPDX-License-Identifier: MPL-2.0
// Use the runtime's real PowerPC registers, argument helpers and big-endian
// stores. Only a small synthetic window at the start of MEM2 is backed here.
#include <cassert>
#include <cstring>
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

static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args={}) {
    Cpu cpu{};
    std::copy(args.begin(),args.end(),cpu.r+3);
    fn(&cpu);
    return cpu.r[3];
}

int main() {
    constexpr uint32_t base=mem::kMem2Start, bytes=65536, sentinel=0xa5a5a5a5;
    auto* data=mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)==data);
#endif
    std::memset(data,0xa5,bytes);
    constexpr uint32_t out=base+4, titles=base+32, work=base+0x8000;
    constexpr uint32_t error=0xa0000000, invalid=0xffffffff;

    // The local account corresponds to the same persistent save as slot 1.
    assert(call(imp_nn_act_GetPersistentId__Q2_2nn3actFv)==0x80000001);
    assert(call(imp_nn_act_GetPersistentIdEx__Q2_2nn3actFUc,{1})==0x80000001);
    assert(call(imp_nn_act_GetPersistentIdEx__Q2_2nn3actFUc,{0xfe})==0x80000001);
    assert(call(imp_nn_act_GetPersistentIdEx__Q2_2nn3actFUc,{2})==0);

    // A caller may poll even when the initial asynchronous request failed.
    assert(call(imp_nn_ac_ConnectAsync__Q2_2nn2acFv)==error);
    assert(call(imp_nn_ac_GetConnectStatus__Q2_2nn2acFPQ3_2nn2ac6Status,{out})==0);
    assert(ld32(out)==invalid);
    assert(call(imp_nn_ac_GetConnectResult__Q2_2nn2acFPQ2_2nn6Result,{out})==0);
    assert(ld32(out)==error);
    for(auto bad : {0u,0x10000u,out+1,invalid})
        assert(call(imp_nn_ac_GetConnectResult__Q2_2nn2acFPQ2_2nn6Result,{bad})==error);

    // Empty catalog, separate from a bad request or a title that cannot mount.
    const auto size=call(imp_nn_aoc_AOC_CalculateWorkBufferSize,{1});
    assert(size==0xe1);
    assert(call(imp_nn_aoc_AOC_CalculateWorkBufferSize,{0})==0x80);
    assert(call(imp_nn_aoc_AOC_CalculateWorkBufferSize,{invalid})==0x6180);
    auto list=imp_nn_aoc_AOC_ListTitle;
    assert(call(list,{out,titles,1,work,size})==uint32_t(-2));
    assert(call(imp_nn_aoc_AOC_Initialize)==0);
    assert(call(imp_nn_aoc_AOC_Initialize)==uint32_t(-3));
    assert(call(list,{out,titles,1,work,size-1})==invalid);
    assert(call(list,{out,0,1,work,size})==invalid);
    assert(call(list,{out,titles,1,0,size})==invalid);
    assert(call(list,{0,titles,1,work,size})==invalid);
    st32(out,17);
    assert(call(list,{out,titles,1,work,size})==0);
    assert(ld32(out)==0 && ld32(out-4)==sentinel && ld32(out+4)==sentinel);
    assert(call(imp_nn_aoc_AOC_OpenTitle,{out+4,titles,work,0x80})==uint32_t(-16));
    assert(ld32(out+4)==sentinel && ld32(titles)==sentinel && ld32(work)==sentinel);
    assert(call(imp_nn_aoc_AOC_Finalize)==0);
    assert(call(imp_nn_aoc_AOC_Finalize)==uint32_t(-2));

    // Offline uploads leave memory untouched, including the caller's object.
    assert(call(imp_nn_olv___ct__Q3_2nn3olv19UploadPostDataParamFv,{titles})==titles);
    assert(call(imp_nn_olv___ct__Q3_2nn3olv28UploadDirectMessageDataParamFv,{titles})==titles);
    assert(call(imp_nn_olv_SetFeeling__Q3_2nn3olv15UploadParamBaseFQ3_2nn3olv7Feeling,{titles,1})==error);
    assert(call(imp_nn_olv_UploadDirectMessageData__Q2_2nn3olvFPCQ3_2nn3olv28UploadDirectMessageDataParam,{titles})==error);
    assert(call(imp_nn_olv_UploadPostData__Q2_2nn3olvFPCQ3_2nn3olv19UploadPostDataParam,{titles})==error);
    for(uint32_t i=titles;i<base+bytes;i++) assert(ld8(i)==0xa5);

    auto aton=imp_nsysnet_inet_aton;
    auto str=reinterpret_cast<char*>(mem::ptr(titles));
    std::strcpy(str,"192.0.2.43");
    assert(call(aton,{titles,out})==1);
    assert(ld32(out)==0xc000022b && ld8(out)==192 && ld8(out+3)==43);
    for(auto s : {"","1.2.3","1.2.3.4.","256.0.1.1","1.2.0000.4","1.2.-1.4"}){
        std::strcpy(str,s);
        assert(call(aton,{titles,out})==0 && ld32(out)==0xc000022b);
    }
    assert(call(aton,{invalid,out})==0);
    std::strcpy(str,"255.255.255.255");
    assert(call(aton,{titles,0x10000})==0);
    assert(call(imp_nsysnet_inet_pton,{2,titles,out})==1 && ld32(out)==invalid);
    st32(out,sentinel);
    for(auto fn : {imp_nsysnet_listen,imp_nsysnet_accept,imp_nsysnet_getsockopt}){
        assert(call(fn,{2,out,out,out,out})==invalid);
        assert(call(imp_nsysnet_socketlasterr)==38 && ld32(out)==sentinel);
    }
}
