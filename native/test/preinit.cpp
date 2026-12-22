// SPDX-License-Identifier: MPL-2.0
// Stand-alone regression. No guest code or OS images.
#include "runtime.h"
#include "rpx_preinit.h"
#include "rpx_tls.h"
#include "rpx_process.h"
#include "crash_memory.h"
#include <cassert>
#include <fstream>
#include <sys/mman.h>
#include <zlib.h>

extern "C" const unsigned nexo_code_end = 0x04000000;
namespace crash_memory {
bool enabled(){return false;}
void install(std::vector<Section>,const uint8_t*){}
}
using Bytes = std::vector<uint8_t>;
constexpr uint32_t entry=0x02001000, hook=0x03006000;
static void put(Bytes& v,size_t off,uint32_t n) {
    for (unsigned i=0;i<4;i++) v.at(off+i)=uint8_t(n>>(24-8*i));
}
static Bytes table(uint32_t address, const char* name="__preinit_user"){
    Bytes b(24);
    put(b,0,1); put(b,8,address); put(b,12,24);
    b.insert(b.end(), name, name+std::strlen(name)+1);
    return b;
}

static LoadedModule load(Bytes payload,uint32_t flags, LoadedModule mod={}) {
    if (flags & 0x08000000) {
        uLongf n=compressBound(payload.size());
        Bytes zipped(4+n);
        put(zipped,0,payload.size());
        assert(compress(zipped.data()+4,&n,payload.data(),payload.size())==Z_OK);
        zipped.resize(4+n);
        payload.swap(zipped);
    }
    Bytes rpx(92);
    put(rpx,0,0x7f454c46);
    put(rpx,24,entry); put(rpx,32,52);
    put(rpx,46,(40u<<16)|1u);
    put(rpx,56,cafe_startup::export_type); put(rpx,60,flags);
    put(rpx,64,0xc0000000); put(rpx,68,rpx.size()); put(rpx,72,payload.size());
    rpx.insert(rpx.end(),payload.begin(),payload.end());
    std::ofstream("sample.rpx",std::ios::binary).write((const char*)rpx.data(),rpx.size());
    assert(load_rpx("sample.rpx",mod));
    assert(mod.entry==entry && !mod.data_end);
    return mod;
}

