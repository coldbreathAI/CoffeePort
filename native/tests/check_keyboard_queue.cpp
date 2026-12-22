// SPDX-License-Identifier: MPL-2.0
// Exercise the guest entry points with a synthetic MEM2 page and no devices.
#include <cassert>
#include <cstring>
#include <string_view>
#include "../src/runtime.h"
#include "../src/hle/coreinit_generic_range.inc"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
constexpr uint32_t base=mem::kMem2Start, bytes=65536, q=base+64, dest=base+128;
static bool writable_buffer(uint32_t p,uint32_t n) {
    return cafe_sync::mapped(p,n)&&p>=base&&uint64_t(p)+n<=base+bytes;
}
#include "../src/hle/keyboard_queue.inc"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

HleReg::HleReg(const char* l,const char* n,PpcFunc f):lib(l),name(n),fn(f){}
static uint32_t call(PpcFunc fn,uint32_t address=q,uint32_t a=0,uint32_t b=0) {
    Cpu cpu{};
    cpu.r[3]=address;
    cpu.r[4]=a;
    cpu.r[5]=b;
    fn(&cpu);
    return cpu.r[3];
}

static void modes() {
    call(imp_nsyskbd_KPRInitQueue);
    assert(call(imp_nsyskbd_KPRGetMode)==1);
    assert(ld8(q+12)==0&&ld8(q+15)==1&&ld16(q+16)==0&&!ld32(q+20));
    assert(ld16(q+18)==0xa5a5&&ld32(q+8)==0xa5a5a5a5u);
    assert(ld8(q-1)==0xa5&&ld8(q+24)==0xa5);
    constexpr uint32_t other=q+29,custom=0x10203040;
    call(imp_nsyskbd_KPRSetMode,other,custom);
    assert(ld8(other+12)==0x10&&ld8(other+15)==0x40);
    assert(call(imp_nsyskbd_KPRGetMode,other)==custom&&call(imp_nsyskbd_KPRGetMode)==1);
    for(auto reset:{imp_nsyskbd_KPRClearQueue,imp_nsyskbd_KPRSetMode}){
        st16(other+16,0x0202);
        st32(other+20,0xffffffff);
        call(reset,other,custom);
        assert(!ld16(other+16)&&!ld32(other+20)&&ld32(other+12)==custom);
        assert(ld16(other+18)==0xa5a5&&!call(imp_nsyskbd_KPRPutChar,other,'X'));
    }
}

static void mixed_queue() {
    call(imp_nsyskbd_KPRInitQueue);
    constexpr uint16_t text[]={'A',0x03a3,0x3042,0x8001,0x5229,0xfffc};
    for(unsigned i=0;i<6;++i)st16(q+2*i,text[i]);
    st8(q+16,2);
    st8(q+17,4);
    st32(q+20,0xabcd);
    uint8_t before[24];
    std::memcpy(before,mem::ptr(q),24);
    assert(!call(imp_nsyskbd_KPRGetChar)&&!call(imp_nsyskbd_KPRPutChar,q,'X'));
    for(uint32_t cap:{0u,1u,3u,6u,7u,UINT32_MAX}){
        std::memset(mem::ptr(dest),0xa5,20);
        assert(call(imp_nsyskbd_KPRLookAhead,q,dest,cap)==(cap?6u:0u));
        unsigned written=0;
        while(written<6&&written<cap){
            assert(ld16(dest+2*written)==text[written]);
            ++written;
        }
        if(cap>6){assert(!ld16(dest+12));++written;}
        assert(ld16(dest+2*written)==0xa5a5&&!std::memcmp(before,mem::ptr(q),24));
    }
    for(unsigned i=6;i>2;--i){
        assert(call(imp_nsyskbd_KPRRemoveChar)==uint32_t(int32_t(int16_t(text[i-1]))));
        assert(ld8(q+16)==2&&ld8(q+17)==i-3&&ld32(q+20)==0xabcd);
    }
    assert(!call(imp_nsyskbd_KPRRemoveChar)&&ld16(q+16)==0x0200);
    assert(!call(imp_nsyskbd_KPRPutChar,q,'Y')&&!call(imp_nsyskbd_KPRGetChar));
    assert(call(imp_nsyskbd_KPRLookAhead,q,dest,3)==2);
    assert(ld16(dest)=='A'&&ld16(dest+2)==0x03a3&&!ld16(dest+4));
}

