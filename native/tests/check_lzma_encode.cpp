// SPDX-License-Identifier: MPL-2.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/lzma_encode.cpp"
#include "../src/hle/lzma_records.inc"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif
HleReg::HleReg(const char* l,const char* n,PpcFunc f):lib(l),name(n),fn(f){}
constexpr uint32_t base=mem::kMem2Start,stack=base+0x1000,props=base+0x100,dn=base+0x200,
    counter=dn+4,model=dn+8,alloc=base+0x300,reader=alloc+16,writer=reader+8,progress=writer+8,
    token=base+0x400,src=base+0x2000,dst=base+0x30000,bounce=base+0x60000,bytes=0x200000,
    get=0x02001000,drop=get+4,pull=get+8,push=get+12,notify=get+16;
unsigned total=0,pos=0,live=0,calls=0,allocations=0;
static PpcFunc registered[6];
uint32_t dispatch::register_host(PpcFunc fn,const char*){
    static unsigned i=0;
    assert(i<6);registered[i]=fn;return 0x02010000+4*i++;
}
static bool finderMode;
static constexpr uint32_t nodes=base+0x80000,window=base+0x110000;
bool shortWrite=false,badRead=false,cancelProgress=false,oom=false;
std::vector<uint8_t> encoded;
PpcFunc dispatch::lookup(uint32_t fn) {
    return fn>=get&&fn<=notify&&!(fn&3)?+[](Cpu*){std::abort();}:nullptr;
}
uint32_t guest_call(Cpu* cpu,uint32_t fn,std::initializer_list<uint32_t> args){
    assert(cafe_encode::callback_space(cpu));
    st32(cpu->r[1]-0x40,cpu->r[1]);
    std::fill_n(cpu->r+3,8,0xdeadbeefu);
    auto a=args.begin();
    if(fn==get){
        assert(a[0]==alloc);
        ++allocations;
        if(oom)return 0;
        ++live;
        if(finderMode){
            assert(a[1]<=0x100000);
            return a[1]==525153?window:nodes;
        }
        if(a[1]==16)return token;
        assert(a[1]==32772);return bounce;
    }
    if(fn==drop){assert(live&&a[0]==alloc&&(a[1]==token||a[1]==bounce||a[1]==nodes||a[1]==window));--live;return 0;}
    if(fn==pull){
        assert(a[0]==reader);
        if(finderMode)assert(a[1]>=window&&a[1]<window+0x100000&&a[2]==stack-16);
        else assert(a[1]==bounce+4&&a[2]==bounce);
        auto n=std::min({total-pos,ld32(a[2]),113u});
        std::memcpy(mem::ptr(a[1]),mem::ptr(src+pos),n);pos+=n;
        st32(a[2],badRead?99999:n);return 0;
    }
    if(fn==push){
        assert(a[0]==writer&&a[1]==bounce+4&&a[2]<=32768);
        if(shortWrite)return 0;
        auto data=mem::ptr(a[1]);encoded.insert(encoded.end(),data,data+a[2]);return a[2];
    }
    assert(fn==notify&&args.size()==6&&a[0]==progress&&a[1]==0&&a[2]==0&&a[3]<=total);
    ++calls;return cancelProgress;
}
uint32_t call(PpcFunc fn,std::initializer_list<uint32_t> args){
    Cpu c{};c.r[1]=stack;unsigned i=0;
    for(auto val:args){if(i<8)c.r[3+i]=val;else st32(stack+8+4*(i-8),val);++i;}
    fn(&c);return c.r[3];
}
void save(const char* name,bool stream=false){
    FILE* f=std::fopen(name,"wb");assert(f);
    if(stream)assert(std::fwrite(encoded.data(),1,encoded.size(),f)==encoded.size());
    else assert(std::fwrite(mem::ptr(dst),1,ld32(dn),f)==ld32(dn));
    std::fclose(f);
}
static void budget(){
    using Work=cafe_encode::Work;
    Work left,right;
    constexpr size_t charge=64+sizeof(Work::Block),occupied=Work::limit-2*charge;
    assert(!Work::used.load()&&!Work::allocate(&left.api,SIZE_MAX));
    // Simulate other active encoders without allocating half a gigabyte.
    assert(Work::reserve(occupied));
    auto* a=Work::allocate(&left.api,64);
    auto* b=Work::allocate(&right.api,64);
    assert(a&&b&&Work::used.load()==Work::limit&&!Work::allocate(&right.api,1));
    assert(!call(imp_lzma920_LzmaEnc_Create,{alloc})&&!live);
    Work::release(&left.api,a);
    std::array<void*,4> claims{};
    std::array<std::thread,4> workers;
    for(unsigned i=0;i<workers.size();++i)
        workers[i]=std::thread([&,i]{claims[i]=Work::allocate(&left.api,64);});
    for(auto& worker:workers)worker.join();
    assert(std::count_if(claims.begin(),claims.end(),[](void* p){return p!=nullptr;})==1);
    for(auto* p:claims)Work::release(&left.api,p);
    Work::release(&right.api,b);
    Work::give_back(occupied);
    assert(!Work::used.load());
}
static void stack_checks(){
    Cpu cpu{};
    const auto prior=allocations;
    for(auto sp:{0u,base+16,base+68}){
        cpu.r[1]=sp;cpu.r[3]=alloc;
        imp_lzma920_LzmaEnc_Create(&cpu);
        assert(!cpu.r[3]&&!live&&allocations==prior);
    }
    cpu.r[1]=base+64;
    assert(cafe_encode::callback_space(&cpu)&&!cafe_encode::callback_space(&cpu,32));
    cpu.r[1]=base+96;
    assert(cafe_encode::callback_space(&cpu,32));
}
static void matchers(){
    constexpr auto state=base+0x600,out=base+0x28000,vt=base+0x500;
    constexpr auto len=12000u;
    finderMode=true;
    total=len;
    for(unsigned i=0;i<total;++i)st8(src+i,uint8_t(i%31));
    for(bool direct:{true,false})for(bool tree:{true,false})for(unsigned width:{2,3,4}){
        call(imp_lzma920_MatchFinder_Construct,{state});
        st32(state+84,tree);st32(state+72,width);
        if(direct){st32(state+48,src);st32(state+76,1);st32(state+80,len);}
        else st32(state+52,reader);
        pos=0;
        assert(call(imp_lzma920_MatchFinder_Create,{state,512,0,64,0,alloc}));
        assert(live==(direct?1u:2u));
        const auto prior=allocations;
        oom=true;
        assert(call(imp_lzma920_MatchFinder_Create,{state,512,0,64,0,alloc}));
        assert(call(imp_lzma920_MatchFinder_Create,{state,512,0,63,1,alloc}));
        assert(ld32(state+28)==63);
        assert(call(imp_lzma920_MatchFinder_Create,{state,512,0,64,0,alloc}));
        assert(allocations==prior);
        assert(!call(imp_lzma920_MatchFinder_Create,{state,2048,0,64,0,alloc}));
        oom=false;
        Cpu lowStack{};
        lowStack.r[1]=base+16;lowStack.r[3]=state;lowStack.r[4]=alloc;
        imp_lzma920_MatchFinder_Free(&lowStack);
        assert(ld32(state+24)==513&&ld32(state+32)==nodes&&ld32(state+48)==(direct?src:window));
        assert(live==(direct?1u:2u));
        if(!direct){
            lowStack.r[1]=base+64;lowStack.r[3]=state;
            st32(base+48,0xdeadbeef);
            imp_lzma920_MatchFinder_Init(&lowStack);
            assert(ld32(state+108)==SZ_ERROR_READ&&!pos&&ld32(base+48)==0xdeadbeef);
        }
        call(imp_lzma920_MatchFinder_Init,{state});
        call(imp_lzma920_MatchFinder_ReadIfRequired,{state});
        assert(ld32(state+4)==513&&ld32(state+16)==64&&!ld32(state+108));
        call(imp_lzma920_MatchFinder_CreateVTable,{state,vt});
        for(unsigned j=0;j<6;++j)assert(ld32(vt+4*j)==0x02010000+4*j);
        assert(call(registered[2],{state})>=64);
        assert(call(registered[3],{state})==(direct?src:window));
        assert(call(registered[1],{state,1})==1);
        auto jump=width==3?(tree?imp_lzma920_Bt3Zip_MatchFinder_Skip:imp_lzma920_Hc3Zip_MatchFinder_Skip):registered[5];
        auto run=width==3?(tree?imp_lzma920_Bt3Zip_MatchFinder_GetMatches:imp_lzma920_Hc3Zip_MatchFinder_GetMatches):registered[4];
        call(jump,{state,31});
        assert(call(run,{state,out})==2&&ld32(out)==64&&ld32(out+4)==30);
        assert(call(registered[1],{state,~0u})==0);
        call(jump,{state,len-33});
        assert(call(registered[2],{state})==1);
        assert(!call(run,{state,out})&&!call(registered[2],{state}));
        if(!direct)assert(pos==len);
        call(imp_lzma920_MatchFinder_Free,{state,alloc});
        call(imp_lzma920_MatchFinder_Free,{state,alloc});
        assert(!live&&!ld32(state+32));
    }
    std::memset(mem::ptr(nodes),0,1024);
    st32(stack+8,out);st32(stack+12,1);
    auto end=call(imp_lzma920_GetMatchesSpec1,{40,70,101,src+31,nodes,3,65,32});
    assert(end==out+8&&ld32(out)==40&&ld32(out+4)==30);
    assert(!call(imp_lzma920_GetMatchesSpec1,{40,70,101,src+31,nodes,65,65,32}));
    assert(!call(imp_lzma920_MatchFinder_Create,{state,0,0,64,0,alloc}));
    assert(!call(imp_lzma920_MatchFinder_Create,{state,512,0,64,0,1}));
}
int main(){
#ifdef _WIN32
    assert(VirtualAlloc(mem::ptr(base),bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==mem::ptr(base));
#else
    assert(mmap(mem::ptr(base),bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)==mem::ptr(base));
#endif
    FILE* f=std::fopen("input.bin","rb");assert(f);
    total=unsigned(std::fread(mem::ptr(src),1,165000,f));std::fclose(f);
    assert(total>140000);
    st32(alloc,get);st32(alloc+4,drop);st32(reader,pull);st32(writer,push);st32(progress,notify);
    budget();
    stack_checks();
    for(unsigned i=0;i<60;i+=4)st32(props+i,~0u);
    st32(props,1);st32(props+4,65536);st32(props+36,0);st32(props+40,0);st32(props+48,0);
    st32(counter,5);st32(dn,185000);
    assert(!call(imp_lzma920_LzmaCompress,{dst,dn,src,total,model,counter,1,65536,3,0,2,32,1}));
    assert(ld32(counter)==5&&ld8(model)==93&&ld8(model+3)==1);save("simple.bin");
    auto once=[](){return call(imp_lzma920_LzmaEncode,{dst,dn,src,total,props,model,counter,1,progress,alloc,alloc});};
    st32(dn,0);assert(once()==SZ_ERROR_OUTPUT_EOF);
    st32(dn,185000);assert(!once());save("once.bin");
    assert(!cafe_encode::Work::used.load());
    st32(dn,185000);
    assert(!call(imp_lzma920_LzmaCompress,{dst,dn,src,total,model,counter,1,(4u<<20)+1,3,0,2,32,1}));
    assert(ld8(model+3)==0x60&&ld8(model+4)==0);
    assert(call(imp_lzma920_LzmaCompress,{src,dn,src,total,model,counter,1,65536,3,0,2,32,1})==5);
    assert(!call(imp_lzma920_LzmaEnc_Create,{1}));
    oom=true;assert(!call(imp_lzma920_LzmaEnc_Create,{alloc}));oom=false;
    for(bool two:{false,true}){
        auto handle=call(two?imp_lzma920_Lzma2Enc_Create:imp_lzma920_LzmaEnc_Create,{alloc,alloc});
        assert(handle==token&&live==1);
        auto free=two?imp_lzma920_Lzma2Enc_Destroy:imp_lzma920_LzmaEnc_Destroy;
        Cpu lowStack{};lowStack.r[1]=base+16;lowStack.r[3]=handle;
        free(&lowStack);
        assert(live==1);
        auto set=two?imp_lzma920_Lzma2Enc_SetProps:imp_lzma920_LzmaEnc_SetProps;
        assert(call(set,{handle,0})==5);
        st32(props+8,22);assert(call(set,{handle,props})==5);st32(props+8,3);
        assert(!call(set,{handle,props}));
        // Include non-power-of-two dictionaries above the SDK 25.01 rounding threshold.
        for(unsigned power=12;power<27;++power){
            const auto low=1u<<power,mid=low+(low>>1);
            for(auto bytes:{low,low+1,mid,mid+1}){
                const auto expected=bytes==low?low:(bytes<=mid?mid:low*2);
                st32(props+4,bytes);
                assert(!call(set,{handle,props}));
                if(two){
                    const auto code=call(imp_lzma920_Lzma2Enc_WriteProperties,{handle});
                    assert(code<=30&&((2u+(code&1))<<(11+(code>>1)))==expected);
                }else{
                    st32(counter,8);st8(model+5,0xa6);
                    assert(!call(imp_lzma920_LzmaEnc_WriteProperties,{handle,model,counter}));
                    const auto value=unsigned(ld8(model+1))|(unsigned(ld8(model+2))<<8)|
                        (unsigned(ld8(model+3))<<16)|(unsigned(ld8(model+4))<<24);
                    assert(ld8(model)==93&&value==expected&&ld32(counter)==5&&ld8(model+5)==0xa6);
                }
            }
        }
        st32(props+4,65536);
        assert(!call(set,{handle,props}));
        if(two)assert(call(imp_lzma920_Lzma2Enc_WriteProperties,{handle})==8);
        else{
            st32(counter,4);assert(call(imp_lzma920_LzmaEnc_WriteProperties,{handle,model,counter})==5);
            st32(counter,5);assert(!call(imp_lzma920_LzmaEnc_WriteProperties,{handle,model,counter}));
            assert(ld8(model)==93&&ld8(model+3)==1);
            auto encode=[](){return call(imp_lzma920_LzmaEnc_MemEncode,{token,dst,dn,src,total,1,progress,alloc,alloc});};
            st32(dn,185000);assert(!encode());save("mem.bin");
            st32(dn,185000);cancelProgress=true;assert(encode()==SZ_ERROR_PROGRESS);cancelProgress=false;
        }
        auto stream=[&](){
            pos=0;encoded.clear();return call(two?imp_lzma920_Lzma2Enc_Encode:imp_lzma920_LzmaEnc_Encode,
                {handle,writer,reader,progress,alloc,alloc});
        };
        assert(!stream()&&pos==total&&live==1);save(two?"lzma2.bin":"lzma1.bin",true);
        shortWrite=true;assert(stream()!=0);shortWrite=false;
        badRead=true;assert(stream()!=0);badRead=false;
        assert(!stream()&&live==1);
        call(free,{handle,alloc,alloc});call(free,{handle,alloc,alloc});
        assert(!live&&call(set,{handle,props})==5&&!cafe_encode::Work::used.load());
    }
    assert(calls>0);
    matchers();
}
