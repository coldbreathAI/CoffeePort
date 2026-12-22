// SPDX-License-Identifier: MPL-2.0
// Guest-only UserConfig ABI checks. The host provides no settings or storage.
#include "runtime.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#undef HLE
#define HLE(lib, name) extern "C" void imp_##lib##_##name(Cpu* c)
constexpr uint32_t base = mem::kMem2Start, bytes = 0x10000;
constexpr uint32_t items = base + 0x800, output = base + 0x3000, params = base + 0x100;
constexpr uint32_t callback = 0x02001000;
constexpr int32_t invalid = -0x200005, bad_type = -0x200006, missing = -0x200009;
constexpr int32_t too_long = -0x20000b, different_roots = -0x20000c, no_buffers = -0x200022;
struct LocalSettings { uint32_t language, country; };
static LocalSettings local_settings() { return {5, 105}; }
uint32_t console_language() { return local_settings().language; }
PpcFunc dispatch::lookup(uint32_t fn) {
    return fn == callback ? +[](Cpu*) {} : nullptr;
}
#include "hle/coreinit_userconfig.inc"

static int32_t call(PpcFunc fn, std::initializer_list<uint32_t> args = {}) {
    Cpu cpu{};
    cpu.r[1] = base + bytes;
    std::copy(args.begin(), args.end(), cpu.r + 3);
    fn(&cpu);
    return int32_t(cpu.r[3]);
}
static void item(uint32_t i, const char* name, uint32_t type, uint32_t n, uint32_t data) {
    const auto p = items + i * 0x54;
    assert(std::strlen(name) < 64);
    std::memset(mem::ptr(p), 0, 0x54);
    std::memcpy(mem::ptr(p), name, std::strlen(name) + 1);
    st32(p+0x40, 0x777);
    st32(p+0x44, type);
    st32(p+0x48, 0xbeef);
    st32(p+0x4c, n);
    st32(p+0x50, data);
}

