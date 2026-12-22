// SPDX-License-Identifier: MPL-2.0
// Guest-only PDM records. The test clock never samples the host.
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

static uint64_t ticks{};
static unsigned samples{};
extern "C" void imp_coreinit_OSGetTime(Cpu* c) {
    ++samples;
    ret64(c,ticks);
}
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

constexpr uint32_t base=mem::kMem2Start, bytes=0x10000, count=base+64, out=base+129;
constexpr uint32_t marker=0xa5a5a5a5, error=0xa0000000, direct_error=0xffffff;
constexpr uint64_t minute=60*timebase::kTicksPerSec, day=1440*minute;
constexpr auto diary=imp_nn_pdm_GetPlayDiary__Q2_2nn3pdmFPiPQ3_2nn3pdm9PlayDiaryiT3;
constexpr auto stats=imp_nn_pdm_GetPlayStats__Q2_2nn3pdmFPiPQ3_2nn3pdm9PlayStatsiT3;
constexpr auto logs=imp_nn_pdm_GetPlayLog__Q2_2nn3pdmFPiPQ3_2nn3pdm7PlayLogiT3;
constexpr auto events=imp_nn_pdm_GetPlayEvent__Q2_2nn3pdmFPiPQ3_2nn3pdm9PlayEventiT3;
constexpr auto direct_diary=imp_nn_pdm_GetPlayDiary__Q2_2nn3pdmFPQ3_2nn3pdm9PlayDiaryiT2;
constexpr auto direct_stats=imp_nn_pdm_GetPlayStats__Q2_2nn3pdmFPQ3_2nn3pdm9PlayStatsiT2;
constexpr auto direct_log=imp_nn_pdm_GetPlayLog__Q2_2nn3pdmFPQ3_2nn3pdm7PlayLogiT2;
constexpr auto by_title=imp_nn_pdm_GetPlayStatsOfTitleId__Q2_2nn3pdmFPQ3_2nn3pdm9PlayStatsiUL;
constexpr auto length=imp_nn_pdm_GetPlayStatsLength__Q2_2nn3pdmFPii;

static uint32_t call(PpcFunc fn,std::initializer_list<uint32_t> args={}) {
    Cpu c{};
    std::copy(args.begin(),args.end(),c.r+3);
    const auto saved=c.r[4];
    fn(&c);
    assert(c.r[4]==saved);
    return c.r[3];
}

static void session() {
    ticks=300*day+23*minute;
    const auto id=title_catalog::id();
    const auto hi=uint32_t(id>>32), lo=uint32_t(id);
    assert(call(length,{count,1})==error && ld32(count)==marker);
    assert(call(direct_diary,{out,1,1})==direct_error);
    assert(!call(imp_nn_pdm_PDMInitialize));
    assert(!call(imp_nn_pdm_Initialize__Q2_2nn3pdmFv));
    assert(!call(imp_nn_pdm_GetPlayDiaryMaxLength__Q2_2nn3pdmFPi,{count}) && ld32(count)==1);
    assert(!call(imp_nn_pdm_GetPlayStatsMaxLength__Q2_2nn3pdmFPi,{count}) && ld32(count)==1);
    assert(!call(imp_nn_pdm_GetPlayDiaryStart__Q2_2nn3pdmFPii,{count,1}) && !ld32(count));
    assert(!call(imp_nn_pdm_GetPlayLogStart__Q2_2nn3pdmFPii,{count,1}) && !ld32(count));
    assert(!call(imp_nn_pdm_GetPlayEventMaxLength__Q2_2nn3pdmFPi,{count}) && !ld32(count));
    assert(!call(imp_nn_pdm_GetPlayLogMaxLength__Q2_2nn3pdmFPi,{count}) && !ld32(count));
    assert(!call(imp_nn_pdm_GetPlayLogLength__Q2_2nn3pdmFPii,{count,0}) && !ld32(count));
    assert(!call(logs,{count,out,1,1}) && !ld32(count));
    assert(!call(events,{count,out,1,1}) && !ld32(count));
    assert(!call(direct_log,{out,1,1}) && !samples && ld32(out)==marker);
    assert(!call(length,{count,1}) && ld32(count)==1 && samples==1);
    assert(!call(imp_nn_pdm_GetPlayDiaryLength__Q2_2nn3pdmFPii,{count,1}) && ld32(count)==1);
    ticks+=minute-1;
    assert(call(direct_diary,{out,1,4})==1 && ld64(out)==id && !ld32(out+8));
    assert(ld16(out+12)==300 && !ld16(out+14) && ld32(out+16)==marker);
    ++ticks;
    assert(!call(diary,{count,out,1,4}) && ld32(count)==1 && ld32(out+8)==1);
    assert(ld8(out-1)==0xa5 && ld32(out+16)==marker && ld32(count+4)==marker);
    call(imp_nn_pdm_PDMCloseAllFiles);
    call(imp_nn_pdm_PDMFinalize);
    ticks+=2*minute;
    assert(!call(stats,{count,out,1,2}) && ld32(count)==1 && ld64(out)==id);
    assert(ld32(out+8)==3 && ld16(out+12)==1 && ld16(out+14)==300);
    assert(ld16(out+16)==300 && !ld16(out+18) && ld32(out+20)==marker);
    assert(!call(by_title,{out+32,1,hi,lo}));
    assert(call(direct_stats,{out+64,1,1})==1);
    for (auto p : {out+32,out+64}) {
        assert(!std::memcmp(mem::ptr(out),mem::ptr(p),20) && ld32(p+20)==marker);
    }
    call(imp_nn_pdm_Finalize__Q2_2nn3pdmFv);
    assert(call(direct_stats,{out,1,1})==direct_error && ld32(out+8)==3);
    call(imp_nn_pdm_PDMFinalize);
    ticks+=day;
    assert(!call(imp_nn_pdm_PDMInitialize));
    assert(call(direct_stats,{out,1,1})==1 && !ld32(out+8) && ld16(out+14)==301);
}

