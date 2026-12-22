// SPDX-License-Identifier: MPL-2.0
// Use the runtime's real PowerPC registers, argument helpers and big-endian
// stores. Only a small synthetic window at the start of MEM2 is backed here.
#include <cassert>
#include <cstring>
#include "../src/runtime.h"

#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/local_services.cpp"
#define NEXO_GENERIC 1
#include "../src/hle/offline_olv.cpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
extern "C" void imp_coreinit_OSInitEvent(Cpu* c) {
    assert(!arg(c,1) && arg(c,2)==1);
    st32(arg(c,0),0x65566e54);
}
extern "C" void imp_coreinit_OSGetTime(Cpu*) { std::abort(); }
extern "C" void imp_coreinit_OSTicksToCalendarTime(Cpu*) { std::abort(); }
uint32_t mem::runtime_alloc(uint32_t, uint32_t) { std::abort(); }
void mem::write_cstr(uint32_t, const std::string&, uint32_t) { std::abort(); }

static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args={}) {
    Cpu cpu{};
    std::copy(args.begin(),args.end(),cpu.r+3);
    fn(&cpu);
    return cpu.r[3];
}

// No service calls. Each instance lives in a separate synthetic MEM2 range.
static void test_community_parameters() {
    constexpr uint32_t p=mem::kMem2Start+0x10000, f=p+0x1000, init=f+0x40;
    constexpr uint32_t src=f+0x1000, record=src+0x11000;
    constexpr uint32_t ok=0x01100080u, invalid=0xc1106600u, parameter=0xc1106480u;
    constexpr uint32_t small=0xc1106580u, bad_data=0xc1106500u, untouched=0xa5a5a5a5u;
    for (auto ctor:{imp_nn_olv___ct__Q3_2nn3olv21UploadedCommunityDataFv,
                    imp_nn_olv___ct__Q3_2nn3olv31UploadedFavoriteToCommunityDataFv}) {
        assert(!call(ctor,{0}) && !call(ctor,{mem::kMem2End-8}));
        std::memset(mem::ptr(record),0xa5,0x12000);
        assert(call(ctor,{record})==record);
        for (auto offset:{0,4,8,0x10c,0x310,0x714,0x10744}) assert(!ld32(record+offset));
        assert(ld32(record+12)==untouched && ld32(record+0x10748)==untouched);
    }
    assert(call(imp_nn_olv___ct__Q3_2nn3olv24UploadCommunityDataParamFv,{p})==p);
    assert(!ld32(p) && ld32(p+4)==untouched && !ld64(p+8));
    for (unsigned i=8;i<0x914;++i) assert(!ld8(p+i));
    assert(ld32(p+0x914)==untouched);
    assert(call(imp_nn_olv_SetFlags__Q3_2nn3olv24UploadCommunityDataParamFUi,{p,3})==ok && ld32(p)==3);
    auto community=imp_nn_olv_SetCommunityId__Q3_2nn3olv24UploadCommunityDataParamFUi;
    assert(call(community,{p,42})==ok && ld32(p+16)==42);
    assert(call(community,{p,UINT32_MAX})==parameter && ld32(p+16)==42);
    assert(call(community,{p+1,4})==invalid && call(community,{0x10000,4})==invalid);

    auto title=imp_nn_olv_SetTitleText__Q3_2nn3olv24UploadCommunityDataParamFPCw;
    auto description=imp_nn_olv_SetDescriptionText__Q3_2nn3olv24UploadCommunityDataParamFPCw;
    st16(src,0x03b1); st16(src+2,0);
    assert(call(title,{p,src})==ok && ld32(p+0x14)==0x03b10000);
    assert(call(description,{p,src})==ok && ld32(p+0x114)==0x03b10000);
    assert(call(title,{p,src+1})==invalid && call(title,{p,0xfffffffe})==invalid);
    std::memset(mem::ptr(src),1,512);
    assert(call(title,{p,src})==small && ld32(p+0x14)==0x03b10000);
    assert(call(description,{p,src})==small && ld32(p+0x114)==0x03b10000);
    st16(src+254,0);
    assert(call(title,{p,src})==ok && ld32(p+0x110)==0x01010000);
    assert(call(title,{p,0})==ok && !ld32(p+0x14) && !ld32(p+0x110));

    auto app=imp_nn_olv_SetAppData__Q3_2nn3olv24UploadCommunityDataParamFPCUcUi;
    assert(call(app,{p,src,1024})==ok && ld32(p+0x904)==src && ld32(p+0x908)==1024);
    assert(call(app,{p,src,1025})==small && call(app,{p,src,0})==small);
    assert(call(app,{p,mem::kMem2End-4,10})==invalid && ld32(p+0x908)==1024);
    assert(call(app,{p,0,123})==ok && !ld64(p+0x904));
    auto icon=imp_nn_olv_SetIconData__Q3_2nn3olv24UploadCommunityDataParamFPCUcUi;
    assert(call(icon,{p,src,0x10011})==small && call(icon,{p,src,0x10012})==bad_data);
    st32(src+12,0x80008000); st8(src+16,32);
    assert(call(icon,{p,src,0x1002c})==ok && ld32(p+0x90c)==src && ld32(p+0x910)==0x1002c);
    assert(call(icon,{p,src,0x1002d})==small && call(icon,{p,0,0})==ok && !ld64(p+0x90c));

    assert(call(imp_nn_olv___ct__Q3_2nn3olv34UploadFavoriteToCommunityDataParamFv,{f})==f);
    assert(!ld64(f) && ld32(f+8)==untouched);
    assert(call(imp_nn_olv_SetFlags__Q3_2nn3olv34UploadFavoriteToCommunityDataParamFUi,{f,2})==ok);
    assert(call(imp_nn_olv_SetCommunityId__Q3_2nn3olv34UploadFavoriteToCommunityDataParamFUi,{f,40})==ok);
    assert(ld32(f)==2 && ld32(f+4)==40);
    assert(call(imp_nn_olv_SetFlags__Q3_2nn3olv15InitializeParamFUi,{init,0x34})==ok);
    assert(call(imp_nn_olv_SetReportTypes__Q3_2nn3olv15InitializeParamFUi,{init,0x45})==ok);
    auto args=imp_nn_olv_SetSysArgs__Q3_2nn3olv15InitializeParamFPCvUi;
    assert(call(args,{init,0,12})==invalid && call(args,{init,src,0})==parameter);
    assert(call(args,{init,src,UINT32_MAX})==invalid && call(args,{init,src,12})==ok);
    assert(ld32(init)==0x34 && ld32(init+4)==0x45 && ld32(init+8)==untouched);
    assert(ld32(init+16)==src && ld32(init+20)==12);

    std::memset(mem::ptr(p),0,0x1000);
    for (unsigned i=0;i<20;++i) st32(p+12+4*i,0xfffffffe);
    auto additional=imp_nn_olv_SetCommunityId__Q3_2nn3olv30DownloadCommunityDataListParamFUiUc;
    assert(call(imp_nn_olv_SetCommunityId__Q3_2nn3olv30DownloadCommunityDataListParamFUi,{p,9})==ok);
    assert(ld32(p+4)==9 && ld32(p+8)==1);
    assert(call(additional,{p,12,19})==ok && ld32(p+88)==12);
    assert(call(additional,{p,13,0})==ok && ld32(p+8)==2);
    assert(call(additional,{p,14,20})==parameter && !ld32(p+92));
    assert(call(additional,{p,UINT32_MAX,1})==parameter && ld32(p+8)==2);

    std::memset(mem::ptr(p),0,0x1000);
    auto length=imp_nn_olv_SetBodyTextMaxLength__Q3_2nn3olv25DownloadPostDataListParamFUi;
    assert(call(length,{p,255})==ok && call(length,{p,256})==parameter && ld32(p+0x8c0)==255);
    auto pid=imp_nn_olv_SetSearchPid__Q3_2nn3olv25DownloadPostDataListParamFUi;
    assert(call(pid,{p,17})==ok && ld32(p+8)==17);
    st32(p,4);
    assert(call(pid,{p,24})==parameter && ld32(p+8)==17);
    auto set_id=imp_nn_olv_SetPostId__Q3_2nn3olv25DownloadPostDataListParamFPCcUi;
    std::memset(mem::ptr(src),'a',23);
    assert(call(set_id,{p,src,19})==parameter && call(set_id,{p,src,20})==parameter);
    st8(src+22,0);
    assert(call(set_id,{p,src,19})==ok && ld8(p+0x890)=='a' && !ld8(p+0x8a6));
    assert(call(imp_nn_olv_SetPostDate__Q3_2nn3olv25DownloadPostDataListParamFL,
                {p,0xdeadbeef,0x12345678,0x9abcdef0})==ok);
    assert(ld64(p+0x8b0)==0x123456789abcdef0ull);
}

