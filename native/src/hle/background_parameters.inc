// SPDX-License-Identifier: MPL-2.0
// Guest-side BOSS descriptors. Offsets follow Decaf nn_boss_* and Cemu
// boss_common.h / nn_boss.cpp. Nothing here opens storage, sends requests,
// or registers a job. Leave guest vtable slots alone.
namespace cafe_records {
template<unsigned N>
static bool field(uint32_t src, char (&out)[N], unsigned limit=N) {
    for (unsigned i=0;i<limit;++i) {
        if (!cafe_sync::mapped(src,i+1)) return false;
        out[i]=char(ld8(src+i));
        if (!out[i]) return true;
    }
    return false;
}
static bool modify(uint32_t p, unsigned size) {
    return !(p&3) && writable_buffer(p,size);
}
static uint32_t task(Cpu* c, unsigned form) {
    auto p=target(arg(c,0),0x20);
    if (!p) return 0;
    st32(p,0); st64(p+8,0); st64(p+16,0);
    if (form<3) {
        c->r[3]=p;
        init(c,form);
    }
    return p;
}
static uint32_t task_extended(Cpu* c) {
    auto p=arg(c,0), id=arg(c,1);
    char text[8]{};
    if (!modify(p,0x20) || !readable(id) || !field(arg(c,2),text)) return invalid;
    auto title=ld64(id);
    st32(p,arg(c,3));
    std::memcpy(mem::ptr(p+8),text,sizeof(text));
    st64(p+16,title);
    return ok;
}
static void task_copy(Cpu* c, unsigned offset) {
    auto p=arg(c,0), dest=arg(c,1);
    if (readable(p,0x20) && writable_buffer(dest,8))
        std::memmove(mem::ptr(dest),mem::ptr(p+offset),8);
}
enum class Storage { Empty, Name, Explicit, Slot, Extended, Copy };
static uint32_t storage(Cpu* c, Storage form, bool ctor=false) {
    uint32_t p=arg(c,0), word=0, kind=0;
    uint64_t id=0;
    char directory[8]{};
    if (ctor) p=target(p,0x28);
    if (!modify(p,0x28)) return ctor?0:invalid;
    if (form==Storage::Copy) {
        if (!readable(arg(c,1),0x28)) return 0;
        std::memmove(mem::ptr(p),mem::ptr(arg(c,1)),0x20);
        return p;
    }
    if (form!=Storage::Empty) {
        unsigned index=(form==Storage::Extended || form==Storage::Slot)?2:1;
        if (!field(arg(c,index),directory)) return ctor?0:invalid;
        if (form==Storage::Extended) {
            if (!readable(arg(c,1))) return invalid;
            id=ld64(arg(c,1));
        }
        if (form==Storage::Explicit || form==Storage::Extended) word=arg(c,++index);
        if (form==Storage::Slot && arg(c,1)) {
            if (arg(c,1)!=1 && arg(c,1)!=0xfe) return ctor?0:invalid;
            word=local_persistent_id;
        }
        kind=arg(c,index+1);
    }
    st32(p,word); st32(p+4,kind);
    std::memcpy(mem::ptr(p+11),directory,sizeof(directory));
    st64(p+24,id);
    return ctor?p:ok;
}
static uint32_t data(Cpu* c, bool ctor, bool empty) {
    auto p=arg(c,0), store=arg(c,1), src=arg(c,2);
    char filename[32]{};
    if (!empty) {
        if (!readable(store,0x28)) return ctor?0:invalid;
        if (!src && ld32(store+4)==1) std::memcpy(filename,"rawcontent.dat",15);
        else if (!field(src,filename)) return ctor?0:invalid;
    }
    if (ctor) p=target(p,0x58);
    if (!modify(p,0x58)) return ctor?0:invalid;
    if (!empty) std::memmove(mem::ptr(p+32),mem::ptr(store),0x28);
    else std::memset(mem::ptr(p+32),0,0x20);
    std::memcpy(mem::ptr(p),filename,32);
    st64(p+0x48,0);
    return ctor?p:ok;
}
static uint32_t make_setting(Cpu* c, bool net, bool extended=false) {
    auto p=target(arg(c,0),extended?0x1210:0x1004);
    if (!p) return 0;
    c->r[3]=p;
    setting(c,0);
    if (net) st32(p+0x18c,120);
    if (extended) std::memset(mem::ptr(p+0x1004),0,0x20c);
    return p;
}
static uint32_t playlog(Cpu* c) {
    auto p=arg(c,0);
    if (!modify(p,0x1210)) return invalid;
    st16(p+0x28,5);
    st8(p+0x2c,ld8(p+0x2c)|0x1a);
    return ok;
}
static uint32_t nbdl(Cpu* c,unsigned offset) {
    auto p=arg(c,0);
    if (!modify(p,0x1004)) return invalid;
    if (offset==0x81f) st8(p+offset,uint8_t(arg(c,1)));
    else {
        char value[32]{};
        const bool code=offset!=0x7f8;
        if (!field(arg(c,1),value,code?3:8) || (code && !value[1])) return invalid;
        std::memcpy(mem::ptr(p+offset),value,code?3:32);
    }
    return ok;
}
static uint32_t raw_dl(Cpu* c) {
    auto p=arg(c,0);
    char url[256]{}, dir[8]{}, file[32]{};
    if (!modify(p,0x1004) || !field(arg(c,1),url) || !field(arg(c,5),dir)) return invalid;
    if (!arg(c,4)) std::memcpy(file,"rawcontent.dat",15);
    else if (!field(arg(c,4),file)) return invalid;
    std::memcpy(mem::ptr(p+0x48),url,256);
    std::memcpy(mem::ptr(p+0x7c8),dir,8);
    std::memcpy(mem::ptr(p+0x7d0),file,32);
    st8(p+0x7c0,arg(c,2)!=0); st8(p+0x7c1,arg(c,3)!=0);
    st16(p+0x28,3);
    return ok;
}
}
HLE(nn_boss, __ct__Q3_2nn4boss13DirectoryNameFv) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Empty)); }
HLE(nn_boss, __ct__Q3_2nn4boss13DirectoryNameFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::String)); }
HLE(nn_boss, __as__Q3_2nn4boss13DirectoryNameFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Assign)); }
HLE(nn_boss, __opPCc__Q3_2nn4boss13DirectoryNameCFv) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Pointer)); }
HLE(nn_boss, __eq__Q3_2nn4boss13DirectoryNameCFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Equal)); }
HLE(nn_boss, __ne__Q3_2nn4boss13DirectoryNameCFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Different)); }
HLE(nn_boss, __CPR61____ct__Q3_2nn4boss13DirectoryNameFRCQ3_2nnJ12JJ17J) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Copy)); }
HLE(nn_boss, __CPR62____eq__Q3_2nn4boss13DirectoryNameCFRCQ3_2nnJ12JJ17J) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Equal)); }
HLE(nn_boss, __CPR62____ne__Q3_2nn4boss13DirectoryNameCFRCQ3_2nnJ12JJ17J) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Different)); }
HLE(nn_boss, __ct__Q3_2nn4boss4TaskFPCc) { ret(c,cafe_records::task(c,0)); }
HLE(nn_boss, __ct__Q3_2nn4boss4TaskFPCcUi) { ret(c,cafe_records::task(c,1)); }
HLE(nn_boss, __ct__Q3_2nn4boss4TaskFUcPCc) { ret(c,cafe_records::task(c,2)); }
HLE(nn_boss, __ct__Q3_2nn4boss12AlmightyTaskFv) { ret(c,cafe_records::task(c,3)); }
HLE(nn_boss, __ct__Q3_2nn4boss14PrivilegedTaskFv) { ret(c,cafe_records::task(c,3)); }
HLE(nn_boss, __ct__Q3_2nn4boss14PrivilegedTaskFPCcUi) { ret(c,cafe_records::task(c,1)); }
HLE(nn_boss, Initialize__Q3_2nn4boss12AlmightyTaskFQ3_2nn4boss7TitleIDPCcUi) { ret(c,cafe_records::task_extended(c)); }
HLE(nn_boss, GetTaskID__Q3_2nn4boss4TaskCFv) { cafe_records::task_copy(c,8); }
HLE(nn_boss, GetTitleID__Q3_2nn4boss4TaskCFv) { cafe_records::task_copy(c,16); }
HLE(nn_boss, Finalize__Q3_2nn4boss4TaskFv) { if (cafe_records::modify(arg(c,0),0x20)) st64(arg(c,0)+16,0); }
HLE(nn_boss, __ct__Q3_2nn4boss7StorageFv) { ret(c,cafe_records::storage(c,cafe_records::Storage::Empty,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss15AlmightyStorageFv) { ret(c,cafe_records::storage(c,cafe_records::Storage::Empty,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss7StorageFPCcQ3_2nn4boss11StorageKind) { ret(c,cafe_records::storage(c,cafe_records::Storage::Name,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss7StorageFPCcUiQ3_2nn4boss11StorageKind) { ret(c,cafe_records::storage(c,cafe_records::Storage::Explicit,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss7StorageFUcPCcQ3_2nn4boss11StorageKind) { ret(c,cafe_records::storage(c,cafe_records::Storage::Slot,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss7StorageFRCQ3_2nn4boss7Storage) { ret(c,cafe_records::storage(c,cafe_records::Storage::Copy,true)); }
HLE(nn_boss, Initialize__Q3_2nn4boss7StorageFPCcQ3_2nn4boss11StorageKind) { ret(c,cafe_records::storage(c,cafe_records::Storage::Name)); }
HLE(nn_boss, Initialize__Q3_2nn4boss7StorageFPCcUiQ3_2nn4boss11StorageKind) { ret(c,cafe_records::storage(c,cafe_records::Storage::Explicit)); }
HLE(nn_boss, Initialize__Q3_2nn4boss7StorageFUcPCcQ3_2nn4boss11StorageKind) { ret(c,cafe_records::storage(c,cafe_records::Storage::Slot)); }
HLE(nn_boss, Initialize__Q3_2nn4boss15AlmightyStorageFQ3_2nn4boss7TitleIDPCcUiQ3_2nn4boss11StorageKind) { ret(c,cafe_records::storage(c,cafe_records::Storage::Extended)); }
HLE(nn_boss, Finalize__Q3_2nn4boss7StorageFv) { cafe_records::storage(c,cafe_records::Storage::Empty); }
HLE(nn_boss, __ct__Q3_2nn4boss6NsDataFv) { ret(c,cafe_records::data(c,true,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss6NsDataFRCQ3_2nn4boss7StoragePCc) { ret(c,cafe_records::data(c,true,false)); }
HLE(nn_boss, Initialize__Q3_2nn4boss6NsDataFRCQ3_2nn4boss7StoragePCc) { ret(c,cafe_records::data(c,false,false)); }
HLE(nn_boss, __ct__Q3_2nn4boss11TaskSettingFv) { ret(c,cafe_records::make_setting(c,false)); }
HLE(nn_boss, __ct__Q3_2nn4boss14NetTaskSettingFv) { ret(c,cafe_records::make_setting(c,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss16RawDlTaskSettingFv) { ret(c,cafe_records::make_setting(c,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss16RawUlTaskSettingFv) { ret(c,cafe_records::make_setting(c,true,true)); }
HLE(nn_boss, __ct__Q3_2nn4boss24PlayLogUploadTaskSettingFv) { ret(c,cafe_records::make_setting(c,true,true)); }
HLE(nn_boss, Initialize__Q3_2nn4boss24PlayLogUploadTaskSettingFv) { ret(c,cafe_records::playlog(c)); }
HLE(nn_boss, SetPlayLogUploadTaskSettingToRecord__Q3_2nn4boss24PlayLogUploadTaskSettingFv) { cafe_records::playlog(c); }
HLE(nn_boss, SetCountryCodeA2__Q3_2nn4boss22PrivateNbdlTaskSettingSFRQ3_2nn4boss15NbdlTaskSettingPCc) { ret(c,cafe_records::nbdl(c,0x81c)); }
HLE(nn_boss, SetLanguageCodeA2__Q3_2nn4boss22PrivateNbdlTaskSettingSFRQ3_2nn4boss15NbdlTaskSettingPCc) { ret(c,cafe_records::nbdl(c,0x818)); }
HLE(nn_boss, SetFileName__Q3_2nn4boss15NbdlTaskSettingFPCc) { ret(c,cafe_records::nbdl(c,0x7f8)); }
HLE(nn_boss, SetOption__Q3_2nn4boss22PrivateNbdlTaskSettingSFRQ3_2nn4boss15NbdlTaskSettingUc) { ret(c,cafe_records::nbdl(c,0x81f)); }
HLE(nn_boss, Initialize__Q3_2nn4boss16RawDlTaskSettingFPCcbT2N21) { ret(c,cafe_records::raw_dl(c)); }
