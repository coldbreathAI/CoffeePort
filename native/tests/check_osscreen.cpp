// SPDX-License-Identifier: MPL-2.0
#include <cassert>
#include <algorithm>
#include <cstring>
#include <mutex>
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/coreinit_generic_range.inc"
#include "../src/hle/osscreen.inc"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
static constexpr uint32_t base=mem::kMem2Start, tv=base+256, drc=tv+8*1024*1024;
static bool recording;
static int submits=0,phase=0,init=0;
static uint32_t last[2]{},allocs=0;
uint32_t mem::host_alloc(uint32_t size,uint32_t align) {
    static uint32_t cursor=kHostStart;
    assert(align==256 && !(cursor&255) && cursor+size<kHostStart+8*1024*1024);
    ++allocs;
    cursor+=size;
    return cursor-size;
}
bool gx2::recording_display_list() { return recording; }
extern "C" void imp_gx2_GX2Init(Cpu* c) {
    assert(!arg(c,0));
    ++init;
}
extern "C" void imp_gx2_GX2SetTVBuffer(Cpu* c) {
    assert(arg(c,1)==1280*720*8 && arg(c,2)==3 && arg(c,3)==0x1a);
}
extern "C" void imp_gx2_GX2SetDRCBuffer(Cpu* c) {
    assert(arg(c,1)==896*480*8 && arg(c,2)==1 && arg(c,3)==0x1a);
}
extern "C" void imp_gx2_GX2CopyColorBufferToScanBuffer(Cpu* c) {
    const auto cb=arg(c,0),target=arg(c,1);
    const bool pad=target==4;
    assert(phase++==0 && (pad || target==1));
    assert(ld32(cb)==1 && ld32(cb+4)==(pad ? 854 : 1280));
    assert(ld32(cb+8)==(pad ? 480 : 720) && ld32(cb+0x3c)==(pad ? 896 : 1280));
    assert(ld32(cb+0x20)==(pad ? 896*480 : 1280*720)*4);
    assert(ld32(cb+0x14)==0x1a && ld32(cb+0x30)==1 && ld32(cb+0x7c)==1);
    auto image=ld32(cb+0x24);
    assert(cafe_screen::scan_source(target,image));
    assert(!cafe_screen::scan_source(pad ? 1 : 4,image));
    assert(!cafe_screen::scan_source(target,pad ? drc : tv));
    assert(!cafe_screen::scan_source(target,0));
    assert(!cafe_screen::scan_source(2,image));
    last[pad]=image;
}
void gx2::wait_for_buffer_users() { assert(phase++==1); }
extern "C" void imp_gx2_GX2SwapScanBuffers(Cpu* c) { assert(phase++==2); }
extern "C" void imp_gx2_GX2WaitForFlip(Cpu* c) {
    assert(phase==3);
    phase=0;
    ++submits;
}
static uint32_t call(PpcFunc fn,std::initializer_list<uint32_t> args={}) {
    Cpu c{};
    std::copy(args.begin(),args.end(),c.r+3);
    fn(&c);
    return c.r[3];
}
static void map_ram(uint32_t address,unsigned bytes) {
    auto* data=mem::ptr(address);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)==data);
