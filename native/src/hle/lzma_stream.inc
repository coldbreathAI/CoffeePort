// SPDX-License-Identifier: MPL-2.0
// SDK 9.20 records remain big endian. Native pointers never leave the bridge.
#include <array>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include "lzma_sdk/LzmaDec.c"
#include "lzma_sdk/Lzma2Dec.c"
#include "lzma_model.inc"

namespace cafe_stream {
using namespace cafe_lz;
constexpr Word limit = mem::kMem2End-mem::kMem2Start;
static void* reserve(ISzAllocPtr, size_t n) {
    return n && n <= (8u << 20) ? std::malloc(n) : nullptr;
}
static void release(ISzAllocPtr, void* p) { std::free(p); }
static const ISzAlloc heap{reserve,release};
static bool callback_frame(const Cpu* c){
    const auto sp=c->r[1];
    return sp>=64&&!(sp&3)&&writable(sp-64,64);
}
struct Range { Word addr, size; };
static bool disjoint(std::initializer_list<Range> ranges) {
    for(auto i=ranges.begin();i!=ranges.end();++i)
        for(auto j=i+1;j!=ranges.end();++j)
            if(i->size && j->size && i->addr<uint64_t(j->addr)+j->size &&
               j->addr<uint64_t(i->addr)+i->size)return false;
    return true;
}
static Word single(Cpu* c,bool two) {
    const auto dst=arg(c,0),dn=arg(c,1),src=arg(c,2),sn=arg(c,3),props=arg(c,4);
    const auto finish=arg(c,two?5:6),status=arg(c,two?6:7);
    if(finish>1 || !record(sn,4)||!record(dn,4)||!record(status,4))return bad;
    const auto sp=c->r[1];
    if(!two&&((sp&3)||!cafe_sync::mapped(sp,12)))return bad;
    const Word alloc=two?arg(c,7):ld32(sp+8);
    if(alloc&&!callback_frame(c))return bad;
    SizeT in=ld32(sn),out=ld32(dn);
    if(!writable(dst,Word(out?out:1))||!cafe_sync::mapped(src,Word(in?in:1))||
       !disjoint({{src,Word(in)},{dst,Word(out)},{dn,4},{sn,4},{status,4}}))return bad;
    Word model=4;
    if(!two && arg(c,5)>=5 && !cafe_sync::mapped(props,5))return bad;
    auto fail=[&](Word rc){st32(sn,0);st32(dn,0);st32(status,0);return rc;};
    if(!two&&in<5)return fail(SZ_ERROR_INPUT_EOF);
    if(two ? props>40 : (arg(c,5)<5||ld8(props)>=225))return fail(unsupported);
    if(!two)model=ld8(props)%9+(ld8(props)/9)%5;
    const Word bytes=2*(1846u+(768u<<model));
    Word scratch=0,drop=0;
    Byte copy[5]{};
    if(!two)std::memcpy(copy,mem::ptr(props),5);
    if(alloc) {
        if((alloc&3)||!cafe_sync::mapped(alloc,8))return bad;
        auto get=ld32(alloc);drop=ld32(alloc+4);
        if(!get||!drop||(drop&3)||(get&3)||!dispatch::lookup(get)||!dispatch::lookup(drop))return bad;
        scratch=guest_call(c,get,{alloc,bytes});
        if(!scratch)return fail(SZ_ERROR_MEM);
        if(!record(scratch,bytes)||!disjoint({{src,Word(in)},{dst,Word(out)},{dn,4},{sn,4},
                                             {status,4},{alloc,8},{scratch,bytes}})){
            guest_call(c,drop,{alloc,scratch});return bad;
        }
    }
    ELzmaStatus result=LZMA_STATUS_NOT_SPECIFIED;
    auto mode=static_cast<ELzmaFinishMode>(finish);
    int rc=two?Lzma2Decode(mem::ptr(dst),&out,mem::ptr(src),&in,Byte(props),mode,&result,&heap):
        LzmaDecode(mem::ptr(dst),&out,mem::ptr(src),&in,copy,5,mode,&result,&heap);
    if(scratch)guest_call(c,drop,{alloc,scratch});
    st32(sn,Word(in));st32(dn,Word(out));st32(status,Word(result));
    return Word(rc);
}
struct Decoder {
    CLzma2Dec value{};
    Word address{}, capacity{}, probs{}, probBytes{}, alloc{}, fnFree{}, cursor{};
    bool two{}, ready{}, owned{};
    std::array<Byte,140> snapshot{};
    bool matches(Word g) const {
        return !std::memcmp(snapshot.data(),mem::ptr(g),16) &&
            !std::memcmp(snapshot.data()+28,mem::ptr(g+28),size()-28);
    }
    ~Decoder() { LzmaDec_FreeProbs(&value.decoder,&heap); }
    Word size() const { return two?140:112; }
    void mirror(Word g) {
        const auto& d=value.decoder;
        st32(g,d.prop.lc);st32(g+4,d.prop.lp);st32(g+8,d.prop.pb);st32(g+12,d.prop.dicSize);
        st32(g+16,probs);st32(g+20,address);st32(g+24,cursor);
        if(ready)export_model(probs,d);
        st32(g+28,d.range);st32(g+32,d.code);st32(g+36,Word(d.dicPos));st32(g+40,capacity);
        st32(g+44,d.processedPos);st32(g+48,d.checkDicSize);st32(g+52,d.state);
        for(unsigned k=0;k<4;++k)st32(g+56+k*4,d.reps[k]);
        const bool resetting=d.remainLen==kMatchSpecLenStart+1||d.remainLen==kMatchSpecLenStart+2;
        st32(g+72,resetting?0:d.remainLen);st32(g+76,resetting);
        st32(g+80,d.remainLen==kMatchSpecLenStart+2);st32(g+84,probBytes/2);st32(g+88,d.tempBufSize);
        std::memcpy(mem::ptr(g+92),d.tempBuf,20);
        if(two){
            st32(g+112,value.packSize);st32(g+116,value.unpackSize);st32(g+120,value.state);
            st8(g+124,value.control);st32(g+128,value.needInitLevel>=0xe0);
            st32(g+132,value.needInitLevel>=0xc0);st32(g+136,value.needInitLevel>=0xc0);
        }
        std::memcpy(snapshot.data(),mem::ptr(g),size());
    }
};
static std::mutex guard;
static std::unordered_map<Word,std::unique_ptr<Decoder>> active;
static void give_back(Cpu* c,Decoder& d,bool dict){
    // No interpreter call under the registry lock. Use only the allocator
    // and addresses retained at allocation time, even if a guest edits its record.
    if(d.probs)guest_call(c,d.fnFree,{d.alloc,d.probs});
    if(dict&&d.owned&&d.address)guest_call(c,d.fnFree,{d.alloc,d.address});
}
static Word allocate(Cpu* c,bool two,bool full){
    if(!callback_frame(c))return bad;
    const Word g=arg(c,0),prop=arg(c,1),alloc=arg(c,two?2:3),size=two?140:112;
    if(!record(g,size)||!cafe_sync::mapped(alloc,8)||(alloc&3)||
       !disjoint({{g,size},{alloc,8}}))return bad;
    if(two ? prop>40 : arg(c,2)<5)return unsupported;
    if(!two&&!cafe_sync::mapped(prop,5))return bad;
    const auto fn=ld32(alloc),drop=ld32(alloc+4);
    if(!fn||!drop||(fn&3)||(drop&3)||!dispatch::lookup(fn)||!dispatch::lookup(drop))return bad;
    std::unique_ptr<Decoder> state(new(std::nothrow) Decoder());
    if(!state)return SZ_ERROR_MEM;
    auto& d=*state;
    d.alloc=alloc;d.fnFree=drop;d.two=two;d.owned=full;
    auto& raw=d.value.decoder;
    int rc=two?Lzma2Dec_AllocateProbs(&d.value,Byte(prop),&heap):
        LzmaDec_AllocateProbs(&raw,mem::ptr(prop),5,&heap);
    if(rc)return Word(rc);
    std::fill_n(raw.probs,raw.numProbs,1024);
    d.probBytes=2*(1846u+(768u<<(raw.prop.lc+raw.prop.lp)));
    if(full&&raw.prop.dicSize>limit)return SZ_ERROR_MEM;
    if(!full){d.address=ld32(g+20);d.capacity=ld32(g+40);}
    {
        std::lock_guard lock(guard);
        if(active.size()>=32&&!active.count(g))return SZ_ERROR_MEM;
        const auto it=active.find(g);
        if(it!=active.end()) {
            auto& prev=*it->second;
            if(prev.owned&&!full){
                if(prev.alloc!=alloc||prev.fnFree!=drop||prev.address!=d.address||prev.capacity!=d.capacity)return bad;
                d.owned=true;
            }
            if(prev.alloc==alloc&&prev.fnFree==drop&&prev.owned==d.owned&&prev.probs&&
               prev.probBytes==d.probBytes&&(!full||prev.capacity==raw.prop.dicSize)){
                if(full){d.address=prev.address;d.capacity=prev.capacity;}
                d.probs=prev.probs;
                it->second=std::move(state);
                d.mirror(g);
                return 0;
            }
        }
    }
    d.probs=guest_call(c,fn,{alloc,d.probBytes});
    if(!d.probs)return SZ_ERROR_MEM;
    if(!record(d.probs,d.probBytes)||!disjoint({{d.probs,d.probBytes},{g,size},{alloc,8},
            {d.address,d.owned&&!full?d.capacity:0}})){
        give_back(c,d,false);return bad;
    }
    if(full){
        d.capacity=raw.prop.dicSize;
        d.address=guest_call(c,fn,{alloc,d.capacity});
        if(!d.address){give_back(c,d,false);return SZ_ERROR_MEM;}
        if(!writable(d.address,d.capacity)||
           !disjoint({{d.address,d.capacity},{d.probs,d.probBytes},{g,size},{alloc,8}})){
            give_back(c,d,d.address!=d.probs);return bad;
        }
    }
    std::unique_ptr<Decoder> old;
    {
        std::lock_guard lock(guard);
        const auto it=active.find(g);
        const bool keepDictionary=!full&&d.owned;
        // Never take a dictionary another allocator installed while the
        // guest was running. In particular, do not insert an empty entry.
        const bool existing=it!=active.end();
        if((existing||active.size()<32)&&(!keepDictionary||
            (existing&&it->second->owned&&it->second->address==d.address&&
             it->second->capacity==d.capacity&&it->second->alloc==alloc))){
            auto& target=active[g];
            if(keepDictionary)target->owned=false;
            old=std::move(target);
            target=std::move(state);
            target->mirror(g);
        }
    }
    if(state){give_back(c,d,full);return SZ_ERROR_MEM;}
    if(old)give_back(c,*old,true);
    return 0;
}
// Only an exact copy may relocate an allocation. Do not recover ownership
// from guest pointers alone. Callers hold guard until all writes are done.
static auto locate(Word g, int kind) {
    auto hit=active.find(g);
    if(hit!=active.end()||!record(g,112))return hit;
    for(auto it=active.begin();it!=active.end();++it){
        const auto& d=*it->second;
        if((kind>=0&&kind!=int(d.two))||(!d.probs&&!d.owned)||
           !record(g,d.size())||ld32(g+16)!=d.probs||ld32(g+20)!=d.address||
           ld32(g+40)!=d.capacity||!d.matches(g)||
           !disjoint({{g,d.size()},{d.alloc,8},{d.address,d.capacity},
                      {d.probs,d.probs?d.probBytes:0}}))continue;
        auto node=active.extract(it);
        node.key()=g;
        return active.insert(std::move(node)).position;
    }
    return hit;
}
static void init(Word g,bool two){
    std::lock_guard lock(guard);
    const auto it=locate(g,int(two));
    if(it==active.end()||two!=it->second->two)return;
    auto& d=*it->second;
    if(!d.probs)return;
    if(!d.owned){d.address=ld32(g+20);d.capacity=ld32(g+40);}
    d.cursor=0;
    auto& raw=d.value.decoder;
    std::fill_n(raw.probs,raw.numProbs,1024);
    std::memset(raw.tempBuf,0,sizeof(raw.tempBuf));
    if(two)Lzma2Dec_Init(&d.value);else LzmaDec_Init(&raw);
    d.ready=true;
    d.mirror(g);
}
static void close(Cpu* c,bool dict){
    if(!callback_frame(c))return;
    const auto g=arg(c,0);
    std::unique_ptr<Decoder> saved;
    {
        std::lock_guard lock(guard);
        auto it=locate(g,-1);
        if(it==active.end())return;
        if(!dict&&it->second->owned){
            auto& d=*it->second;
            saved.reset(new(std::nothrow) Decoder());
            if(!saved)return;
            saved->probs=d.probs;saved->alloc=d.alloc;saved->fnFree=d.fnFree;
            if(!d.probs)return;
            d.probs=0;d.ready=false;
            LzmaDec_FreeProbs(&d.value.decoder,&heap);
        }else{
            saved=std::move(it->second);
            active.erase(it);
        }
        st32(g+16,0);
        if(dict)st32(g+20,0);
    }
    give_back(c,*saved,dict);
}
// Locate the decoder without changing it. The source supplies the stream
// state, the target (if present) owns the destination's allocations.
struct DecoderMatch {
    Decoder* source;
    Decoder* target;
    Word key;
    Decoder& commit(Word g) const {
        if(!target){
            auto node=active.extract(key);
            node.key()=g;
            active.insert(std::move(node));
            return *source;
        }
        if(target!=source){
            auto& d=target->value.decoder;
            auto* probs=d.probs;
            target->value=source->value;
            d.probs=probs;d.probs_1664=probs+1664;
            std::copy_n(source->value.decoder.probs,d.numProbs,probs);
            target->ready=true;
            target->cursor=source->cursor;
            target->snapshot=source->snapshot;
        }
        return *target;
    }
};
// Accept a moved record, or an exact copy into another allocated decoder.
// A guest-supplied descriptor cannot create arbitrary native decoder state.
static DecoderMatch resolve(Word g,bool two) {
    if(!record(g,two?140:112))return {};
    auto found=active.find(g);
    auto* dst=found==active.end()?nullptr:found->second.get();
    const auto model=ld32(g+16),address=ld32(g+20),capacity=ld32(g+40);
    if(!model || (dst&&(dst->two!=two || dst->probs!=model)))return {};
    if(dst&&dst->ready&&dst->matches(g))return {dst,dst,g};
    if(dst&&dst->ready&&!std::memcmp(dst->snapshot.data(),mem::ptr(g),16)&&
       !std::memcmp(dst->snapshot.data()+28,mem::ptr(g+28),8)){
        // Changing the dictionary before the first byte, or wrapping a full
        // window, is allowed by the low-level DecodeToDic API.
        if(!dst->owned&&!dst->value.decoder.processedPos&&!dst->value.decoder.dicPos &&
           !std::memcmp(dst->snapshot.data()+44,mem::ptr(g+44),dst->size()-44))return {dst,dst,g};
        if(!ld32(g+36)&&dst->value.decoder.dicPos==dst->capacity&&
           !std::memcmp(dst->snapshot.data()+40,mem::ptr(g+40),dst->size()-40))return {dst,dst,g};
    }
    for(auto it=active.begin();it!=active.end();++it){
        auto& src=*it->second;
        if(&src==dst||src.two!=two||!src.ready||!src.matches(g)||!src.probs||
           src.capacity!=capacity||!capacity||!writable(address,capacity)||!writable(src.address,capacity))continue;
        if(!dst){
            if(src.probs!=model||src.address!=address)continue;
            return {&src,nullptr,it->first};
        }
        if(dst->probBytes!=src.probBytes || (dst->owned&&(dst->address!=address||dst->capacity!=capacity)) ||
           !disjoint({{model,dst->probBytes},{address,capacity},{g,dst->size()},
                      {src.probs,src.probBytes},{src.address,src.capacity},{it->first,src.size()}}))continue;
        if(std::memcmp(mem::ptr(model),mem::ptr(src.probs),src.probBytes) ||
           std::memcmp(mem::ptr(address),mem::ptr(src.address),capacity))continue;
        const auto& d=dst->value.decoder;
        if(!d.probs||d.numProbs!=src.value.decoder.numProbs)continue;
        return {&src,dst,it->first};
    }
    return {};
}
static Word feed(Cpu* c,bool two,bool toBuf) {
    const auto g=arg(c,0),dst=arg(c,1),dn=toBuf?arg(c,2):0;
    const auto src=arg(c,toBuf?3:2),sn=arg(c,toBuf?4:3);
    const auto finish=arg(c,toBuf?5:4),status=arg(c,toBuf?6:5);
    if(finish>1 || !record(sn,4)||!record(status,4)||(toBuf&&!record(dn,4)))return bad;
    SizeT in=ld32(sn),out=toBuf?ld32(dn):dst;
    if(!cafe_sync::mapped(src,Word(in?in:1))||(toBuf&&!writable(dst,Word(out?out:1))))return bad;
    std::lock_guard lock(guard);
    const auto match=resolve(g,two);
    if(!match.source)return bad;
    const auto& owner=match.target?*match.target:*match.source;
    const auto& pending=match.source->value.decoder;
    const auto pos=ld32(g+36),address=ld32(g+20),capacity=ld32(g+40);
    const bool fixed=owner.owned||(match.source==match.target&&(pending.processedPos||pending.dicPos));
    if(!capacity||capacity>limit||!writable(address,capacity)||
       (fixed&&(owner.address!=address||owner.capacity!=capacity))||
       (capacity<pending.prop.dicSize&&(toBuf||pos!=pending.dicPos))||
       (pos!=pending.dicPos && (pos!=0||pending.dicPos!=capacity))||
       (!toBuf&&(out<pos||out>capacity))||
       !disjoint({{g,owner.size()},{address,capacity},{src,Word(in)},
                  {toBuf?dst:0u,toBuf?Word(out):0u},{dn,toBuf?4u:0u},{sn,4},{status,4},
                  {owner.probs,owner.probBytes},{owner.alloc,8}}))return bad;
    // A rejected feed must neither move the original registry entry nor
    // overwrite an existing decoder's stream state or dictionary binding.
    auto& d=match.commit(g);
    d.address=address;d.capacity=capacity;
    auto& raw=d.value.decoder;
    raw.dic=mem::ptr(d.address);raw.dicBufSize=d.capacity;raw.dicPos=pos;
    ELzmaStatus result=LZMA_STATUS_NOT_SPECIFIED;
    auto mode=static_cast<ELzmaFinishMode>(finish);
    int rc=toBuf?(two?Lzma2Dec_DecodeToBuf(&d.value,mem::ptr(dst),&out,mem::ptr(src),&in,mode,&result):
                      LzmaDec_DecodeToBuf(&raw,mem::ptr(dst),&out,mem::ptr(src),&in,mode,&result)):
                 (two?Lzma2Dec_DecodeToDic(&d.value,out,mem::ptr(src),&in,mode,&result):
                      LzmaDec_DecodeToDic(&raw,out,mem::ptr(src),&in,mode,&result));
    const auto buffered=reinterpret_cast<uintptr_t>(raw.buf);
    const auto temp=reinterpret_cast<uintptr_t>(raw.tempBuf);
    const auto input=reinterpret_cast<uintptr_t>(mem::ptr(src));
    if(buffered>=temp&&buffered-temp<=sizeof(raw.tempBuf))d.cursor=g+92+Word(buffered-temp);
    else if(buffered>=input&&buffered-input<=in)d.cursor=src+Word(buffered-input);
    else d.cursor=0;
    raw.buf=nullptr;
    d.mirror(g);
    if(toBuf)st32(dn,Word(out));
    st32(sn,Word(in));st32(status,Word(result));
    if(rc)d.ready=false;
    return Word(rc);
}
}
HLE(lzma920, LzmaDecode) { ret(c,cafe_stream::single(c,false)); }
HLE(lzma920, Lzma2Decode) { ret(c,cafe_stream::single(c,true)); }
HLE(lzma920, LzmaDec_Allocate) { ret(c,cafe_stream::allocate(c,false,true)); }
HLE(lzma920, Lzma2Dec_Allocate) { ret(c,cafe_stream::allocate(c,true,true)); }
HLE(lzma920, LzmaDec_AllocateProbs) { ret(c,cafe_stream::allocate(c,false,false)); }
HLE(lzma920, Lzma2Dec_AllocateProbs) { ret(c,cafe_stream::allocate(c,true,false)); }
HLE(lzma920, LzmaDec_Init) { cafe_stream::init(arg(c,0),false); }
HLE(lzma920, Lzma2Dec_Init) { cafe_stream::init(arg(c,0),true); }
HLE(lzma920, LzmaDec_FreeProbs) { cafe_stream::close(c,false); }
HLE(lzma920, LzmaDec_Free) { cafe_stream::close(c,true); }
HLE(lzma920, LzmaDec_DecodeToBuf) { ret(c,cafe_stream::feed(c,false,true)); }
HLE(lzma920, Lzma2Dec_DecodeToBuf) { ret(c,cafe_stream::feed(c,true,true)); }
HLE(lzma920, LzmaDec_DecodeToDic) { ret(c,cafe_stream::feed(c,false,false)); }
HLE(lzma920, Lzma2Dec_DecodeToDic) { ret(c,cafe_stream::feed(c,true,false)); }