static std::vector<uint32_t> completion;
uint32_t guest_call(Cpu*, uint32_t fn, std::initializer_list<uint32_t> args) {
    assert(fn == callback && args.size() == 5 && completion.empty());
    completion.assign(args);
    assert(completion[0] == ld32(items + 0x48));
    assert(completion[1] == ld32(params+8));
    assert(completion[2] == 1 && ld32(params+16) == 1);
    assert(completion[3] == items && ld32(params+20) == items);
    assert(completion[4] == 0x2345 && !ld32(params+24));
    // Callback re-entry must not deadlock or change the submitted operation.
    const auto other = uint32_t(call(imp_coreinit_UCOpen));
    assert(!call(imp_coreinit_UCClose, {other}));
    return 17;
}
static void defaults(uint32_t h) {
    item(0, "sys:cafe.language", 3, 4, output);
    item(1, "cafe.cntry_reg", 3, 4, output+4);
    item(2, "cafe.initial_launch", 1, 1, output+8);
    st32(output+8, 0xffffffff);
    assert(!call(imp_coreinit_UCReadSysConfig, {h,3,items}));
    assert(ld32(output) == 5 && ld32(output+4) == 105 && ld32(output+8) == 0x02ffffff);
    item(1, "parent.enable", 3, 4, output+4);
    st32(output, 0xfeed);
    assert(call(imp_coreinit_UCReadSysConfig, {h,2,items}) == different_roots);
    assert(ld32(output)==0xfeed);
    item(1, "cafe.unknown", 1, 1, output+4);
    assert(call(imp_coreinit_UCReadSysConfig, {h,2,items}) == missing);
    assert(ld32(output)==5 && !ld32(items+0x48) && int32_t(ld32(items+0x54+0x48)) == missing);
}
static void system_flags(uint32_t h) {
    // A one-byte read must leave adjacent settings intact, including in
    // clients which use a padded destination slot.
    st32(output,0xffffffff);
    item(0,"sys:parent.enable",1,1,output);
    assert(!call(imp_coreinit_UCReadSysConfig,{h,1,items}) && ld32(output)==0x00ffffff);
    st8(output,1);
    assert(!call(imp_coreinit_UCWriteSysConfig,{h,1,items}));
    item(0,"parent.enable",3,4,output);
    assert(!call(imp_coreinit_UCReadSysConfig,{h,1,items}) && ld32(output)==1);
    st32(output,2);
    assert(call(imp_coreinit_UCWriteSysConfig,{h,1,items})==invalid);
    assert(!call(imp_coreinit_UCReadSysConfig,{h,1,items}) && ld32(output)==1);
    st32(output,0);
    assert(!call(imp_coreinit_UCWriteSysConfig,{h,1,items}));
    item(0,"parent.enable",3,1,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==invalid);
    item(0,"parent.enable",6,4,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==bad_type);
    item(0,"p_acct1.net_communication_on_game",1,4,output);
    item(1,"p_acct1.network_launcher",1,1,output+1);
    st32(output,0xffffffff);
    assert(!call(imp_coreinit_UCReadSysConfig,{h,2,items}) && ld32(output)==0xffff);
    item(0,"p_acct2.net_communication_on_game",1,1,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==missing);
    item(0,"cafe.version",2,2,output);
    assert(!call(imp_coreinit_UCReadSysConfig,{h,1,items}) && !ld16(output));
}
static void roundtrip(uint32_t h, uint32_t second) {
    const uint8_t sample[] = {0x81, 0xab,0xcd, 0,1,2,3, 0xff,0xff,0xff,0x80,
                              0x3f,0x80,0,0, 'a', 'b', 0, 7,0,9};
    const uint32_t offsets[] = {0,1,3,7,11,15,18,21};
    for (uint32_t i=0; i<7; ++i) {
        const auto key = "ram:sample.v" + std::to_string(i);
        item(i,key.c_str(),i+1,offsets[i+1]-offsets[i],output+offsets[i]);
    }
    std::memcpy(mem::ptr(output), sample, sizeof sample);
    assert(!call(imp_coreinit_UCWriteSysConfig,{h,7,items}));
    std::memset(mem::ptr(output), 0x55, sizeof sample+1);
    assert(!call(imp_coreinit_UCReadSysConfig,{second,7,items}));
    assert(!std::memcmp(mem::ptr(output),sample,sizeof sample));
    assert(ld8(output+sizeof sample)==0x55);
    item(0,"slc:sample.v0",1,1,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==missing);
    item(0,"ram:sample.v0",2,2,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==bad_type);
    item(0,"ram:sample.v5",6,2,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==too_long);
    assert(call(imp_coreinit_UCWriteSysConfig,{h,1,items})==too_long);
    item(0,"ram:sample.v5",6,0,0);
    assert(!call(imp_coreinit_UCDeleteSysConfig,{h,1,items}));
    assert(call(imp_coreinit_UCDeleteSysConfig,{second,1,items})==missing);
}
static void bounds(uint32_t h) {
    for (const auto p : {0u, 0xfffffff0u, mem::kMem2End - 1u}) {
        assert(call(imp_coreinit_UCReadSysConfig,{h,1,p})==invalid);
        item(0,"cafe.language",3,4,output);
        item(1,"cafe.cntry_reg",3,4,p);
        st32(output,0x13572468);
        assert(call(imp_coreinit_UCReadSysConfig,{h,2,items})==invalid);
        assert(ld32(output)==0x13572468 && ld32(items+0x48)==0xbeef);
        assert(call(imp_coreinit_UCWriteSysConfig,{h,2,items})==invalid);
        assert(!call(imp_coreinit_UCReadSysConfig,{h,1,items}) && ld32(output)==5);
    }
    item(0,"cafe.language",3,4,items+0x40);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==invalid);
    assert(call(imp_coreinit_UCReadSysConfig,{h,0xffffffff,items})==no_buffers);
    item(0,"cafe.language",3,0xffffffff,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==no_buffers);
    assert(call(imp_coreinit_UCDeleteSysConfig,{h,1,items})==no_buffers);
    item(0,"cafe.language",3,3,output);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==invalid);
    std::memset(mem::ptr(items),'x',64);
    assert(call(imp_coreinit_UCWriteSysConfig,{h,1,items})==too_long);
    item(0,"host:outside.data",3,4,output);
    assert(call(imp_coreinit_UCWriteSysConfig,{h,1,items})==-0x20000d);
    item(0,"sys:ram:app.preference",3,4,output);
    assert(call(imp_coreinit_UCWriteSysConfig,{h,1,items})==-0x20000d);
    item(0,"ram:app.blob",7,4096,output);
    std::memset(mem::ptr(output),0xab,4096);
    assert(!call(imp_coreinit_UCWriteSysConfig,{h,1,items}));
    std::memset(mem::ptr(output),0x55,4097);
    assert(!call(imp_coreinit_UCReadSysConfig,{h,1,items}));
    assert(ld8(output)==0xab && ld8(output+4095)==0xab && ld8(output+4096)==0x55);
    assert(!call(imp_coreinit_UCDeleteSysConfig,{h,1,items}));
}
static void asynchronous(uint32_t h) {
    item(0,"ram:app.preference",2,2,output);
    st16(output,0x1234);
    st32(params,callback+4);
    st32(params+4,0x2345);
    assert(call(imp_coreinit_UCWriteSysConfigAsync,{h,1,items,params})==invalid);
    assert(call(imp_coreinit_UCWriteSysConfigAsync,{h,1,items,items})==invalid);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==missing && completion.empty());
    st32(params,callback);
    Cpu shortStack{};
    shortStack.r[1]=base+16;
    shortStack.r[3]=h; shortStack.r[4]=1; shortStack.r[5]=items; shortStack.r[6]=params;
    imp_coreinit_UCWriteSysConfigAsync(&shortStack);
    assert(int32_t(shortStack.r[3])==invalid && completion.empty());
    auto run = [h](PpcFunc fn,uint32_t op,int32_t expected) {
        completion.clear();
        assert(!call(fn,{h,1,items,params}));
        assert(completion.size()==5 && completion[1]==op && int32_t(completion[0])==expected);
    };
    run(imp_coreinit_UCWriteSysConfigAsync,0x31,0);
    st16(output,0);
    run(imp_coreinit_UCReadSysConfigAsync,0x30,0);
    assert(ld16(output)==0x1234);
    run(imp_coreinit_UCDeleteSysConfigAsync,0x32,0);
    run(imp_coreinit_UCReadSysConfigAsync,0x30,missing);
}
int main() {
#ifdef _WIN32
    auto* mapped = VirtualAlloc(mem::ptr(base),bytes,MEM_RESERVE | MEM_COMMIT,PAGE_READWRITE);
#else
    auto* mapped = mmap(mem::ptr(base),bytes,PROT_READ | PROT_WRITE,MAP_PRIVATE | MAP_ANONYMOUS,-1,0);
#endif
    assert(mapped==mem::ptr(base));
    const auto h = uint32_t(call(imp_coreinit_UCOpen)), second = uint32_t(call(imp_coreinit_UCOpen));
    assert(h != second && h && second);
    defaults(h);
    system_flags(h);
    roundtrip(h,second);
    bounds(h);
    asynchronous(h);
    assert(!call(imp_coreinit_UCClose,{h}));
    assert(call(imp_coreinit_UCClose,{h})==invalid);
    assert(call(imp_coreinit_UCReadSysConfig,{h,1,items})==invalid);
    assert(!call(imp_coreinit_UCClose,{second}));
#ifdef _WIN32
    VirtualFree(mapped,0,MEM_RELEASE);
#else
    munmap(mapped,bytes);
#endif
}