static uint64_t read_id(PpcFunc fn, uint32_t p) {
    Cpu cpu{};
    cpu.r[3]=p;
    fn(&cpu);
    return arg64(&cpu,3);
}

static void test_community_posts() {
    constexpr uint32_t base=mem::kMem2Start, post=base+0x50000, list=base+0x60000;
    constexpr uint32_t topic=list+8+9*0x134b8, dest=base+0x41000, size=dest+64, tag=size+4;
    constexpr uint32_t ok=0x01100080u, invalid=0xc1106600u, missing=0xc1106800u;
    constexpr auto id=0x1122334455667788ull;
    st32(post+0x34,0x11223344); st32(post+0x38,0x22334455);
    assert(call(imp_nn_olv_GetRegionId__Q3_2nn3olv18DownloadedDataBaseCFv,{post})==0x11223344);
    assert(call(imp_nn_olv_GetPlatformId__Q3_2nn3olv18DownloadedDataBaseCFv,{post})==0x22);
    assert(call(imp_nn_olv_GetLanguageId__Q3_2nn3olv18DownloadedDataBaseCFv,{post})==0x33);
    assert(call(imp_nn_olv_GetCountryId__Q3_2nn3olv18DownloadedDataBaseCFv,{post})==0x44);
    st32(post+0xc008,19); st32(topic+4,21);
    assert(call(imp_nn_olv_GetCommunityId__Q3_2nn3olv18DownloadedPostDataCFv,{post})==19);
    assert(call(imp_nn_olv_GetCommunityId__Q3_2nn3olv19DownloadedTopicDataCFv,{topic})==21);
    st64(post+0xc208,id); st64(topic+0x1000,id+1); st32(topic+0x11338,32);
    assert(read_id(imp_nn_olv_GetTitleId__Q4_2nn3olv6hidden24DownloadedSystemPostDataCFv,post)==id);
    assert(read_id(imp_nn_olv_GetTitleId__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFv,topic)==id+1);
    assert(call(imp_nn_olv_GetTitleIdNum__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFv,{topic})==32);
    auto title=imp_nn_olv_GetTitleText__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFPwUi;
    st32(topic,0);
    assert(call(title,{topic,dest,5})==missing && ld8(dest)==0xa5);
    st32(topic,2); st32(topic+0x1008,0x20ac0000);
    assert(call(imp_nn_olv_TestFlags__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFUi,{topic,2})==1);
    assert(call(title,{topic,dest,UINT32_MAX})==invalid && ld8(dest)==0xa5);
    assert(call(title,{topic,dest,5})==ok && ld16(dest)==0x20ac && !ld16(dest+8) && ld8(dest+10)==0xa5);

    st32(list,10); st32(topic+0x13000,300); st32(topic+0x13004+299*4,post);
    auto at=imp_nn_olv_GetDownloadedSystemTopicData__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFi;
    auto item=imp_nn_olv_GetDownloadedSystemPostData__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFiT1;
    assert(call(imp_nn_olv_GetDownloadedSystemTopicDataNum__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFv,{list})==10);
    assert(call(imp_nn_olv_GetDownloadedSystemPostDataNum__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFi,{list,9})==300);
    assert(call(at,{list,9})==topic && !call(at,{list,10}) && !call(at,{list,UINT32_MAX}));
    assert(call(item,{list,9,299})==post && !call(item,{list,9,300}) && !call(item,{list,10,0}));
    assert(!call(item,{list,9,UINT32_MAX}) && !call(item,{0,0,0}));

    std::memset(mem::ptr(post),0,0xc208);
    auto app=imp_nn_olv_GetAppData__Q3_2nn3olv16UploadedPostDataCFPUcPUiUi;
    assert(call(app,{post,dest,size,10})==missing);
    st32(post,7); st32(post+4,0x61626300); st8(post+0xa630,0xff);
    assert(call(imp_nn_olv_GetFeeling__Q3_2nn3olv16UploadedPostDataCFv,{post})==UINT32_MAX);
    assert(call(imp_nn_olv_GetPostId__Q3_2nn3olv16UploadedPostDataCFv,{post})==post+4);
    assert(call(imp_nn_olv_TestFlags__Q3_2nn3olv16UploadedPostDataCFUi,{post,2})==1);
    st32(post+0xa62c,4); st32(post+0xa22c,0x11223344);
    assert(call(imp_nn_olv_GetAppDataSize__Q3_2nn3olv16UploadedPostDataCFv,{post})==4);
    assert(call(app,{post,dest,size+1,3})==invalid && ld16(dest)==0x20ac);
    assert(call(app,{post,dest,size,3})==ok && ld32(size)==3 && ld32(dest)==0x11223300);
    st32(post+0xa62c,1025);
    assert(call(app,{post,dest,size,3})==0xc1106500 && ld32(size)==3);
    st32(post+0xa228,4); st32(post+0x228,0x11223344);
    assert(call(imp_nn_olv_GetBodyMemo__Q3_2nn3olv16UploadedPostDataCFPUcPUiUi,{post,dest,size,5})==ok);
    assert(ld32(dest)==0x11223344 && ld32(size)==4);
    st32(post+0x224,1); st16(post+0x24,0x20ac);
    assert(call(imp_nn_olv_GetBodyText__Q3_2nn3olv16UploadedPostDataCFPwUi,{post,dest,6})==ok);
    assert(ld32(dest)==0x20ac0000);
    st32(post+0xa634,42); st32(post+0xa638,4); st32(post+0xa63c,0x12345678);
    auto common=imp_nn_olv_GetCommonData__Q3_2nn3olv16UploadedDataBaseFPUiPUcT1Ui;
    assert(call(common,{post,tag,dest,size,100})==ok && ld32(dest)==0x12345678);
    assert(ld32(tag)==42 && ld32(size)==4);
}