static void bounds() {
    assert(!call(imp_nn_pdm_PDMInitialize));
    const auto id=title_catalog::id();
    const auto hi=uint32_t(id>>32), lo=uint32_t(id);
    assert(call(by_title,{out,1,hi+1,lo})==error);
    assert(call(by_title,{out,1,hi,lo+1})==error);
    assert(call(by_title,{out,2,hi,lo})==error);
    assert(call(by_title,{mem::kMem2End-19,1,hi,lo})==error);
    for (auto slot : {0u,13u,UINT32_MAX}) {
        assert(call(length,{count,slot})==error);
        assert(call(diary,{count,out,slot,1})==error);
        assert(call(direct_stats,{out,slot,1})==direct_error);
    }
    for (auto p : {0u,0x10000u,mem::kMem2End-15,UINT32_MAX-7}) {
        assert(call(stats,{count,p,1,1})==error);
        assert(call(direct_diary,{p,1,1})==direct_error);
    }
    for (auto p : {0u,count+1,mem::kMem2End-2,UINT32_MAX-3}) {
        assert(call(diary,{p,out,1,1})==error && call(length,{p,1})==error);
    }
    assert(call(stats,{count,0,1,0})==error);
    assert(call(stats,{count,count-19,1,1})==error);
    assert(call(diary,{count,count+3,1,1})==error);
    assert(call(events,{count,count,1,1})==error);
    assert(call(logs,{count,mem::kMem2End-23,1,1})==error);
    assert(call(direct_log,{out,1,UINT32_MAX})==direct_error);
    assert(call(direct_diary,{out,1,0x10000001})==direct_error);
    assert(call(stats,{count,out,1,UINT32_MAX})==error);
    assert(call(stats,{count,mem::kMem2End-20,1,2})==error);
    for (uint32_t i=0;i<256;++i) assert(ld8(base+i)==0xa5);
    for (auto slot : {2u,12u}) {
        assert(!call(length,{count,slot}) && !ld32(count));
        assert(!call(direct_stats,{out,slot,1}));
        assert(!call(diary,{count,out,slot,1}) && !ld32(count));
    }
    assert(!call(diary,{count,out,1,0}) && !ld32(count));
    assert(!call(direct_stats,{out,1,0}));
    assert(!samples && ld32(out)==marker);
}

static void clock_changes() {
    assert(!call(imp_nn_pdm_PDMInitialize));
    ticks=100*day-2*minute;
    assert(call(direct_stats,{out,1,1})==1 && ld16(out+14)==99);
    ticks+=5*minute;
    assert(call(direct_diary,{out,1,1})==1 && ld32(out+8)==3 && ld16(out+12)==100);
    assert(call(direct_stats,{out,1,1})==1 && ld32(out+8)==5);
    assert(ld16(out+14)==99 && ld16(out+16)==100);
    ticks+=minute;
    call(imp_nn_pdm_PDMNotifySetTimeBeginEvent);
    ticks+=30*day;
    assert(call(length,{count,1})==error && ld32(count)==marker);
    assert(call(direct_stats,{out,1,1})==direct_error && ld32(out+8)==5);
    call(imp_nn_pdm_NotifySetTimeEndEvent__Q2_2nn3pdmFv);
    ticks+=2*minute;
    assert(call(direct_stats,{out,1,1})==1 && ld32(out+8)==8 && ld16(out+16)==130);
    assert(call(direct_diary,{out,1,1})==1 && ld32(out+8)==2);
    ticks-=minute;
    assert(call(direct_stats,{out,1,1})==1 && ld32(out+8)==8);
    ticks=65536*day;
    assert(call(direct_stats,{out,1,1})==direct_error && ld32(out+8)==8);
    ticks=UINT64_MAX;
    assert(call(diary,{count,out,1,1})==error && ld32(count)==marker);
    ticks=0;
    assert(call(direct_stats,{out,1,1})==1 && !ld32(out+8));
    for (unsigned i=0;i<48;++i) {
        ticks=65536*day-1;
        assert(call(direct_stats,{out,1,1})==1 && ld16(out+16)==65535);
        call(imp_nn_pdm_NotifySetTimeBeginEvent__Q2_2nn3pdmFv);
        ticks=0;
        call(imp_nn_pdm_PDMNotifySetTimeEndEvent);
    }
    assert(ld32(out+8)==UINT32_MAX);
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
    if (mode=="session") session();
    else if (mode=="bounds") bounds();
    else if (mode=="clock") clock_changes();
    else return 1;
}
