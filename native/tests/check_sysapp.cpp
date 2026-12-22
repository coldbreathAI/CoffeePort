// Host test for the shared guest copy buffer, SysApp argument format and
// foreground application lifecycle. No external titles or files are loaded.
#include "runtime.h"
#include "hle/coreinit_generic_range.inc"
#include <cassert>
#include <cstring>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#undef HLE
#define HLE(lib, name) extern "C" void imp_##lib##_##name(Cpu* c)
constexpr uint32_t base = mem::kMem2Start, size = 0x40000, callback = 0x02001000;
extern "C" const unsigned long long nexo_title_id = 0x0005000012345678ull;
extern "C" const unsigned nexo_region = 6;
static uint32_t bump = base + 0x10000;
uint32_t mem::runtime_alloc(uint32_t n, uint32_t align) {
    uint32_t p = (bump + align - 1) & ~(align - 1);
    bump = p + n;
    assert(bump < base + size);
    return p;
}
static bool scratch_used;
uint32_t mem_default_alloc(uint32_t n, int32_t) {
    assert(!scratch_used && n <= 0x100);
    scratch_used = true;
    return base + 0x8000;
}
void mem_default_free(uint32_t p) {
    assert(scratch_used && p == base + 0x8000);
    scratch_used = false;
}
int threads::current_core() { return 1; }
PpcFunc dispatch::lookup(uint32_t fn) {
    return fn == callback ? +[](Cpu*) {} : nullptr;
}
#include "hle/coreinit_transfer.inc"
#include "hle/proc_session.inc"
#include "hle/sysapp_local.inc"

static Cpu call(PpcFunc fn, std::initializer_list<uint32_t> args = {}) {
    Cpu cpu{};
    std::copy(args.begin(), args.end(), cpu.r + 3);
    fn(&cpu);
    return cpu;
}
static int32_t status(PpcFunc fn, std::initializer_list<uint32_t> args = {}) {
    return int32_t(call(fn, args).r[3]);
}
static uint64_t value(Cpu cpu) { return arg64(&cpu, 3); }
static unsigned callbacks = 0, exited = 0;
uint32_t guest_call(Cpu*, uint32_t fn, std::initializer_list<uint32_t> args) {
    assert(fn == callback);
    if (!args.size()) { ++exited; return 0; }
    assert(args.size() == 2 && args.begin()[1] == 123);
    auto p = args.begin()[0];
    assert(std::strcmp((char*)mem::ptr(ld32(p)), "sys:anchor") == 0);
    assert(ld32(p + 4) == 4 && ld32(ld32(p + 8)) == 0x413c3e00);
    assert(status(imp_sysapp__SYSDeserializeStandardArg, {p, base + 0x900}) == 1);
    assert(ld32(base + 0x900) == ld32(p + 8));
    ++callbacks;
    return 0;
}

