// SPDX-License-Identifier: MPL-2.0
// Guest memory and lifecycle checks for isolated UDS and DLP services.
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string_view>
#define NEXO_GENERIC 1
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/local_services.cpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

extern "C" void imp_coreinit_OSGetTime(Cpu*) { std::abort(); }
HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
extern "C" void imp_coreinit_OSTicksToCalendarTime(Cpu*) { std::abort(); }
extern "C" void imp_coreinit_OSTestThreadCancel(Cpu*) { std::abort(); }
extern "C" void imp_coreinit_OSInitEvent(Cpu*) { std::abort(); }
PpcFunc dispatch::lookup(uint32_t) { std::abort(); }
uint32_t guest_call(Cpu*,uint32_t,std::initializer_list<uint32_t>) { std::abort(); }
uint32_t mem::runtime_alloc(uint32_t,uint32_t) { std::abort(); }
void mem::write_cstr(uint32_t,const std::string&,uint32_t) { std::abort(); }
void threads::block_begin() { std::abort(); }
void threads::block_end() { std::abort(); }

constexpr uint32_t base=mem::kMem2Start, bytes=0x20000, stack=base+0x18000;
constexpr uint32_t name=stack+32, src=stack+64, out=src+256, size=out+256;
constexpr uint32_t marker=0xa5a5a5a5, error=0xa0000000;
constexpr auto init=imp_nn_uds_Initialize__Q3_2nn3uds4CafeFPvUi;
constexpr auto named=imp_nn_uds_Initialize__Q3_2nn3uds4CafeFPvUiPQ4_2nn3cfg3CTR8UserName;
constexpr auto host=imp_nn_uds_CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3bT1PCvT3;
constexpr auto readBeacon=imp_nn_uds_GetApplicationDataFromBeacon__Q3_2nn3uds4CafeFPvPUiUi;
constexpr auto info=imp_nn_uds_GetNodeInformation__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe15NodeInformationUs;
constexpr auto status=imp_nn_uds_GetConnectionStatus__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe16ConnectionStatus;
constexpr auto finish=imp_nn_uds_Finalize__Q3_2nn3uds4CafeFv;

static uint32_t call(PpcFunc fn,std::initializer_list<uint32_t> args={},uint32_t sp=stack) {
    Cpu c{};
    c.r[1]=sp;
    c.r[11]=UINT32_MAX; // the ninth argument cannot be read from a GPR
    std::copy(args.begin(),args.end(),c.r+3);
    fn(&c);
    assert(c.r[1]==sp);
    return c.r[3];
}

static void beacon() {
    // All addresses refer to this synthetic guest. No real network is used.
    const std::initializer_list<uint32_t> args={1,9,0,base,16,1,11,src};
    assert(call(host,args)==error);
    assert(!call(init,{base,0x14000}));
    st32(stack+8,200);
    for (auto sp:{0u,stack+2,mem::kMem2End-8,UINT32_MAX-3})
        assert(call(host,args,sp)==error);
    assert(call(host,{1,9,0,base,16,0,2,src})==error);
    assert(call(host,{1,9,0,base,16,0,1,mem::kMem2End-199})==error);
    for (auto n:{201u,UINT32_MAX}) {
        st32(stack+8,n);
        assert(call(host,args)==error);
    }
    assert(!call(status,{out}) && ld32(out)==3 && !ld16(out+10) && !ld8(out+44));
    st32(stack+8,200);
    for (unsigned i=0;i<200;++i) st8(src+i,uint8_t(i));
    assert(!call(host,args) && ld32(stack+8)==200);
    assert(call(host,args)==error);
    assert(!call(status,{out}) && ld32(out)==6 && ld16(out+8)==1 && ld8(out+45)==9);
    assert(!call(imp_nn_uds_GetChannel__Q3_2nn3uds4CafeFPUc,{out}) && ld8(out)==11);
    std::memset(mem::ptr(out),0xa5,204);
    st8(src,0xff);
    assert(call(readBeacon,{out,size,199})==error && ld32(size)==marker);
    assert(call(readBeacon,{out,out+196,200})==error && ld32(out)==marker);
    assert(!call(readBeacon,{out,size,200}) && ld32(size)==200 && ld32(out+200)==marker);
    for (unsigned i=0;i<200;++i) assert(ld8(out+i)==i);
    assert(!call(imp_nn_uds_DestroyNetwork__Q3_2nn3uds4CafeFv));
    st32(stack+8,0);
    assert(!call(host,{2,2,0,base,16,0,0,0}));
    assert(!call(readBeacon,{0,size,0}) && !ld32(size));
    call(finish);
}