static void check_tls() {
    constexpr auto addr = mem::kMem2Start, desc = addr + 0x80;
    auto* p = mmap(mem::ptr(addr), 4096, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    assert(p == mem::ptr(addr));
    auto attempt = [&](bool packed, uint32_t type, uint32_t offset, uint32_t target, uint32_t module) {
        Bytes rpx(52+7*40);
        put(rpx,0,0x7f454c46);
        put(rpx,24,entry); put(rpx,32,52); put(rpx,46,(40u<<16)|7);
        auto section = [&](unsigned i, uint32_t kind, uint32_t flags, uint32_t ea, Bytes body) {
            const auto header = 52 + i*40;
            if (packed && kind!=8) {
                uLongf n=compressBound(body.size());
                Bytes zipped(4+n);
                put(zipped,0,body.size());
                assert(compress(zipped.data()+4,&n,body.data(),body.size())==Z_OK);
                zipped.resize(n+4);
                body.swap(zipped);
                flags |= 0x08000000;
            }
            put(rpx,header+4,kind); put(rpx,header+8,flags); put(rpx,header+12,ea);
            put(rpx,header+16,rpx.size()); put(rpx,header+20,body.size()); put(rpx,header+32,4);
            if (kind!=8) rpx.insert(rpx.end(),body.begin(),body.end());
        };
        section(1,1,0x04000003,addr,{1,2,3,4});
        section(2,8,0x04000003,addr+8,Bytes(4));
        section(3,1,3,desc,Bytes(8,0xee));
        Bytes syms(32);
        put(syms,20,offset); put(syms,28,(type<<24)|module);
        section(4,2,0,0,syms);
        Bytes relas(24);
        put(relas,0,desc); put(relas,4,0x100|68);
        put(relas,12,target); put(relas,16,0x100|78); put(relas,20,-1u);
        section(5,4,0,0,relas);
        put(rpx,52+5*40+24,4); put(rpx,52+5*40+28,3);
        Bytes file_info(0x60);
        put(file_info,0,0xcafe0402); put(file_info,0x50,20900); put(file_info,0x58,0xffff0006);
        section(6,0x80000004,0,0,file_info);
        std::ofstream("sample.rpx",std::ios::binary).write((const char*)rpx.data(),rpx.size());
        LoadedModule mod{};
        return load_rpx("sample.rpx",mod);
    };
    for (bool packed : {false,true}) {
        std::ofstream("app.xml") << "<app><sdk_version>4294967296</sdk_version></app>";
        assert(attempt(packed,6,9,desc+4,2) && cafe_process::sdk_version == 20900);
        std::ofstream("app.xml") << "<app><sdk_version type=\"unsignedInt\" length=\"4\">  21301\n</sdk_version></app>";
        assert(attempt(packed,6,9,desc+4,2));
        assert(cafe_process::sdk_version == 21301);
        assert(ld32(desc)==1 && ld32(desc+4)==8 && cafe_tls::image.alignment==64);
        assert(cafe_tls::image.bytes==Bytes({1,2,3,4,0,0,0,0,0,0,0,0}));
        for (auto target : {desc,desc+1,desc+8,0xfffffffc}) {
            assert(!attempt(packed,6,9,target,2));
            assert(!cafe_process::sdk_version);
            assert(ld32(desc)==0xeeeeeeee && cafe_tls::image.bytes.empty());
        }
        assert(!attempt(packed,1,9,desc+4,2));
        assert(!attempt(packed,6,9,desc+4,3)); // Non-TLS symbol owner.
        assert(!attempt(packed,6,13,desc+4,2));
        assert(!attempt(packed,6,0,desc+4,2));
    }
    assert(!std::remove("app.xml"));
    assert(!munmap(p,4096));
}

int main() {
    check_tls();
    using namespace cafe_startup;
    auto t=table(hook);
    auto mod=load(t,0x08000006);
    assert(!cafe_process::sdk_version);
    assert(mod.preinit_user==hook && load(t,6).preinit_user==hook);
    assert(load(t,2,mod).preinit_user==0);
    assert(load(table(hook,"__preinit_user2"),6,mod).preinit_user==0);
    assert(load(table(hook,"__PREINIT_USER"),6).preinit_user==0);
    uint32_t out=0;
    for (auto v: {0u,hook+1,entry,nexo_code_end,0xc0001000u}) {
        auto wrong=table(v);
        assert(!inspect(wrong.data(),wrong.size(),nexo_code_end,entry,out) && !out);
    }
    for (auto pos: {0u,8u,12u,600u}) {
        auto wrong=t;
        put(wrong,12,pos);
        assert(!inspect(wrong.data(),wrong.size(),nexo_code_end,entry,out) && !out);
    }
    assert(!inspect(t.data(),7,nexo_code_end,entry,out));
    assert(!inspect(t.data(),max_export_size+1,nexo_code_end,entry,out));
    auto wrong=t;
    put(wrong,0,UINT32_MAX);
    assert(!inspect(wrong.data(),wrong.size(),nexo_code_end,entry,out));
    assert(inspect(t.data(),t.size(),nexo_code_end,entry,out) && out==hook);
    assert(!inspect(t.data(),t.size(),nexo_code_end,entry,out));
    uint32_t words[3]{};
    unsigned calls=0,allocs=0;
    auto alloc=[&]{ ++allocs;return 0x800u; };
    auto write=[&](uint32_t p,uint32_t v){words[(p-0x800)/4]=v;};
    auto read=[&](uint32_t p){return words[(p-0x800)/4];};
    auto invoke=[&](uint32_t fn,uint32_t r3,uint32_t r4,uint32_t r5){
        assert(!mod.preinit_user && fn==hook && r3==0x800 && r4==r3+4 && r5==r4+4);
        assert(read(r3)==0xf4000000 && read(r4)==0xe0000000 && read(r5)==0x11000000);
        write(r5,0x11000040);
        write(r3,0);
        ++calls;
    };
    base.publish(0xf4000000,0xe0000000,0x11000000);
    run(mod.preinit_user,alloc,write,invoke,read);
    run(mod.preinit_user,alloc,write,invoke,read);
    assert(calls==1 && allocs==1 && base.get(1)==0x11000040);
    assert(base.get(8)==0xe0000000 && base.get(0)==0xf4000000 && !base.get(2));
}