static void direct_text() {
    call(imp_nsyskbd_KPRInitQueue);
    assert(!call(imp_nsyskbd_KPRGetChar));
    assert(!call(imp_nsyskbd_KPRLookAhead,q,dest,1)&&!ld16(dest)&&ld16(dest+2)==0xa5a5);
    constexpr uint32_t text[]={'A',0x1234,0x7fff,0xffff8000,0xffffffff};
    for(unsigned i=0;i<5;++i){
        assert(call(imp_nsyskbd_KPRPutChar,q,text[i])==i+1);
        assert(ld8(q+16)==i+1&&!ld8(q+17));
    }
    assert(ld8(q+2)==0x12&&ld8(q+3)==0x34);
    assert(!call(imp_nsyskbd_KPRPutChar,q,'X')&&ld16(q+10)==0xa5a5);
    assert(!call(imp_nsyskbd_KPRRemoveChar));
    constexpr uint32_t copy=base+256;
    std::memcpy(mem::ptr(copy),mem::ptr(q),24);
    for(auto ch:text)assert(call(imp_nsyskbd_KPRGetChar)==ch);
    assert(!call(imp_nsyskbd_KPRGetChar)&&!ld16(q+16));
    assert(call(imp_nsyskbd_KPRGetChar,copy)=='A');
    assert(call(imp_nsyskbd_KPRPutChar,copy,'Z')==5);
    assert(call(imp_nsyskbd_KPRLookAhead,copy,dest,6)==5&&ld16(dest+8)=='Z');
    assert(ld16(dest)==0x1234&&!ld16(dest+10));
}

static void invalid_ranges() {
    const auto end=base+bytes;
    for(auto p:{0u,0xfffffffeu,end-23,base-1}){
        call(imp_nsyskbd_KPRInitQueue,p);
        call(imp_nsyskbd_KPRSetMode,p,1);
        call(imp_nsyskbd_KPRClearQueue,p);
        assert(!call(imp_nsyskbd_KPRGetMode,p)&&!call(imp_nsyskbd_KPRRemoveChar,p));
        assert(!call(imp_nsyskbd_KPRGetChar,p)&&!call(imp_nsyskbd_KPRPutChar,p,'A'));
        assert(!call(imp_nsyskbd_KPRLookAhead,p,dest,1)&&ld16(dest)==0xa5a5);
    }
    call(imp_nsyskbd_KPRInitQueue);
    assert(call(imp_nsyskbd_KPRPutChar,q,'A')==1);
    for(auto p:{0u,0xfffffffeu,end-2,q-2,q,q+23}){
        assert(!call(imp_nsyskbd_KPRLookAhead,q,p,2));
        assert(ld16(q)=='A'&&ld8(q+16)==1&&ld16(end-2)==0xa5a5);
    }
    assert(call(imp_nsyskbd_KPRLookAhead,q,end-2,1)==1&&ld16(end-2)=='A');
    for(auto invalid:{0x0601,0x00ff,0xffff,0x0700}){
        st16(q+16,invalid);
        assert(!call(imp_nsyskbd_KPRGetChar)&&!call(imp_nsyskbd_KPRPutChar,q,'B'));
        assert(!call(imp_nsyskbd_KPRRemoveChar)&&!call(imp_nsyskbd_KPRLookAhead,q,dest,9));
        assert(ld16(q+16)==invalid&&ld16(dest)==0xa5a5);
    }
    call(imp_nsyskbd_KPRClearQueue);
    assert(call(imp_nsyskbd_KPRPutChar,q,'B')==1);
}

static void ready_prefix() {
    for (uint32_t mode : {0u,1u}) {
        call(imp_nsyskbd_KPRSetMode,q,mode);
        assert(call(imp_nsyskbd_KPRPutChar,q,'A')==1);
        assert(call(imp_nsyskbd_KPRPutChar,q,0x8001)==2);
        for (unsigned i=0;i<4;++i) st16(q+4+2*i,0x3041+i);
        st8(q+17,4);
        assert(call(imp_nsyskbd_KPRGetChar)=='A' && ld16(q+16)==0x0104);
        assert(!call(imp_nsyskbd_KPRPutChar,q,'B'));
        assert(call(imp_nsyskbd_KPRGetChar)==0xffff8001 && ld16(q+16)==4);
        assert(!call(imp_nsyskbd_KPRGetChar));
        assert(call(imp_nsyskbd_KPRLookAhead,q,dest,5)==4 && !ld16(dest+8));
        for (unsigned i=0;i<4;++i) assert(ld16(dest+2*i)==0x3041+i);
        for (unsigned i=0;i<4;++i) assert(call(imp_nsyskbd_KPRRemoveChar)==0x3044-i);
        assert(call(imp_nsyskbd_KPRGetMode)==mode);
        assert(call(imp_nsyskbd_KPRPutChar,q,'B')==1 && call(imp_nsyskbd_KPRGetChar)=='B');
    }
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
    const std::string_view test=argv[1];
    if(test=="modes")modes();
    else if(test=="mixed")mixed_queue();
    else if(test=="text")direct_text();
    else if(test=="ranges")invalid_ranges();
    else if(test=="prefix")ready_prefix();
    else return 1;
}