static void node() {
    const auto p=out+1; // NodeInformation is packed
    for (auto bad:{name+1,mem::kMem2End-22,UINT32_MAX-1})
        assert(call(named,{base,0x14000,bad})==error);
    for (unsigned i=0;i<12;++i) st16(name+2*i,0x3041+i);
    assert(!call(named,{base,0x14000,name}));
    std::memset(mem::ptr(name),0,24);
    assert(call(info,{p,1})==error && ld32(p)==marker);
    assert(!call(imp_nn_uds_CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3T1,{1,2,0,base,16,1}));
    assert(call(info,{p,2})==error && ld32(p)==marker);
    assert(call(info,{mem::kMem2End-39,1})==error);
    assert(!call(info,{p,1}) && ld8(p-1)==0xa5 && ld32(p+40)==marker);
    for (unsigned i=0;i<12;++i) assert(!ld8(p+i) && ld16(p+12+2*i)==0x3041+i);
    assert(ld16(p+36)==1 && !ld16(p+38));
    call(finish);
    assert(!call(init,{base,0x14000,UINT32_MAX})); // r5 is unused for this overload
    assert(!call(imp_nn_uds_CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3T1PCvT3,
                 {1,2,0,base,16,6,0,0}));
    assert(!call(info,{p,1}) && ld16(p+12)=='P' && ld16(p+22)=='r' && !ld16(p+24));
    assert(!ld16(p+34));
    call(finish);
}

static void clients() {
    const auto open=imp_nn_dlp_OpenSessions__Q4_2nn3dlp4Cafe6ServerSFbUc;
    const auto list=imp_nn_dlp_GetConnectingClients__Q4_2nn3dlp4Cafe6ServerSFPUsT1Us;
    const auto start=imp_nn_dlp_Initialize__Q4_2nn3dlp4Cafe6ServerSFPbUcUiT2PQ4_2nn3cfg3CTR8UserName;
    const auto state=imp_nn_dlp_GetState__Q4_2nn3dlp4Cafe6ServerSFPQ4_2nn3dlp4Cafe11ServerState;
    assert(call(start,{name,4,0,0,name})==error && ld32(name)==marker);
    assert(call(start,{src,4,0,0,mem::kMem2End-22})==error && ld32(src)==marker);
    assert(!call(state,{src+4}) && !ld32(src+4));
    assert(!call(start,{src,4,0,0,name}) && !ld8(src) && ld8(src+1)==0xa5);
    assert(call(list,{size,out,4})==error && ld32(size)==marker);
    assert(!call(open,{1,6}) && !call(state,{src+4}) && ld32(src+4)==2);
    assert(call(list,{out+6,out,4})==error && ld32(out+4)==marker);
    assert(call(list,{size,mem::kMem2End-6,4})==error && ld32(size)==marker);
    assert(!call(list,{size,out,4}) && !ld16(size) && ld16(size+2)==0xa5a5);
    assert(ld32(out)==marker && ld32(out+4)==marker);
    assert(!call(imp_nn_dlp_CloseSessions__Q4_2nn3dlp4Cafe6ServerSFv));
    assert(!call(imp_nn_dlp_Finalize__Q4_2nn3dlp4Cafe6ServerSFv));
    assert(!call(state,{src+4}) && !ld32(src+4));
}

int main(int argc,char** argv) {
    assert(argc==2);
    auto* data=mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)==data);
#endif
    std::memset(data,0xa5,bytes);
    const std::string_view mode=argv[1];
    if (mode=="beacon") beacon();
    else if (mode=="node") node();
    else if (mode=="clients") clients();
    else return 1;
}
