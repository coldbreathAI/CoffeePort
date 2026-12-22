// SPDX-License-Identifier: MPL-2.0
// No devices or network. Guest callbacks and local daemon gates only.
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
constexpr uint32_t base=mem::kMem2Start, bytes=0x10000, stack=base+0x8000;
constexpr uint32_t out=base+64, scratch=base+128, callback=0x02001000;
constexpr uint32_t marker=0xa5a5a5a5, error=0xa0000000;
static unsigned delivered{};
static uint32_t call(PpcFunc fn,std::initializer_list<uint32_t> args={}) {
    Cpu c{};
    c.r[1]=stack;
    std::copy(args.begin(),args.end(),c.r+3);
    fn(&c);
    assert(c.r[1]==stack);
    return c.r[3];
}

PpcFunc dispatch::lookup(uint32_t p) {
    return p==callback ? +[](Cpu*) {std::abort();} : nullptr;
}
uint32_t guest_call(Cpu*,uint32_t fn,std::initializer_list<uint32_t> args) {
    assert(fn==callback && args.size()==1 && *args.begin()==scratch);
    assert(ld8(scratch+1)==4 && ld16(scratch+12)=='a');
    ++delivered;
    assert(!call(imp_nsyskbd_KBDTeardown));
    assert(!call(imp_nsyskbd_KBDSetup));
    coffee_keyboard::sample({1u<<5,0,0,0},0,true);
    return 0;
}
uint32_t mem::runtime_alloc(uint32_t n,uint32_t align) {
    assert(n==16 && align==4);
    return scratch;
}
void mem::write_cstr(uint32_t,const std::string&,uint32_t) { std::abort(); }
void threads::block_begin() { std::abort(); }
void threads::block_end() { std::abort(); }

static void keyboard() {
    const auto key=imp_nsyskbd_KBDGetKey;
    const auto status=imp_nsyskbd_KBDGetChannelStatus;
    for (auto read:{key,status}) {
        delivered=0;
        std::memset(mem::ptr(out),0xa5,20);
        assert(call(read,{4,0})==2);
        assert(!call(imp_nsyskbd_KBDSetup,{0,0,callback}));
        coffee_keyboard::sample({1u<<4,0,0,0},0,true);
        assert(call(read,{4,out})==error && call(read,{0,0})==error);
        assert(call(key,{0,mem::kMem2End-15})==error && call(status,{0,out+1})==error);
        assert(!delivered && coffee_keyboard::callbacks.count==2 && coffee_keyboard::events.count==1);
        assert(call(read,{0,out})==error && delivered==1);
        for (unsigned i=0;i<16;++i) assert(!ld8(scratch+i) && ld8(out+i)==0xa5);
        assert(coffee_keyboard::callbacks.count==2 && coffee_keyboard::events.count==1);
        assert(!call(status,{0,out}) && !ld32(out));
        assert(!call(key,{0,out}) && ld8(out+1)==5 && ld16(out+12)=='b');
        assert(!call(key,{0,out}) && !ld8(out+1) && ld32(out+16)==marker);
        assert(!call(imp_nsyskbd_KBDTeardown));
    }
}

static void daemon() {
    const auto gate=imp_nn_ndm_NDMDisableResumeDaemons;
    const auto release=imp_nn_ndm_NDMEnableResumeDaemons;
    const auto pause=imp_nn_ndm_SuspendDaemonsAndDisconnect__Q2_2nn3ndmFv;
    const auto resume=imp_nn_ndm_ResumeDaemonsAndConnect__Q2_2nn3ndmFv;
    const auto status=imp_nn_ndm_GetDaemonStatus__Q2_2nn3ndmFPQ4_2nn3ndm7IDaemon6StatusQ4_2nn3ndm4Cafe10DaemonName;
    const auto count=imp_nn_ndm_GetSchedulerDisableCount__Q2_2nn3ndmFPi;
    const auto closed=imp_nn_ac_ACGetCloseStatus;
    assert(!call(imp_nn_ac_ACInitialize) && !call(imp_nn_ndm_NDMInitialize));
    assert(!call(gate) && !call(gate) && !call(pause) && !call(resume));
    assert(!call(count,{out}) && !ld32(out) && !call(closed));
    assert(!call(release) && !call(closed));
    assert(!call(status,{out,1}) && ld32(out)==3);
    assert(call(release)==cafe_net_session::ac_error && call(closed));
    assert(!call(status,{out,1}) && ld32(out)==1 && !call(release));
    // A second pause can outlive a gate. Only its final release may reconnect.
    assert(!call(gate) && !call(pause) && !call(resume) && !call(pause));
    assert(!call(release) && !call(closed));
    assert(call(resume)==cafe_net_session::ac_error && call(closed));
    // Pending requests cannot cross a finalization boundary.
    assert(!call(gate) && !call(pause) && !call(resume));
    assert(!call(imp_nn_ndm_NDMFinalize) && !call(imp_nn_ndm_NDMInitialize));
    assert(!call(gate) && !call(release) && !call(closed));
    assert(!call(imp_nn_ndm_NDMFinalize) && !call(imp_nn_ac_ACFinalize));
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
    if (mode=="keyboard") keyboard();
    else if (mode=="daemon") daemon();
    else return 1;
}
