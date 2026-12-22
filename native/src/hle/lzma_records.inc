// SPDX-License-Identifier: MPL-2.0
// Guest layout references: LZMA SDK 9.20, C/{LzmaEnc,Lzma2Enc,LzmaDec,LzFind}.h.
// All guest pointers and size_t fields are 32-bit. Stream fields remain LE.
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
namespace cafe_lz {
using Word=uint32_t;
constexpr Word bad=5,unsupported=4;
static bool writable(Word p,Word n){
    return cafe_sync::mapped(p,n) &&
        ((p>=mem::kMem2Start&&p<mem::kRuntimeEnd)||p>=mem::kFgBucket);
}
static bool record(Word p,Word n){return !(p&3)&&writable(p,n);}
struct Props {
    Word lc{},lp{},pb{},dictionary{};
    Word parse(Word p,Word size){
        if(size<5)return unsupported;
        if(!cafe_sync::mapped(p,5))return bad;
        unsigned v=ld8(p);
        if(v>=225)return unsupported;
        lc=v%9;lp=v/9%5;pb=v/45;
        dictionary=0;
        for(unsigned i=0;i<4;i++)dictionary|=Word(ld8(p+1+i))<<(8*i);
        dictionary=std::max(4096u,dictionary);
        return 0;
    }
};
static void init(Word p,bool two){
    if(!record(p,two?60:48))return;
    std::memset(mem::ptr(p),255,two?60:48);
    st32(p,5);st32(p+4,0);st32(p+36,0);st32(p+40,0);
    if(two)st32(p+48,0);
}
static Word dictionary(Word p){
    Word level=ld32(p),size=ld32(p+4);
    if(size)return size;
    if(level>0x7fffffffu)level=5;
    return level<=5?1u<<(14+level*2):level==6?1u<<25:1u<<26;
}
static void normalize(Word p,bool two){
    if(!record(p,two?60:48))return;
    auto field=[&](unsigned off,Word fallback){
        Word val=ld32(p+off);
        if(val>0x7fffffffu)st32(p+off,val=fallback);
        return val;
    };
    Word level=field(0,5),size=dictionary(p);
    st32(p+4,size);field(8,3);field(12,0);field(16,2);
    Word algo=field(20,level>=5),length=field(24,level<7?32:64),tree=field(28,algo!=0);
    field(32,4);
    if(!ld32(p+36))st32(p+36,(16+length/2)>>(tree?0:1));
    // The local codec runs on the calling thread.
    if(two){
        int32_t blocks=int32_t(ld32(p+52)),total=int32_t(ld32(p+56)),threads=int32_t(ld32(p+44));
        Word n=threads<0?1u:Word(threads);
        if(total<=0)st32(p+56,n);
        else if(blocks<=0){
            if(n>Word(total))st32(p+44,1);
        }else if(threads<=0)st32(p+44,Word(total));
        else st32(p+56,n);
        st32(p+52,1);
        if(!ld32(p+48))st32(p+48,std::max(size,Word(std::clamp<uint64_t>(uint64_t(size)*4,1<<20,1<<28))));
    }
    field(44,1);
}
static bool finder(Word p){return record(p,112+256*4);}
}
HLE(lzma920, LzmaProps_Decode){
    auto p=arg(c,0);
    if(!cafe_lz::record(p,16)){ret(c,cafe_lz::bad);return;}
    cafe_lz::Props info;
    auto rc=info.parse(arg(c,1),arg(c,2));
    if(!rc){st32(p,info.lc);st32(p+4,info.lp);st32(p+8,info.pb);st32(p+12,info.dictionary);}
    ret(c,rc);
}
HLE(lzma920, LzmaEncProps_Init){cafe_lz::init(arg(c,0),false);}
HLE(lzma920, Lzma2EncProps_Init){cafe_lz::init(arg(c,0),true);}
HLE(lzma920, LzmaEncProps_Normalize){cafe_lz::normalize(arg(c,0),false);}
HLE(lzma920, Lzma2EncProps_Normalize){cafe_lz::normalize(arg(c,0),true);}
HLE(lzma920, LzmaEncProps_GetDictSize){
    auto p=arg(c,0);
    ret(c,!(p&3)&&cafe_sync::mapped(p,48)?cafe_lz::dictionary(p):0);
}
HLE(lzma920, MatchFinder_Normalize3){
    auto sub=arg(c,0),p=arg(c,1),n=arg(c,2);
    if(n>UINT32_MAX/4||!cafe_lz::record(p,n*4))return;
    for(uint32_t i=0;i<n;++i,p+=4){auto v=ld32(p);st32(p,v>sub?v-sub:0);}
}
HLE(lzma920, MatchFinder_ReduceOffsets){
    auto p=arg(c,0),sub=arg(c,1);
    if(cafe_lz::finder(p))for(unsigned i=4;i<=12;i+=4)st32(p+i,ld32(p+i)-sub);
}
HLE(lzma920, MatchFinder_GetPointerToCurrentPos){
    auto p=arg(c,0);
    ret(c,!(p&3)&&cafe_sync::mapped(p,4)?ld32(p):0);
}
HLE(lzma920, MatchFinder_NeedMove){
    auto p=arg(c,0);
    if(!cafe_lz::finder(p)||ld32(p+76)){ret(c,0);return;}
    auto base=ld32(p+48),pos=ld32(p),len=ld32(p+60);
    ret(c,pos>=base&&pos-base<=len&&len-(pos-base)<=ld32(p+68));
}
HLE(lzma920, MatchFinder_MoveBlock){
    auto p=arg(c,0);
    if(!cafe_lz::finder(p)||ld32(p+76))return;
    auto base=ld32(p+48),pos=ld32(p),len=ld32(p+60),keep=ld32(p+64);
    auto at=ld32(p+4),end=ld32(p+12);
    if(end<at||pos<base||keep>pos-base||pos-base>len||end-at>len-(pos-base)||
       !cafe_lz::writable(base,len))return;
    std::memmove(mem::ptr(base),mem::ptr(pos-keep),keep+(end-at));
    st32(p,base+keep);
}
HLE(lzma920, MatchFinder_Construct){
    auto p=arg(c,0);if(!cafe_lz::finder(p))return;
    st32(p+32,0);st32(p+44,32);st32(p+48,0);st32(p+72,4);
    st32(p+76,0);st32(p+84,1);st32(p+88,0);
    // Populate the standard CRC-32 lookup table used for string matching.
    for(unsigned i=0;i<256;++i){
        uint32_t v=i;
        for(int bit=0;bit<8;++bit)v=(v>>1)^((v&1)?0xedb88320u:0);
        st32(p+112+i*4,v);
    }
}