int main() {
    constexpr uint32_t base=mem::kMem2Start, bytes=0x130000, sentinel=0xa5a5a5a5;
    auto* data=mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)==data);
#endif
    std::memset(data,0xa5,bytes);
    constexpr uint32_t out=base+4, titles=base+32, work=base+0x8000;
    constexpr uint32_t error=0xa0000000, invalid=0xffffffff;

    // The local account corresponds to the same persistent save as slot 1.
    assert(call(imp_nn_act_GetPersistentId__Q2_2nn3actFv)==0x80000001);
    assert(call(imp_nn_act_GetPersistentIdEx__Q2_2nn3actFUc,{1})==0x80000001);
    assert(call(imp_nn_act_GetPersistentIdEx__Q2_2nn3actFUc,{0xfe})==0x80000001);
    assert(call(imp_nn_act_GetPersistentIdEx__Q2_2nn3actFUc,{2})==0);

    // A caller may poll even when the initial asynchronous request failed.
    assert(call(imp_nn_ac_ConnectAsync__Q2_2nn2acFv)==error);
    assert(call(imp_nn_ac_GetConnectStatus__Q2_2nn2acFPQ3_2nn2ac6Status,{out})==0);
    assert(ld32(out)==invalid);
    assert(call(imp_nn_ac_GetConnectResult__Q2_2nn2acFPQ2_2nn6Result,{out})==0);
    assert(ld32(out)==error);
    for(auto bad : {0u,0x10000u,out+1,invalid})
        assert(call(imp_nn_ac_GetConnectResult__Q2_2nn2acFPQ2_2nn6Result,{bad})==error);

    // Empty catalog, separate from a bad request or a title that cannot mount.
    const auto size=call(imp_nn_aoc_AOC_CalculateWorkBufferSize,{1});
    assert(size==0xe1);
    assert(call(imp_nn_aoc_AOC_CalculateWorkBufferSize,{0})==0x80);
    assert(call(imp_nn_aoc_AOC_CalculateWorkBufferSize,{invalid})==0x6180);
    auto list=imp_nn_aoc_AOC_ListTitle;
    assert(call(list,{out,titles,1,work,size})==uint32_t(-2));
    assert(call(imp_nn_aoc_AOC_Initialize)==0);
    assert(call(imp_nn_aoc_AOC_Initialize)==uint32_t(-3));
    assert(call(list,{out,titles,1,work,size-1})==invalid);
    assert(call(list,{out,0,1,work,size})==invalid);
    assert(call(list,{out,titles,1,0,size})==invalid);
    assert(call(list,{0,titles,1,work,size})==invalid);
    st32(out,17);
    assert(call(list,{out,titles,1,work,size})==0);
    assert(ld32(out)==0 && ld32(out-4)==sentinel && ld32(out+4)==sentinel);
    assert(call(imp_nn_aoc_AOC_OpenTitle,{out+4,titles,work,0x80})==uint32_t(-16));
    assert(ld32(out+4)==sentinel && ld32(titles)==sentinel && ld32(work)==sentinel);
    assert(call(imp_nn_aoc_AOC_Finalize)==0);
    assert(call(imp_nn_aoc_AOC_Finalize)==uint32_t(-2));

    // Offline uploads leave memory untouched, including the caller's object.
    assert(call(imp_nn_olv___ct__Q3_2nn3olv19UploadPostDataParamFv,{titles})==titles);
    assert(call(imp_nn_olv___ct__Q3_2nn3olv28UploadDirectMessageDataParamFv,{titles})==titles);
    assert(call(imp_nn_olv_SetFeeling__Q3_2nn3olv15UploadParamBaseFQ3_2nn3olv7Feeling,{titles,1})==error);
    assert(call(imp_nn_olv_UploadDirectMessageData__Q2_2nn3olvFPCQ3_2nn3olv28UploadDirectMessageDataParam,{titles})==error);
    assert(call(imp_nn_olv_UploadPostData__Q2_2nn3olvFPCQ3_2nn3olv19UploadPostDataParam,{titles})==error);
    for(uint32_t i=titles;i<base+bytes;i++) assert(ld8(i)==0xa5);

    auto aton=imp_nsysnet_inet_aton;
    auto str=reinterpret_cast<char*>(mem::ptr(titles));
    std::strcpy(str,"192.0.2.43");
    assert(call(aton,{titles,out})==1);
    assert(ld32(out)==0xc000022b && ld8(out)==192 && ld8(out+3)==43);
    for(auto s : {"","1.2.3","1.2.3.4.","256.0.1.1","1.2.0000.4","1.2.-1.4"}){
        std::strcpy(str,s);
        assert(call(aton,{titles,out})==0 && ld32(out)==0xc000022b);
    }
    assert(call(aton,{invalid,out})==0);
    std::strcpy(str,"255.255.255.255");
    assert(call(aton,{titles,0x10000})==0);
    assert(call(imp_nsysnet_inet_pton,{2,titles,out})==1 && ld32(out)==invalid);
    st32(out,sentinel);
    for(auto fn : {imp_nsysnet_listen,imp_nsysnet_accept,imp_nsysnet_getsockopt}){
        assert(call(fn,{2,out,out,out,out})==invalid);
        assert(call(imp_nsysnet_socketlasterr)==38 && ld32(out)==sentinel);
    }
    test_community_parameters();
    test_community_posts();
}