int main() {
#ifdef _WIN32
    auto* mapped = VirtualAlloc(mem::ptr(base), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    auto* mapped = mmap(mem::ptr(base), size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    assert(mapped == mem::ptr(base));
    assert(value(call(imp_sysapp_SYSGetCallerTitleId)) == nexo_title_id);
    assert(status(imp_sysapp_SYSCheckTitleExists, {0x50000, 0x12345678}) == 1);
    assert(!status(imp_sysapp_SYSCheckTitleExists, {0x50000, 0x12345670}));
    assert(status(imp_sysapp_SYSGetCallerUPID) == 15 && status(imp_coreinit_OSGetUPID) == 15);
    assert(status(imp_sysapp_SYSGetCallerPFID) == 15 && status(imp_coreinit_OSGetPFID) == 15);
    assert(status(imp_sysapp_SYSGetPFIDFromTitleID, {0x50010, 0x10040200}) == 2);
    assert(status(imp_sysapp_SYSGetUPIDFromTitleID, {0x50030, 0x10012100}) == 8);
    assert(status(imp_sysapp_SYSGetUPIDFromTitleID, {0, 0}) == -1);
    assert(value(call(imp_sysapp__SYSGetSystemApplicationTitleId, {0})) == 0x0005001010040200ull);
    assert(value(call(imp_sysapp__SYSGetSystemApplicationTitleIdByProdArea, {9, 1})) == 0x0005001b10059000ull);
    assert(!value(call(imp_sysapp__SYSGetSystemApplicationTitleIdByProdArea, {12, 4})));

    constexpr uint32_t tag = base, data = base+128, buffer = base+256, actual = base+512;
    constexpr uint32_t out = base+640, caller = base+768;
    std::strcpy(reinterpret_cast<char*>(mem::ptr(tag)), "sys:anchor");
    st32(data, 0x413c3e00);
    st32(actual, 0xbeef);
    assert(status(imp_sysapp_SYSSerializeSysArgsToBuffer, {buffer,actual,4,tag,data,4}) == -40000);
    assert(ld32(actual) == 0xbeef && !ld32(buffer));
    assert(!status(imp_sysapp_SYSSerializeSysArgsToBuffer, {buffer,actual,128,tag,data,4}));
    assert(ld32(actual) == 23 && ld32(buffer) == ld32(data));
    assert(!std::memcmp(mem::ptr(buffer+4), "<sys:anchor size=4>", 19));
    assert(!status(imp_sysapp_SYSDeserializeSysArgsFromBlock, {buffer,ld32(actual),callback,123}));
    assert(callbacks == 1 && !scratch_used);
    assert(status(imp_sysapp_SYSDeserializeSysArgsFromBlock, {buffer,ld32(actual)-1,callback,123}));
    assert(status(imp_sysapp_SYSDeserializeSysArgsFromBlock, {buffer+1,ld32(actual)-1,callback,123}));
    assert(status(imp_sysapp_SYSDeserializeSysArgsFromBlock, {0xfffffffe,4,callback,123}));
    assert(status(imp_sysapp_SYSSerializeSysArgs, {tag,0xfffffffe,4}) == -10000);
    assert(status(imp_sysapp_SYSSerializeSysArgs, {tag,data,0x200001}) == -30000);
    assert(callbacks == 1);
    assert(!status(imp_sysapp_SYSSerializeSysArgs, {tag,data,4}));
    assert(status(imp_coreinit___OSGetCopyDataSize) == 23);
    assert(!status(imp_sysapp_SYSDeserializeSysArgs, {callback,123}));
    assert(callbacks == 2 && !scratch_used);
    assert(!status(imp_sysapp_SYSPackArgs));
    assert(!status(imp_sysapp_SYSGetStandardArgs, {out}));
    assert(ld32(out+4) == 4 && ld32(ld32(out)) == ld32(data) && !ld32(out+8));
    auto old_data = ld32(out);
    assert(status(imp_sysapp_SYSSerializeSysArgs, {tag,base,0x10000}) == -40000);
    assert(ld32(old_data) == ld32(data));
    call(imp_sysapp_SYSClearSysArgs);
    assert(!status(imp_coreinit___OSGetCopyDataSize));
    assert(!ld32(old_data));
    assert(status(imp_coreinit___OSResizeCopyData, {0x10000}) == 1);
    assert(status(imp_sysapp_SYSPackArgs) == -48000);
    assert(status(imp_coreinit___OSGetCopyDataSize) == 0x10000);
    assert(status(imp_sysapp_SYSGetStandardArgs, {out}) == 1);
    call(imp_sysapp_SYSClearSysArgs);
    st32(out, data); st32(out+4, 4);
    assert(!status(imp_sysapp__SYSSerializeStandardArgsIn, {out}));
    st32(out,100); st32(out+16,101); st32(out+32,0);
    assert(!status(imp_sysapp_SYSGetArguments, {out,caller}));
    assert(ld32(out+4) == 3 && ld32(out+12) == 4 && ld32(ld32(out+8)) == ld32(data));
    assert(!ld32(out+20) && ld32(caller)==15 && ld64(caller+8)==nexo_title_id);
    assert(status(imp_sysapp_SYSGetArguments, {0xfffffffc,caller}) == -10000);
    std::strcpy(reinterpret_cast<char*>(mem::ptr(tag)), "sys:result");
    st32(data, 0x124500ff);
    assert(!status(imp_sysapp_SYSSerializeSysArgs, {tag,data,4}));
    assert(!status(imp_sysapp_SYSPackArgs));
    assert(!status(imp_sysapp_SYSGetArguments, {out,caller}));
    assert(ld32(out+20) == 3 && ld32(out+28) == 4 && ld32(ld32(out+24)) == 0x124500ff);
    assert(!status(imp_sysapp_SYSGetStandardArgs, {out}));
    assert(ld32(ld32(out)) == 0x413c3e00 && ld32(ld32(out+8)) == 0x124500ff);
    auto field=[&](const char* name,uint32_t word,uint32_t n=4u){
        std::strcpy(reinterpret_cast<char*>(mem::ptr(tag)),name);
        st32(data,word);
        assert(!status(imp_sysapp_SYSSerializeSysArgs,{tag,data,n}));
    };
    field("mode",3);
    field("slot_id",2);
    field("mii",0x11223344,0x60);
    field("JUMP_TO",4);
    field("needs_return",0,0);
    field("first_boot_kind",6);
    assert(!status(imp_sysapp_SYSPackArgs));
    st32(out+32,0xc0ffee);
    assert(!status(imp_sysapp__SYSGetMiiStudioArgs,{out}));
    assert(ld32(out+16)==3 && ld32(out+20)==2 && ld32(out+28)==0x60);
    assert(ld32(ld32(out+24))==0x11223344 && ld32(out+32)==0xc0ffee);
    assert(!status(imp_sysapp__SYSGetAccountArgs,{out}));
    assert(ld32(out+16)==2 && ld32(out+20)==3 && ld32(out+28)==0x60);
    assert(!status(imp_sysapp__SYSGetSettingsArgs,{out}));
    assert(ld32(out+16)==4 && ld32(out+20)==1 && ld32(out+24)==6 && ld32(out+28)==0x60);
    assert(ld32(ld32(out))==0x413c3e00 && ld32(ld32(out+8))==0x124500ff);
    assert(status(imp_sysapp__SYSGetSettingsArgs,{ld32(out)})==-10000);
    field("mode",7,1);
    assert(status(imp_sysapp__SYSGetMiiStudioArgs,{out})==-10000 && ld32(out+16)==4);
    assert(status(imp_sysapp__SYSGetAccountArgs,{UINT32_MAX})==-10000);
    assert(status(imp_proc_ui_ProcUICalcMemorySize,{1})==0x8000+0x8c0+100);
    assert(!status(imp_proc_ui_ProcUICalcMemorySize,{UINT32_MAX}));
    call(imp_proc_ui_ProcUISetCallbackStackSize,{0x1000});
    assert(status(imp_proc_ui_ProcUISetMemoryPool,{base,0x1000})<0);
    assert(status(imp_proc_ui_ProcUISetMemoryPool,{0xfffffff0,0x5000})<0);
    assert(!status(imp_proc_ui_ProcUISetMemoryPool,{base,0x5000}));
    call(imp_proc_ui_ProcUIInit, {callback});
    call(imp_proc_ui_ProcUIRegisterBackgroundCallback,{callback,0,1,1});
    call(imp_proc_ui_ProcUIRegisterBackgroundCallback,{callback,0,0,3});
    assert(cafe_proc::background.size()==1 && cafe_proc::background[0].ticks==0x100000001ull);
    call(imp_proc_ui_ProcUIClearCallbacks);
    assert(cafe_proc::background.empty());
    call(imp_sysapp__SYSLaunchMenuWithCheckingAccount, {2});
    assert(!status(imp_proc_ui_ProcUIProcessMessages));
    call(imp_sysapp_SYSLaunchMenu);
    assert(status(imp_proc_ui_ProcUIProcessMessages)==3);
    assert(status(imp_proc_ui_ProcUIProcessMessages)==3 && exited==1);
    call(imp_proc_ui_ProcUIShutdown);
#ifdef _WIN32
    VirtualFree(mapped, 0, MEM_RELEASE);
#else
    munmap(mapped, size);
#endif
}
