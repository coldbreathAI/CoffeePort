// SPDX-License-Identifier: MPL-2.0
// Guest-only record tests. No host files, devices, accounts or network.
#include <algorithm>
#include <cassert>
#include <cstring>
#include <sys/mman.h>
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/local_services.cpp"
#include "../src/hle/background_records.inc"
#define NEXO_GENERIC 1
#define NEXO_OLV_ICONS 1
#include "../src/hle/offline_olv.cpp"

HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
extern "C" void imp_coreinit_OSInitEvent(Cpu*) { std::abort(); }
extern "C" void imp_coreinit_OSGetTime(Cpu*) { std::abort(); }
extern "C" void imp_coreinit_OSTicksToCalendarTime(Cpu*) { std::abort(); }
void mem::write_cstr(uint32_t, const std::string&, uint32_t) { std::abort(); }

constexpr uint32_t base=mem::kMem2Start, bytes=0x300000, marker=0xa5a5a5a5;
uint32_t mem::runtime_alloc(uint32_t n,uint32_t align) {
    static uint32_t next=base+0x180000;
    auto p=(next+align-1)&~(align-1);
    assert(n<bytes && p+n<=base+bytes);
    next=p+n;
    return p;
}
static uint64_t invoke(PpcFunc fn,std::initializer_list<uint32_t> args, bool wide=false) {
    Cpu c{};
    std::copy(args.begin(),args.end(),c.r+3);
    fn(&c);
    return wide?arg64(&c,3):c.r[3];
}
static void launch_info() {
    constexpr uint32_t p=base+0x100, src=base+0x1000, out=base+0x3000;
    const auto ctor=imp_nn_sl___ct__Q3_2nn2sl18LaunchInfoDatabaseFv;
    const auto load=imp_nn_sl_LoadInitial__Q3_2nn2sl18LaunchInfoDatabaseFUiQ3_2nn2sl6Region;
    const auto add=imp_nn_sl_Register__Q3_2nn2sl18LaunchInfoDatabaseFRCQ3_2nn2sl10LaunchInfo;
    const auto get=imp_nn_sl_GetLaunchInfoById__Q3_2nn2sl18LaunchInfoDatabaseCFPQ3_2nn2sl10LaunchInfoUL;
    const auto remove=imp_nn_sl_Unregister__Q3_2nn2sl18LaunchInfoDatabaseFUL;
    const auto count=imp_nn_sl_GetEntryCount__Q3_2nn2sl18LaunchInfoDatabaseCFv;
    const auto list=imp_nn_sl___CPR86__ListLaunchInfos__Q3_2nn2sl18LaunchInfoDatabaseCFPQ4_2nn2slJ26J5EntryUi;
    const auto finish=imp_nn_sl_Finalize__Q3_2nn2sl18LaunchInfoDatabaseFv;
    assert(!invoke(ctor,{0}) && !invoke(ctor,{mem::kMem2End-16}));
    assert(invoke(ctor,{p})==p && ld32(p+28)==marker);
    assert(invoke(load,{p,0,0}) && invoke(load,{p,UINT32_MAX,0}) && invoke(load,{p,1,3}));
    assert(!invoke(load,{p,2,1}) && invoke(load,{p,1,1}));
    const auto block=ld32(p+12);
    assert(ld32(block+4)==0x4c494442 && ld32(ld32(p+8))==2);
    assert(!invoke(ctor,{block}) && !invoke(ctor,{p+4}) && ld32(p+12)==block);
    const auto initial=invoke(imp_nn_sl_GetCurrentId__Q3_2nn2sl18LaunchInfoDatabaseCFv,{p},true);
    assert(initial==0x1000000000000000ull);
    st64(src,7);
    assert(invoke(add,{p,src},true)==initial && invoke(count,{p})==1);
    st64(src,8);
    assert(invoke(add,{p,src},true)==initial+1 && !invoke(add,{p,src},true));
    assert(!invoke(get,{p,out,0x10000000,0}) && ld64(out)==7 && ld32(out+0x810)==marker);
    assert(invoke(get,{p,out,0,432}) && ld64(out)==7);
    assert(invoke(get,{p,block,0x10000000,1}));
    assert(invoke(list,{p,out,1})==1 && ld64(out)==initial && ld64(out+8)==7);
    assert(!invoke(remove,{p,0,0x10000000,0}) && invoke(count,{p})==1);
    assert(invoke(remove,{p,0,0x10000000,0}));
    assert(invoke(list,{p,out,2})==1 && ld64(out+8)==8);
    st32(block+12,UINT32_MAX);
    assert(!invoke(list,{p,out,UINT32_MAX}) && !invoke(add,{p,src},true));
    st32(block+12,1);
    invoke(imp_nn_sl_Clear__Q3_2nn2sl18LaunchInfoDatabaseFv,{p});
    assert(!invoke(count,{p}) && !ld64(block+24));
    invoke(finish,{p});
    st64(src,14); st64(src+8,23);
    assert(!invoke(imp_nn_sl___CPR84__LoadInitial__Q3_2nn2sl18LaunchInfoDatabaseFUiPCQ4_2nn2slJ22J5EntryT1,{p,1,src,1}));
    assert(ld32(p+12)==block && !invoke(get,{p,out,0,14}) && ld64(out)==23);
    assert(!invoke(ctor,{src}) && !invoke(ctor,{src+4}));
    invoke(finish,{p});
    assert(ld64(src)==14 && !ld32(p+12));
    for (unsigned i=0;i<5;++i) {
        auto obj=p+0x100+i*0x20;
        assert(invoke(ctor,{obj})==obj);
        assert((invoke(load,{obj,128,0})==0)==(i<4));
    }
    for (unsigned i=0;i<4;++i) invoke(finish,{p+0x100+i*0x20});
    auto obj=p+0x80;
    assert(invoke(imp_nn_sl___ct__Q3_2nn2sl10DrcManagerFv,{obj})==obj);
    auto bind=imp_nn_sl_Initialize__Q3_2nn2sl10DrcManagerFRQ3_2nn2sl12ITransferrerRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl13ITimeAccessor;
    assert(invoke(bind,{obj,src,out,0}) && !ld32(obj));
    assert(!invoke(bind,{obj,src,out,p}) && ld32(obj)==src && ld32(obj+8)==p && ld32(obj+12)==marker);
}
static void bindings() {
    constexpr uint32_t p=base+0xb000, stack=base+0xc000;
    auto check=[&](PpcFunc ctor,PpcFunc bind,unsigned fields,unsigned provided) {
        std::memset(mem::ptr(p),0xa5,0x100);
        assert(invoke(ctor,{p})==p && ld32(p+4*fields)==marker);
        for (unsigned i=0;i<fields;++i) assert(!ld32(p+i*4));
        Cpu c{};
        c.r[3]=p; c.r[1]=stack;
        for (unsigned i=0;i<7;++i) c.r[4+i]=base+4*i;
        st32(stack+8,base+28);
        auto bad=c;
        bad.r[4]=mem::kMem2End-1;
        bind(&bad);
        assert(!ld32(p));
        bind(&c);
        for (unsigned i=0;i<fields;++i)
            assert(ld32(p+i*4)==(i<provided?base+i*4:0));
        assert(ld32(p+4*fields)==marker);
    };
    check(imp_nn_sl___ct__Q3_2nn2sl12CacheManagerFv,
          imp_nn_sl_Initialize__Q3_2nn2sl12CacheManagerFRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfoRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationT1,
          3,3);
    check(imp_nn_sl___ct__Q3_2nn2sl9ConditionFv,
          imp_nn_sl_Initialize__Q3_2nn2sl9ConditionFRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl22IUpdatePackageAccessorRQ3_2nn2sl20ISerializer__tm__2_LRQ3_2nn2sl13ITimeAccessor,
          4,4);
    check(imp_nn_sl___ct__Q3_2nn2sl10DrcManagerFv,
          imp_nn_sl_Initialize__Q3_2nn2sl10DrcManagerFRQ3_2nn2sl12ITransferrerRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl13ITimeAccessor,
          3,3);
    check(imp_nn_sl___ct__Q3_2nn2sl26KillerNotificationSelectorFv,
          imp_nn_sl_Initialize__Q3_2nn2sl26KillerNotificationSelectorFRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IKillerNotificationAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl13ITimeAccessor,
          8,7);
    check(imp_nn_sl___ct__Q3_2nn2sl26KillerNotificationSelectorFv,
          imp_nn_sl_Initialize__Q3_2nn2sl26KillerNotificationSelectorFRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IKillerNotificationAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl13ITimeAccessorRQ3_2nn2sl40IKillerNotificationTransferRecordManager,
          8,8);
    check(imp_nn_sl___ct__Q3_2nn2sl29QuickStartApplicationSelectorFv,
          imp_nn_sl_Initialize__Q3_2nn2sl29QuickStartApplicationSelectorFRQ3_2nn2sl26IPreferentialTitleAccessorRQ3_2nn2sl21IDefaultTitleAccessorRQ3_2nn2sl18IWhiteListAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl16ISettingAccessor,
          6,5);
    check(imp_nn_sl___ct__Q3_2nn2sl29QuickStartApplicationSelectorFv,
          imp_nn_sl_Initialize__Q3_2nn2sl29QuickStartApplicationSelectorFRQ3_2nn2sl26IPreferentialTitleAccessorRQ3_2nn2sl21IDefaultTitleAccessorRQ3_2nn2sl18IWhiteListAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl18IBlackListAccessor,
          6,6);
    check(imp_nn_sl___ct__Q3_2nn2sl11DataCreatorFv,
          imp_nn_sl_Initialize__Q3_2nn2sl11DataCreatorFRQ3_2nn2sl17IIconInfoAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl15ITitleIconCache,
          4,4);
}
static void descriptors() {
    constexpr uint32_t p=base+0x5100, text=p+0x100, dest=p+0x200, config=p+0x400;
    constexpr uint32_t ok=0x00200080u, invalid=0xc0203780u;
    std::memcpy(mem::ptr(text),"test",5);
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss13DirectoryNameFv,{p})==p && !ld64(p));
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss13DirectoryNameFPCc,{p,text})==p);
    assert(invoke(imp_nn_boss___eq__Q3_2nn4boss13DirectoryNameCFPCc,{p,text}));
    assert(invoke(imp_nn_boss___CPR61____ct__Q3_2nn4boss13DirectoryNameFRCQ3_2nnJ12JJ17J,{dest,p})==dest);
    assert(ld64(dest)==ld64(p) && ld32(dest+8)==marker);
    assert(invoke(imp_nn_boss___CPR62____eq__Q3_2nn4boss13DirectoryNameCFRCQ3_2nnJ12JJ17J,{p,dest}));
    assert(invoke(imp_nn_boss___as__Q3_2nn4boss13DirectoryNameFPCc,{p,text+1})==p);
    assert(invoke(imp_nn_boss___ne__Q3_2nn4boss13DirectoryNameCFPCc,{p,text}));
    assert(invoke(imp_nn_boss___CPR62____ne__Q3_2nn4boss13DirectoryNameCFRCQ3_2nnJ12JJ17J,{p,dest}));
    assert(invoke(imp_nn_boss___opPCc__Q3_2nn4boss13DirectoryNameCFv,{p})==p);
    for (auto ctor:{imp_nn_boss___ct__Q3_2nn4boss12AlmightyTaskFv,
                    imp_nn_boss___ct__Q3_2nn4boss14PrivilegedTaskFv}) {
        st64(p+16,75);
        assert(invoke(ctor,{p})==p && !ld64(p+8) && !ld64(p+16));
    }
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss14PrivilegedTaskFPCcUi,{p,text,29})==p && ld32(p)==29);
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss4TaskFPCc,{p,text})==p && !ld32(p));
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss4TaskFUcPCc,{p,0,text})==p && ld32(p+8)==ld32(text));
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss4TaskFPCcUi,{p,text,55})==p);
    assert(ld32(p)==55 && ld32(p+24)==marker);
    st64(text+32,77);
    assert(invoke(imp_nn_boss_Initialize__Q3_2nn4boss12AlmightyTaskFQ3_2nn4boss7TitleIDPCcUi,{p,text+32,text,4})==ok);
    invoke(imp_nn_boss_GetTaskID__Q3_2nn4boss4TaskCFv,{p,dest});
    invoke(imp_nn_boss_GetTitleID__Q3_2nn4boss4TaskCFv,{p,dest+8});
    assert(ld64(dest+8)==77 && ld32(dest)==ld32(text));
    invoke(imp_nn_boss_Finalize__Q3_2nn4boss4TaskFv,{p});
    assert(!ld64(p+16));
    for (auto ctor:{imp_nn_boss___ct__Q3_2nn4boss7StorageFv,
                    imp_nn_boss___ct__Q3_2nn4boss15AlmightyStorageFv}) {
        st64(p+24,88);
        assert(invoke(ctor,{p})==p && !ld64(p+24));
    }
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss7StorageFPCcQ3_2nn4boss11StorageKind,{p,text,1})==p);
    assert(ld32(p+4)==1 && !ld32(p));
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss7StorageFPCcUiQ3_2nn4boss11StorageKind,{p,text,4,0})==p);
    assert(!ld32(p+4) && ld32(p)==4);
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss7StorageFUcPCcQ3_2nn4boss11StorageKind,{p,0,text,1})==p);
    assert(ld32(p+4)==1 && !ld32(p));
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss7StorageFRCQ3_2nn4boss7Storage,{dest,p})==dest);
    assert(!std::memcmp(mem::ptr(p),mem::ptr(dest),32));
    assert(invoke(imp_nn_boss_Initialize__Q3_2nn4boss7StorageFPCcQ3_2nn4boss11StorageKind,{p,text,0})==ok);
    assert(invoke(imp_nn_boss_Initialize__Q3_2nn4boss7StorageFUcPCcQ3_2nn4boss11StorageKind,{p,8,text,1})==invalid);
    assert(invoke(imp_nn_boss_Initialize__Q3_2nn4boss15AlmightyStorageFQ3_2nn4boss7TitleIDPCcUiQ3_2nn4boss11StorageKind,{p,text+32,text,5,1})==ok);
    assert(ld64(p+24)==77 && ld32(p)==5 && ld32(p+4)==1);
    invoke(imp_nn_boss_Finalize__Q3_2nn4boss7StorageFv,{p});
    assert(!ld64(p) && !ld64(p+24));
    auto storage=imp_nn_boss_Initialize__Q3_2nn4boss7StorageFPCcUiQ3_2nn4boss11StorageKind;
    assert(invoke(storage,{p,text,11,1})==ok && ld32(p)==11 && ld32(p+4)==1);
    assert(invoke(storage,{p,text+64,0,0})==invalid && ld32(p)==11);
    assert(!std::memcmp(mem::ptr(p+11),"test",5));
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss6NsDataFRCQ3_2nn4boss7StoragePCc,{dest,p,0})==dest);
    assert(!std::memcmp(mem::ptr(dest),"rawcontent.dat",15) && ld32(dest+32)==11);
    st64(dest+0x48,0x123456789ull);
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss6NsDataFv,{dest})==dest && !ld64(dest+0x48));
    assert(invoke(imp_nn_boss_Initialize__Q3_2nn4boss6NsDataFRCQ3_2nn4boss7StoragePCc,{dest,p,text})==ok);
    assert(ld32(dest)==ld32(text) && ld32(dest+32)==11);
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss11TaskSettingFv,{config})==config && !ld32(config+0x18c));
    for (auto ctor:{imp_nn_boss___ct__Q3_2nn4boss14NetTaskSettingFv,
                    imp_nn_boss___ct__Q3_2nn4boss16RawDlTaskSettingFv,
                    imp_nn_boss___ct__Q3_2nn4boss16RawUlTaskSettingFv}) {
        assert(invoke(ctor,{config})==config && ld32(config+0x18c)==120);
        assert(!invoke(ctor,{mem::kMem2End-16}));
    }
    assert(invoke(imp_nn_boss___ct__Q3_2nn4boss24PlayLogUploadTaskSettingFv,{config})==config);
    assert(ld32(config+0x18c)==120 && ld32(config+0x1000)==marker && !ld32(config+0x120c));
    assert(invoke(imp_nn_boss_Initialize__Q3_2nn4boss24PlayLogUploadTaskSettingFv,{config})==ok);
    assert(ld16(config+0x28)==5 && ld8(config+0x2c)==0x1a);
    st8(config+0x2c,1);
    invoke(imp_nn_boss_SetPlayLogUploadTaskSettingToRecord__Q3_2nn4boss24PlayLogUploadTaskSettingFv,{config});
    assert(ld8(config+0x2c)==0x1b);
    assert(invoke(imp_nn_boss_SetLanguageCodeA2__Q3_2nn4boss22PrivateNbdlTaskSettingSFRQ3_2nn4boss15NbdlTaskSettingPCc,{config,text+2})==ok);
    assert(ld16(config+0x818)==0x7374 && !ld8(config+0x81a));
    assert(invoke(imp_nn_boss_SetOption__Q3_2nn4boss22PrivateNbdlTaskSettingSFRQ3_2nn4boss15NbdlTaskSettingUc,{config,6})==ok);
    assert(ld8(config+0x81f)==6);
    assert(invoke(imp_nn_boss_SetFileName__Q3_2nn4boss15NbdlTaskSettingFPCc,{config,text})==ok);
    assert(!std::memcmp(mem::ptr(config+0x7f8),"test",5));
    const auto country=imp_nn_boss_SetCountryCodeA2__Q3_2nn4boss22PrivateNbdlTaskSettingSFRQ3_2nn4boss15NbdlTaskSettingPCc;
    assert(invoke(country,{config,text})==invalid && invoke(country,{config,text+2})==ok);
    assert(ld16(config+0x81c)==0x7374 && !ld8(config+0x81e));
    const auto raw=imp_nn_boss_Initialize__Q3_2nn4boss16RawDlTaskSettingFPCcbT2N21;
    assert(invoke(raw,{config,text,1,0,0,text+64})==invalid && ld16(config+0x28)==5);
    assert(invoke(raw,{config,text,1,0,0,text})==ok && ld16(config+0x28)==3);
    assert(!std::memcmp(mem::ptr(config+0x7d0),"rawcontent.dat",15));
    assert(ld8(config+0x7c0)==1 && ld8(config+0x7c1)==0 && ld32(config+0x1210)==marker);
}
static void community() {
    constexpr uint32_t src=base+0x10000, dest=base+0x30000, size=dest+0x12000;
    constexpr uint32_t ok=0x01100080u, small=0xc1106580u, invalid=0xc1106600u;
    assert(!invoke(imp_nn_olv___ct__Q3_2nn3olv18DownloadedDataBaseFv,{mem::kMem2End-4}));
    assert(invoke(imp_nn_olv___ct__Q3_2nn3olv18DownloadedDataBaseFv,{src})==src);
    assert(!ld32(src) && ld32(src+0xc000)==marker && ld32(src+0xc008)==marker);
    assert(invoke(imp_nn_olv___ct__Q4_2nn3olv6hidden24DownloadedSystemPostDataFv,{src})==src);
    assert(!ld64(src+0xc208) && ld32(src+0xc408)==marker);
    st32(src,0x6c); st64(src+0x28,0x1122334455ull);
    st32(src+0xc00c,7); st32(src+0xc010,9);
    st32(src+0xa97c,202); st32(src+0xa878,203); st32(src+0xa774,1024);
    std::memcpy(mem::ptr(src+8),"abc",4);
    assert(invoke(imp_nn_olv_GetPostId__Q3_2nn3olv18DownloadedDataBaseCFv,{src})==src+8);
    assert(invoke(imp_nn_olv_GetPostId__Q3_2nn3olv18DownloadedPostDataCFv,{src})==src+8);
    assert(invoke(imp_nn_olv_GetPostDate__Q3_2nn3olv18DownloadedDataBaseCFv,{src},true)==0x1122334455ull);
    assert(invoke(imp_nn_olv_GetTopicTag__Q3_2nn3olv18DownloadedDataBaseCFv,{src})==src+0xa244);
    assert(invoke(imp_nn_olv_GetEmpathyCount__Q3_2nn3olv18DownloadedPostDataCFv,{src})==7);
    assert(invoke(imp_nn_olv_GetCommentCount__Q3_2nn3olv18DownloadedPostDataCFv,{src})==9);
    assert(invoke(imp_nn_olv_GetExternalBinaryDataSize__Q3_2nn3olv18DownloadedDataBaseCFv,{src})==203);
    assert(invoke(imp_nn_olv_GetExternalImageDataSize__Q3_2nn3olv18DownloadedDataBaseCFv,{src})==202);
    assert(invoke(imp_nn_olv_GetAppDataSize__Q3_2nn3olv18DownloadedDataBaseCFv,{src})==1024);
    st32(src+0xa774,1025);
    assert(!invoke(imp_nn_olv_GetAppDataSize__Q3_2nn3olv18DownloadedDataBaseCFv,{src}));
    assert(invoke(imp_nn_olv_TestFlags__Q3_2nn3olv18DownloadedDataBaseCFUi,{src,32}));
    assert(invoke(imp_nn_olv_GetExternalUrl__Q3_2nn3olv18DownloadedDataBaseCFv,{src})==src+0xa980);
    std::memset(mem::ptr(src+0xa980),1,256);
    assert(!invoke(imp_nn_olv_GetExternalUrl__Q3_2nn3olv18DownloadedDataBaseCFv,{src}));
    assert(invoke(imp_nn_olv___ct__Q3_2nn3olv16UploadedPostDataFv,{src})==src);
    assert(!ld32(src) && !ld8(src+4) && !ld32(src+0xa638) && !ld32(src+0x224));
    assert(invoke(imp_nn_olv___ct__Q4_2nn3olv6hidden25DownloadedSystemTopicDataFv,{src})==src);
    assert(!ld32(src+0x11338) && ld32(src+0x13000)==marker);
    st32(src+0x11338,2); st64(src+0x11240,0x123456789ull);
    const auto title=imp_nn_olv_GetTitleId__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFUi;
    assert(invoke(title,{src,1},true)==0x123456789ull && !invoke(title,{src,2},true));
    st32(src+0x11338,33); assert(!invoke(title,{src,1},true));
    std::vector<uint8_t> image(0x1002c);
    image[2]=2; image[12]=128; image[14]=128; image[16]=32; image.back()=44;
    for (auto reader:{imp_nn_olv_GetIconData__Q3_2nn3olv21UploadedCommunityDataCFPUcPUiUi,
                      imp_nn_olv_GetIconData__Q3_2nn3olv23DownloadedCommunityDataCFPUcPUiUi,
                      imp_nn_olv_GetIconData__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFPUcPUiUi,
                      imp_nn_olv_GetTitleIconData__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFPUcPUiUi}) {
        bool topic=reader==imp_nn_olv_GetTitleIconData__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFPUcPUiUi;
        auto data=src+(topic?0x1208:0x718);
        st32(src,topic?4:8);
        uLongf amount=image.size();
        assert(compress(mem::ptr(data),&amount,image.data(),image.size())==Z_OK);
        st32(data+0x1002c,amount);
        assert(invoke(reader,{src,dest,size,0x1002b})==small);
        assert(invoke(reader,{src,dest,dest+8,0x1002c})==invalid);
        assert(invoke(reader,{src,dest,size,0x1002c})==ok && ld32(size)==image.size());
        assert(!std::memcmp(mem::ptr(dest),image.data(),image.size()) && ld32(dest+0x1002c)==marker);
        st32(dest,marker); st32(data,0xffffffff);
        assert(invoke(reader,{src,dest,size,0x1002c})!=ok && !ld32(size) && ld32(dest)==marker);
        st32(data+0x1002c,UINT32_MAX);
        assert(invoke(reader,{src,dest,size,0x1002c})!=ok && !ld32(size) && ld32(dest)==marker);
    }
    assert(invoke(imp_nn_olv___ct__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListFv,{src})==src);
    assert(!ld32(src+0xc0ffc) && ld32(src+0xc1000)==marker);
}
int main() {
    auto ptr=mem::ptr(base);
    assert(mmap(ptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==ptr);
    std::memset(ptr,0xa5,bytes);
    launch_info();
    bindings();
    descriptors();
    community();
}
