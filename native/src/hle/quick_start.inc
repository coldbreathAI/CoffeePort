// SPDX-License-Identifier: MPL-2.0
// Volatile launch records. ABI from wut nn/sl/sl_cpp.h and
// nn/sl/LaunchInfoDatabase.h. No system title discovery, files, serialization,
// launch requests, or access to the console's Quick Start database.
// Local policy: four concurrent databases of up to 128 records. A region-only
// initialization starts without system titles. A supplied system table stays
// caller-owned and is consulted by ID, never cleared or modified by this API.
#include <mutex>
namespace cafe_sl {
constexpr uint32_t failure=0xe1800000u; // LEVEL_FATAL, RESULT_MODULE_NN_SL
constexpr uint32_t object_size=0x1c, record=0x818, capacity=128;
constexpr uint32_t reserved=0x2c+capacity*record;
constexpr uint64_t first_id=0x1000000000000000ull;
static std::mutex guard;
static bool writable(uint32_t p, uint32_t bytes) {
    return !(p&3) && cafe_community::output(p,bytes);
}
static bool overlaps(uint32_t a,uint32_t n,uint32_t b,uint32_t m) {
    return n && m && uint64_t(a)<uint64_t(b)+m && uint64_t(b)<uint64_t(a)+n;
}
// Keep only allocation bounds and references here. All entries live in guest
// memory. Validate the guest header on each operation before indexing.
struct Database {
    uint32_t owner=0, base=0, limit=0, table=0, defaults=0, used=0;
    uint32_t begin() const { return base+0x18; }
    uint32_t count() const { return used; }
    void resize(uint32_t n) { used=n; st32(base+12,n); }
    uint64_t next() const { return ld64(base+16); }
    bool valid() const {
        return ld32(owner)==base+16 && ld32(owner+4)==base+12 &&
               ld32(owner+8)==base+8 && ld32(owner+12)==base &&
               ld32(owner+16)==begin() && ld32(owner+20)==table &&
               ld32(owner+24)==defaults && ld32(base)==1 &&
               ld32(base+4)==0x4c494442 && ld32(base+8)==limit &&
               ld32(base+12)==used && used<=limit && next()>=first_id;
    }
    bool separate(uint32_t p,uint32_t bytes) const {
        return !overlaps(p,bytes,owner,object_size) && !overlaps(p,bytes,base,reserved)
            && !overlaps(p,bytes,table,defaults*record);
    }
    uint32_t find(uint64_t id, bool system=false) const {
        const auto n=system?defaults:count(), first=system?table:begin();
        for (unsigned i=0;i<n;++i)
            if (ld64(first+i*record)==id) return first+i*record;
        return 0;
    }
    void clear() {
        std::memset(mem::ptr(begin()),0,limit*record);
        resize(0);
    }
};
static Database slots[4];
static Database* lookup(uint32_t p) {
    for (auto& db:slots) if (p && db.owner==p && db.valid()) return &db;
    return nullptr;
}
static uint32_t reset(uint32_t p) {
    std::lock_guard<std::mutex> lock(guard);
    if (!writable(p,object_size)) return 0;
    for (const auto& db:slots)
        if (db.owner && db.owner!=p && !db.separate(p,object_size)) return 0;
    for (auto& db:slots) if (db.owner==p) {
        std::memset(mem::ptr(db.base),0,reserved);
        db.owner=0;
    }
    std::memset(mem::ptr(p),0,object_size);
    return p;
}
static uint32_t load(Cpu* c,bool custom) {
    const auto p=arg(c,0), max=arg(c,1), table=custom?arg(c,2):0u, defaults=custom?arg(c,3):0u;
    if (!writable(p,object_size) || !max || max>capacity || (!custom && arg(c,2)>2) ||
        defaults>capacity || (defaults && (!table || !cafe_sync::mapped(table,defaults*record) ||
        overlaps(table,defaults*record,p,object_size)))) return failure;
    std::lock_guard<std::mutex> lock(guard);
    if (ld32(p+12)) return failure;
    Database* free_slot=nullptr;
    for (auto& db:slots) {
        if (db.owner && (!db.separate(p,object_size) ||
            overlaps(db.base,reserved,table,defaults*record) ||
            overlaps(db.owner,object_size,table,defaults*record))) return failure;
        if (!db.owner && !free_slot) free_slot=&db;
    }
    if (!free_slot) return failure;
    auto& db=*free_slot;
    if (!db.base) db.base=mem::runtime_alloc(reserved,8);
    if (!writable(db.base,reserved) || overlaps(db.base,reserved,p,object_size) ||
        overlaps(db.base,reserved,table,defaults*record)) return failure;
    db.owner=p; db.limit=max; db.table=table; db.defaults=defaults; db.used=0;
    std::memset(mem::ptr(db.base),0,reserved);
    st32(db.base,1); st32(db.base+4,0x4c494442);
    st32(db.base+8,max); st64(db.base+16,first_id);
    st32(p,db.base+16); st32(p+4,db.base+12); st32(p+8,db.base+8);
    st32(p+12,db.base); st32(p+16,db.begin()); st32(p+20,table); st32(p+24,defaults);
    return 0;
}
static uint64_t add(Cpu* c) {
    const auto src=arg(c,1);
    if (!cafe_sync::mapped(src,record-8)) return 0;
    std::lock_guard<std::mutex> lock(guard);
    auto db=lookup(arg(c,0));
    if (!db || db->count()==db->limit) return 0;
    auto id=db->next();
    while (id!=UINT64_MAX && (db->find(id) || db->find(id,true))) ++id;
    if (id==UINT64_MAX) return 0;
    const auto n=db->count(), dst=db->begin()+n*record;
    std::memmove(mem::ptr(dst+8),mem::ptr(src),record-8);
    st64(dst,id);
    db->resize(n+1);
    st64(db->base+16,id+1);
    return id;
}
static uint32_t remove(Cpu* c) {
    std::lock_guard<std::mutex> lock(guard);
    auto db=lookup(arg(c,0));
    auto pos=db?db->find(arg64(c,5)):0u;
    if (!pos) return failure;
    auto n=db->count()-1, last=db->begin()+n*record;
    if (pos!=last) std::memmove(mem::ptr(pos),mem::ptr(pos+record),last-pos);
    std::memset(mem::ptr(last),0,record);
    db->resize(n);
    return 0;
}
static uint32_t get(Cpu* c) {
    const auto dst=arg(c,1);
    const auto id=arg64(c,5);
    std::lock_guard<std::mutex> lock(guard);
    auto db=lookup(arg(c,0));
    if (!db || !db->separate(dst,record-8) || !cafe_community::output(dst,record-8)) return failure;
    auto pos=db->find(id);
    if (!pos) pos=db->find(id,true);
    if (!pos) return failure;
    std::memcpy(mem::ptr(dst),mem::ptr(pos+8),record-8);
    return 0;
}
static uint32_t list(Cpu* c) {
    const auto dst=arg(c,1);
    std::lock_guard<std::mutex> lock(guard);
    auto db=lookup(arg(c,0));
    if (!db) return 0;
    auto n=db->count();
    if (n>arg(c,2)) n=arg(c,2);
    if (!n || !db->separate(dst,n*record) || !cafe_community::output(dst,n*record)) return 0;
    std::memcpy(mem::ptr(dst),mem::ptr(db->begin()),n*record);
    return n;
}
// WUT's selector and manager constructors take references stored in adjacent
// guest words. Preserve caller-provided virtual method tables.
static uint32_t construct(Cpu* c, unsigned fields, bool methods=true) {
    const auto p=arg(c,0);
    if (!writable(p,4*(fields+methods))) return 0;
    std::memset(mem::ptr(p),0,4*fields);
    return p;
}
static uint32_t bind(Cpu* c,unsigned fields, unsigned present, bool methods=true) {
    const auto p=arg(c,0), sp=c->r[1];
    if (!writable(p,4*(fields+methods)) || (present==8 &&
        ((sp&3) || !cafe_sync::mapped(sp,12)))) return failure;
    uint32_t args[8]{};
    for (unsigned i=0;i<present;++i) {
        args[i]=i==7?ld32(sp+8):arg(c,i+1);
        if ((args[i]&3) || !cafe_sync::mapped(args[i],4)) return failure;
    }
    for (unsigned i=0;i<fields;++i) st32(p+4*i,args[i]);
    return 0;
}
}
HLE(nn_sl, __ct__Q3_2nn2sl18LaunchInfoDatabaseFv) { ret(c,cafe_sl::reset(arg(c,0))); }
HLE(nn_sl, Finalize__Q3_2nn2sl18LaunchInfoDatabaseFv) { cafe_sl::reset(arg(c,0)); }
HLE(nn_sl, Clear__Q3_2nn2sl18LaunchInfoDatabaseFv) {
    std::lock_guard<std::mutex> lock(cafe_sl::guard);
    if (auto db=cafe_sl::lookup(arg(c,0))) db->clear();
}
HLE(nn_sl, LoadInitial__Q3_2nn2sl18LaunchInfoDatabaseFUiQ3_2nn2sl6Region) { ret(c,cafe_sl::load(c,false)); }
HLE(nn_sl, __CPR84__LoadInitial__Q3_2nn2sl18LaunchInfoDatabaseFUiPCQ4_2nn2slJ22J5EntryT1) { ret(c,cafe_sl::load(c,true)); }
HLE(nn_sl, Register__Q3_2nn2sl18LaunchInfoDatabaseFRCQ3_2nn2sl10LaunchInfo) { ret64(c,cafe_sl::add(c)); }
HLE(nn_sl, Unregister__Q3_2nn2sl18LaunchInfoDatabaseFUL) { ret(c,cafe_sl::remove(c)); }
HLE(nn_sl, GetLaunchInfoById__Q3_2nn2sl18LaunchInfoDatabaseCFPQ3_2nn2sl10LaunchInfoUL) { ret(c,cafe_sl::get(c)); }
HLE(nn_sl, __CPR86__ListLaunchInfos__Q3_2nn2sl18LaunchInfoDatabaseCFPQ4_2nn2slJ26J5EntryUi) { ret(c,cafe_sl::list(c)); }
HLE(nn_sl, GetCurrentId__Q3_2nn2sl18LaunchInfoDatabaseCFv) {
    std::lock_guard<std::mutex> lock(cafe_sl::guard);
    const auto db=cafe_sl::lookup(arg(c,0));
    ret64(c,db?db->next():0);
}
HLE(nn_sl, GetEntryCount__Q3_2nn2sl18LaunchInfoDatabaseCFv) {
    std::lock_guard<std::mutex> lock(cafe_sl::guard);
    const auto db=cafe_sl::lookup(arg(c,0));
    ret(c,db?db->count():0);
}
HLE(nn_sl, Initialize__Q3_2nn2sl12CacheManagerFRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfoRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationT1) { ret(c,cafe_sl::bind(c,3,3,false)); }
HLE(nn_sl, __ct__Q3_2nn2sl12CacheManagerFv) { ret(c,cafe_sl::construct(c,3,false)); }
HLE(nn_sl, Initialize__Q3_2nn2sl9ConditionFRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl22IUpdatePackageAccessorRQ3_2nn2sl20ISerializer__tm__2_LRQ3_2nn2sl13ITimeAccessor) { cafe_sl::bind(c,4,4); }
HLE(nn_sl, __ct__Q3_2nn2sl9ConditionFv) { ret(c,cafe_sl::construct(c,4)); }
HLE(nn_sl, Initialize__Q3_2nn2sl10DrcManagerFRQ3_2nn2sl12ITransferrerRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl13ITimeAccessor) { ret(c,cafe_sl::bind(c,3,3)); }
HLE(nn_sl, __ct__Q3_2nn2sl10DrcManagerFv) { ret(c,cafe_sl::construct(c,3)); }
HLE(nn_sl, Initialize__Q3_2nn2sl26KillerNotificationSelectorFRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IKillerNotificationAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl13ITimeAccessor) { cafe_sl::bind(c,8,7); }
HLE(nn_sl, Initialize__Q3_2nn2sl26KillerNotificationSelectorFRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IKillerNotificationAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl13ITimeAccessorRQ3_2nn2sl40IKillerNotificationTransferRecordManager) { cafe_sl::bind(c,8,8); }
HLE(nn_sl, __ct__Q3_2nn2sl26KillerNotificationSelectorFv) { ret(c,cafe_sl::construct(c,8)); }
HLE(nn_sl, Initialize__Q3_2nn2sl29QuickStartApplicationSelectorFRQ3_2nn2sl26IPreferentialTitleAccessorRQ3_2nn2sl21IDefaultTitleAccessorRQ3_2nn2sl18IWhiteListAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl16ISettingAccessor) { cafe_sl::bind(c,6,5); }
HLE(nn_sl, Initialize__Q3_2nn2sl29QuickStartApplicationSelectorFRQ3_2nn2sl26IPreferentialTitleAccessorRQ3_2nn2sl21IDefaultTitleAccessorRQ3_2nn2sl18IWhiteListAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl18IBlackListAccessor) { cafe_sl::bind(c,6,6); }
HLE(nn_sl, __ct__Q3_2nn2sl29QuickStartApplicationSelectorFv) { ret(c,cafe_sl::construct(c,6)); }
HLE(nn_sl, Initialize__Q3_2nn2sl11DataCreatorFRQ3_2nn2sl17IIconInfoAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl15ITitleIconCache) { ret(c,cafe_sl::bind(c,4,4)); }
HLE(nn_sl, __ct__Q3_2nn2sl11DataCreatorFv) { ret(c,cafe_sl::construct(c,4)); }