#endif
}
int main() {
    map_ram(base,16*1024*1024);
    map_ram(mem::kHostStart,8*1024*1024);
    constexpr uint32_t frame=1280*720*4;
    call(imp_coreinit_OSScreenInit);
    call(imp_coreinit_OSScreenInit);
    assert(init==1);
    assert(call(imp_coreinit_OSScreenGetBufferSizeEx,{0})==2*frame);
    assert(call(imp_coreinit_OSScreenGetBufferSizeEx,{1})==896*480*8);
    assert(!call(imp_coreinit_OSScreenGetBufferSizeEx,{2}));
    for (auto bad:{tv+4,0u,mem::kMem2End-256,mem::kHostStart,0xffffff00u}) {
        call(imp_coreinit_OSScreenSetBufferEx,{0,bad});
        call(imp_coreinit_OSScreenClearBufferEx,{0,0xdeadbeef});
        call(imp_coreinit_OSScreenFlipBuffersEx,{0});
        assert(!allocs && !submits);
    }
    call(imp_coreinit_OSScreenSetBufferEx,{0,tv});
    call(imp_coreinit_OSScreenSetBufferEx,{1,drc});
    call(imp_coreinit_OSScreenEnableEx,{0,1});
    call(imp_coreinit_OSScreenEnableEx,{1,1});
    call(imp_coreinit_OSScreenClearBufferEx,{0,0x11223300});
    assert(ld32(tv)==0x11223300 && ld32(tv+frame-4)==0x11223300 && !ld32(tv+frame));
    assert(ld8(tv)==0x11 && ld8(tv+2)==0x33);
    call(imp_coreinit_OSScreenPutPixelEx,{0,1279,719,0x44332200});
    call(imp_coreinit_OSScreenPutPixelEx,{0,1280,719,1});
    call(imp_coreinit_OSScreenPutPixelEx,{0,0,720,1});
    assert(ld32(tv+frame-4)==0x44332200 && !ld32(tv+frame));
    std::strcpy(reinterpret_cast<char*>(mem::ptr(base)),"A\na");
    call(imp_coreinit_OSScreenPutFontEx,{0,2,2,base});
    assert(ld32(tv+4*(50*1280+36))==0xffffffff);
    assert(ld32(tv+4*(74*1280+36))==0x11223300);
    assert(ld32(tv+4*(80*1280+36))==0xffffffff);
    call(imp_coreinit_OSScreenPutFontEx,{0,79,29,base});
    call(imp_coreinit_OSScreenPutFontEx,{0,UINT32_MAX,UINT32_MAX,base});
    call(imp_coreinit_OSScreenPutFontEx,{0,0,0,0xfffffff0});
    assert(!ld32(tv+frame));
    recording=true;
    call(imp_coreinit_OSScreenFlipBuffersEx,{0});
    assert(!submits);
    recording=false;
    call(imp_coreinit_OSScreenFlipBuffersEx,{0});
    assert(submits==1 && ld32(last[0])==0x112233ff && ld32(last[0]+frame-4)==0x443322ff);
    call(imp_coreinit_OSScreenClearBufferEx,{0,0x12345600});
    assert(ld32(tv)==0x11223300 && ld32(tv+frame)==0x12345600);
    call(imp_coreinit_OSScreenFlipBuffersEx,{0});
    assert(submits==2 && ld32(last[0])==0x123456ff && allocs==1);
    call(imp_coreinit_OSScreenPutPixelEx,{1,853,479,0x99887700});
    call(imp_coreinit_OSScreenPutPixelEx,{1,854,479,1});
    call(imp_coreinit_OSScreenFlipBuffersEx,{1});
    const auto edge=4*(479*896+853);
    assert(submits==3 && ld32(last[1]+edge)==0x998877ff && !ld32(drc+edge+4));
    assert(ld32(last[0])==0x123456ff);
    call(imp_coreinit_OSScreenEnableEx,{0,0});
    assert(submits==4 && ld32(last[0])==255);
    call(imp_coreinit_OSScreenFlipBuffersEx,{0});
    assert(submits==4);
    call(imp_coreinit_OSScreenEnableEx,{0,1});
    assert(submits==5 && ld32(last[0])==0x112233ff && allocs==2);
    call(imp_coreinit_OSScreenShutdown);
    call(imp_coreinit_OSScreenClearBufferEx,{0,255});
    call(imp_coreinit_OSScreenFlipBuffersEx,{0});
    assert(submits==5 && ld32(tv)==0x11223300);
    assert(!cafe_screen::scan_source(1,last[0]));
    assert(!cafe_screen::scan_source(4,last[1]));
    call(imp_coreinit_OSScreenInit);
    call(imp_coreinit_OSScreenSetBufferEx,{0,tv});
    call(imp_coreinit_OSScreenEnableEx,{0,1});
    call(imp_coreinit_OSScreenFlipBuffersEx,{0});
    assert(submits==6 && init==2 && allocs==2 && cafe_screen::scan_source(1,last[0]));
}
