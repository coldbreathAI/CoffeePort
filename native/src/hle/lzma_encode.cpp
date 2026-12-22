// SPDX-License-Identifier: MPL-2.0
// LZMA SDK 9.20 guest interface backed by the single-threaded SDK 25.01.
// Only guest addresses reach guest callbacks. Native work areas are private.
#include "../runtime.h"
#include "coreinit_generic_range.inc"
#include "lzma_sdk/Lzma2Enc.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <memory>

namespace cafe_encode {
using W = uint32_t;
constexpr W bad = SZ_ERROR_PARAM;
static bool writable(W a,W n) {
    return cafe_sync::mapped(a,n) && ((a>=mem::kMem2Start&&a<mem::kRuntimeEnd)||a>=mem::kFgBucket);
}
static bool word(W a) { return !(a&3) && writable(a,4); }
static bool overlaps(W a,W n,W b,W m) {
    return n && m && uint64_t(a)+n>b && uint64_t(b)+m>a;
}
static bool valid_fn(W a) { return a && !(a&3) && dispatch::lookup(a); }
static W cb(W v) {
    return !(v&3) && cafe_sync::mapped(v,4) && valid_fn(ld32(v)) ? ld32(v) : 0;
}
static bool stack(Cpu* c,unsigned words) {
    return !(c->r[1]&3) && cafe_sync::mapped(c->r[1],8+4*words);
}
// guest_call reserves and writes a 0x40-byte PPC frame below r1. Some
// callers also need local scratch space above that frame.
static bool callback_space(const Cpu* c,W scratch=0) {
    const W sp=c->r[1],bytes=0x40+scratch;
    return !(sp&7)&&sp>=bytes&&writable(sp-bytes,bytes);
}
static W extra(Cpu* c,unsigned i) { return ld32(c->r[1]+8+4*i); }
static W dictionary(int level,W value) {
    if(value)return value;
    if(level<0)level=5;
    return level<=5 ? 1u<<(14+level*2) : level==6 ? 1u<<25 : 1u<<26;
}
static CLzma2EncProps settings(W p,bool two) {
    CLzma2EncProps props{};
    Lzma2EncProps_Init(&props);
    auto& a=props.lzmaProps;
    if (p) {
        a.level=int32_t(ld32(p));a.dictSize=ld32(p+4);
        a.lc=int32_t(ld32(p+8));a.lp=int32_t(ld32(p+12));a.pb=int32_t(ld32(p+16));
        a.algo=int32_t(ld32(p+20));a.fb=int32_t(ld32(p+24));a.btMode=int32_t(ld32(p+28));
        a.numHashBytes=int32_t(ld32(p+32));a.mc=ld32(p+36);a.writeEndMark=ld32(p+40);
        if(two)props.blockSize=ld32(p+48);
    }
    a.dictSize=dictionary(a.level,a.dictSize);
    if(a.numHashBytes<0)a.numHashBytes=4;
    a.numThreads=props.numBlockThreads_Max=props.numBlockThreads_Reduced=props.numTotalThreads=1;
    if(two&&!props.blockSize)
        props.blockSize=std::max<uint64_t>(a.dictSize,std::clamp<uint64_t>(uint64_t(a.dictSize)*4,1<<20,1<<28));
    return props;
}
static bool valid(const CLzmaEncProps& a) {
    return a.dictSize<=(1u<<27) && a.lc<=8 && a.lp<=4 && a.pb<=4 && a.mc<=(1u<<30);
}

// The guest owns opaque encoder tokens and stream staging areas. Never put
// a host function pointer, virtual address or native structure in these areas.
struct Allocator {
    W object{},get{},drop{};
    bool bind(W a) {
        if((a&3)||!cafe_sync::mapped(a,8))return false;
        object=a;get=ld32(a);drop=ld32(a+4);
        return valid_fn(get)&&valid_fn(drop);
    }
    W take(Cpu* c,W n) const {
        if(!callback_space(c))return 0;
        W p=guest_call(c,get,{object,n});
        if(!p)return 0;
        if((p&3)||!writable(p,n)||overlaps(p,n,object,8))return 0;
        return p;
    }
    void give(Cpu* c,W p) const { if(p&&callback_space(c))guest_call(c,drop,{object,p}); }
};
struct Work {
    ISzAlloc api{allocate,release};
    // The limit applies across all live handles, transient encoders and
    // concurrent calls. Include the allocation header in the reservation.
    static constexpr size_t limit=512u<<20;
    static inline std::atomic<size_t> used{0};
    struct alignas(std::max_align_t) Block { size_t bytes; };
    static bool reserve(size_t bytes) {
        auto prior=used.load(std::memory_order_relaxed);
        do {
            if(bytes>limit-prior)return false;
        } while(!used.compare_exchange_weak(prior,prior+bytes,std::memory_order_relaxed));
        return true;
    }
    static void give_back(size_t bytes) { used.fetch_sub(bytes,std::memory_order_relaxed); }
    static void* allocate(ISzAllocPtr,size_t n) {
        if(!n||n>limit-sizeof(Block))return nullptr;
        const auto bytes=sizeof(Block)+n;
        if(!reserve(bytes))return nullptr;
        auto* b=static_cast<Block*>(std::malloc(bytes));
        if(!b){give_back(bytes);return nullptr;}
        b->bytes=bytes;
        return b+1;
    }
    static void release(ISzAllocPtr,void* p) {
        if(!p)return;
        auto* b=static_cast<Block*>(p)-1;
        const auto bytes=b->bytes;
        std::free(b);
        give_back(bytes);
    }
};
// SDK 9.20 rounds to a power of two or three halves of that power.
// The host SDK rounds larger windows to whole MiB, which changes headers.
static void guest_dictionary(W out,W requested) {
    W bytes=4096;
    while(bytes<requested) {
        const W half=bytes>>1;
        if(requested<=bytes+half){bytes+=half;break;}
        bytes<<=1;
    }
    for(unsigned i=0;i<4;i++)st8(out+1+i,Byte(bytes>>(8*i)));
}
struct Codec {
    Work work;
    CLzmaEncHandle one{};
    CLzma2EncHandle two{};
    Allocator alloc,big;
    W token{},dictionarySize{};
    bool busy{};
    bool init(bool second) {
        auto* a=&work.api;
        if(second)two=Lzma2Enc_Create(a,a);
        else one=LzmaEnc_Create(a);
        return (one||two) && configure(settings(0,second))==SZ_OK;
    }
    W configure(const CLzma2EncProps& s) {
        if(!valid(s.lzmaProps))return bad;
        W rc=two?Lzma2Enc_SetProps(two,&s):LzmaEnc_SetProps(one,&s.lzmaProps);
        if(!rc)dictionarySize=s.lzmaProps.dictSize;
        return rc;
    }
    ~Codec(){
        if(one)LzmaEnc_Destroy(one,&work.api,&work.api);
        if(two)Lzma2Enc_Destroy(two);
    }
};
static std::mutex guard;
static std::array<std::unique_ptr<Codec>,32> codecs;
struct Access {
    Codec* ptr{};
    Access(W token,bool two){
        std::lock_guard lock(guard);
        for(auto& d:codecs)
            if(d && token==d->token && !d->busy && bool(d->two)==two) {
                ptr=d.get();ptr->busy=true;break;
            }
    }
    ~Access(){ if(ptr){std::lock_guard lock(guard);ptr->busy=false;} }
};
static W create(Cpu* c,bool two) {
    if(!callback_space(c))return 0;
    auto entry=std::unique_ptr<Codec>(new(std::nothrow) Codec());
    if(!entry||!entry->alloc.bind(arg(c,0))||(two&&!entry->big.bind(arg(c,1)))||!entry->init(two))return 0;
    W token=entry->alloc.take(c,16);
    if(!token)return 0;
    entry->token=token;
    {
        std::lock_guard lock(guard);
        for(auto& obj:codecs)if(obj && overlaps(obj->token,16,token,16))return 0;
        for(auto& obj:codecs)if(!obj){obj=std::move(entry);return token;}
    }
    entry->alloc.give(c,token);
    return 0;
}
static void destroy(Cpu* c,bool two) {
    if(!callback_space(c))return;
    std::unique_ptr<Codec> old;
    {
        std::lock_guard lock(guard);
        for(auto& d:codecs)
            if(d && d->token==arg(c,0) && !d->busy && bool(d->two)==two) {
                old=std::move(d);break;
            }
    }
    if(old)old->alloc.give(c,old->token);
}
static W set(Cpu* c,bool two) {
    W p=arg(c,1);
    if((p&3)||!cafe_sync::mapped(p,two?60:48))return bad;
    Access a(arg(c,0),two);
    return a.ptr?a.ptr->configure(settings(p,two)):bad;
}
static W write(Cpu* c,bool two) {
    Access a(arg(c,0),two);
    if(!a.ptr)return bad;
    if(two)return Lzma2Enc_WriteProperties(a.ptr->two);
    W dest=arg(c,1),len=arg(c,2);
    if(!word(len)||ld32(len)<5||!writable(dest,5)||overlaps(dest,5,len,4))return bad;
    size_t n=ld32(len);
    W rc=LzmaEnc_WriteProperties(a.ptr->one,mem::ptr(dest),&n);
    if(!rc)guest_dictionary(dest,a.ptr->dictionarySize);
    st32(len,W(n));return rc;
}
struct Progress {
    ICompressProgress api{report};
    Cpu* cpu{};
    W addr{},fn{};
    bool init(Cpu* c,W p) {cpu=c;addr=p;fn=cb(p);return !p||fn;}
    ICompressProgressPtr get() const { return addr?&api:nullptr; }
    static SRes report(ICompressProgressPtr v,UInt64 in,UInt64 out) {
        auto& p=*reinterpret_cast<const Progress*>(v);
        if(!callback_space(p.cpu))return SZ_ERROR_PROGRESS;
        // PowerPC EABI doublewords start in an odd GPR.
        return SRes(guest_call(p.cpu,p.fn,{p.addr,0,W(in>>32),W(in),W(out>>32),W(out)}));
    }
};
struct Stream {
    static constexpr W chunk=32768;
    Cpu* cpu{};
    W scratch{},addr{},fn{};
    bool init(Cpu* c,W p,W area) {
        cpu=c;addr=p;scratch=area;fn=cb(p);return fn&&!overlaps(p,4,area,chunk+4);
    }
};
struct Input {
    ISeqInStream api{read};
    Stream s;
    static SRes read(ISeqInStreamPtr v,void* buf,size_t* n) {
        const auto& s=reinterpret_cast<const Input*>(v)->s;
        const W cap=W(std::min<size_t>(*n,Stream::chunk));
        *n=0;
        if(!cap)return SZ_OK;
        if(!callback_space(s.cpu))return SZ_ERROR_READ;
        st32(s.scratch,cap);
        auto rc=guest_call(s.cpu,s.fn,{s.addr,s.scratch+4,s.scratch});
        if(rc)return SRes(rc);
        const W actual=ld32(s.scratch);
        if(actual>cap)return SZ_ERROR_READ;
        std::memcpy(buf,mem::ptr(s.scratch+4),actual);
        *n=actual;return SZ_OK;
    }
};
struct Output {
    ISeqOutStream api{write};
    Stream s;
    static size_t write(ISeqOutStreamPtr v,const void* buf,size_t n) {
        const auto& s=reinterpret_cast<const Output*>(v)->s;
        size_t used=0;
        while(used<n) {
            if(!callback_space(s.cpu))return used;
            W piece=W(std::min<size_t>(n-used,Stream::chunk));
            std::memcpy(mem::ptr(s.scratch+4),static_cast<const Byte*>(buf)+used,piece);
            W result=guest_call(s.cpu,s.fn,{s.addr,s.scratch+4,piece});
            if(result!=piece)return used+(result<piece?result:0);
            used+=piece;
        }
        return used;
    }
};
static W stream(Cpu* c,bool two) {
    Access a(arg(c,0),two);
    if(!a.ptr)return bad;
    auto& e=*a.ptr;
    Allocator small=e.alloc,big=e.big;
    if(!two&&(!small.bind(arg(c,4))||!big.bind(arg(c,5))))return bad;
    Progress progress;
    if(!progress.init(c,arg(c,3)))return bad;
    const W writer=arg(c,1),reader=arg(c,2);
    W area=big.take(c,Stream::chunk+4);
    if(!area)return SZ_ERROR_MEM;
    Input in;Output out;
    W rc=bad;
    if(!overlaps(area,Stream::chunk+4,e.token,16) && in.s.init(c,reader,area) && out.s.init(c,writer,area))
        rc=two?Lzma2Enc_Encode2(e.two,&out.api,nullptr,nullptr,&in.api,nullptr,0,progress.get()):
               LzmaEnc_Encode(e.one,&out.api,&in.api,progress.get(),&e.work.api,&e.work.api);
    big.give(c,area);
    return rc;
}
static bool buffers(W dst,W dn,W src,W n) {
    if(!word(dn)||!writable(dst,std::max(ld32(dn),1u))||!cafe_sync::mapped(src,std::max(n,1u)))return false;
    return !overlaps(dst,ld32(dn),src,n)&&!overlaps(dst,ld32(dn),dn,4)&&!overlaps(dn,4,src,n);
}
static W memory(Cpu* c) {
    W dst=arg(c,1),dn=arg(c,2),src=arg(c,3),n=arg(c,4),end=arg(c,5);
    Allocator small,big;
    Progress p;
    if(!stack(c,1)||!buffers(dst,dn,src,n)||!p.init(c,arg(c,6))||
       !small.bind(arg(c,7))||!big.bind(extra(c,0)))return bad;
    Access a(arg(c,0),false);
    if(!a.ptr)return bad;
    auto& e=*a.ptr;
    size_t size=ld32(dn);
    W rc=LzmaEnc_MemEncode(e.one,mem::ptr(dst),&size,mem::ptr(src),n,end!=0,p.get(),&e.work.api,&e.work.api);
    st32(dn,W(size));return rc;
}
static W single(Cpu* c,bool simple) {
    W dst=arg(c,0),dn=arg(c,1),src=arg(c,2),n=arg(c,3),out=arg(c,simple?4:5),pn=arg(c,simple?5:6);
    if(!stack(c,simple?5:3)||!buffers(dst,dn,src,n)||!word(pn)||ld32(pn)<5||!writable(out,5)||
       overlaps(out,5,pn,4)||overlaps(out,5,dst,ld32(dn))||overlaps(out,5,src,n)||overlaps(out,5,dn,4)||
       overlaps(pn,4,dn,4)||overlaps(pn,4,src,n)||overlaps(pn,4,dst,ld32(dn)))return bad;
    Progress progress;
    CLzmaEncProps props;
    if(simple) {
        props=settings(0,false).lzmaProps;
        props.level=int32_t(arg(c,6));props.dictSize=dictionary(props.level,arg(c,7));
        props.lc=int32_t(extra(c,0));props.lp=int32_t(extra(c,1));props.pb=int32_t(extra(c,2));
        props.fb=int32_t(extra(c,3));
    }else{
        W p=arg(c,4);
        Allocator small,big;
        if((p&3)||!cafe_sync::mapped(p,48)||!progress.init(c,extra(c,0))||
           !small.bind(extra(c,1))||!big.bind(extra(c,2)))return bad;
        props=settings(p,false).lzmaProps;
    }
    if(!valid(props))return bad;
    size_t size=ld32(dn),pnative=ld32(pn);
    Work work;
    W rc=LzmaEncode(mem::ptr(dst),&size,mem::ptr(src),n,&props,mem::ptr(out),&pnative,
        !simple&&arg(c,7),progress.get(),&work.api,&work.api);
    if(!rc)guest_dictionary(out,props.dictSize);
    st32(pn,W(pnative));st32(dn,W(size));return rc;
}
}
#include "lzma_finder.inc"
HLE(lzma920,LzmaCompress){ret(c,cafe_encode::single(c,true));}
HLE(lzma920,LzmaEncode){ret(c,cafe_encode::single(c,false));}
HLE(lzma920,LzmaEnc_Create){ret(c,cafe_encode::create(c,false));}
HLE(lzma920,Lzma2Enc_Create){ret(c,cafe_encode::create(c,true));}
HLE(lzma920,LzmaEnc_Destroy){cafe_encode::destroy(c,false);}
HLE(lzma920,Lzma2Enc_Destroy){cafe_encode::destroy(c,true);}
HLE(lzma920,LzmaEnc_SetProps){ret(c,cafe_encode::set(c,false));}
HLE(lzma920,Lzma2Enc_SetProps){ret(c,cafe_encode::set(c,true));}
HLE(lzma920,LzmaEnc_WriteProperties){ret(c,cafe_encode::write(c,false));}
HLE(lzma920,Lzma2Enc_WriteProperties){ret(c,cafe_encode::write(c,true));}
HLE(lzma920,LzmaEnc_Encode){ret(c,cafe_encode::stream(c,false));}
HLE(lzma920,Lzma2Enc_Encode){ret(c,cafe_encode::stream(c,true));}
HLE(lzma920,LzmaEnc_MemEncode){ret(c,cafe_encode::memory(c));}
