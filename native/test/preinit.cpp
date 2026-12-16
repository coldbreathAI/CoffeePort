// SPDX-License-Identifier: MPL-2.0
// Stand-alone regression. No guest code or OS images.
#include "runtime.h"
#include "rpx_preinit.h"
#include "crash_memory.h"
#include <cassert>
#include <fstream>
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

int main() {
    using namespace cafe_startup;
    auto t=table(hook);
    auto mod=load(t,0x08000006);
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
