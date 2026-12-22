// SPDX-License-Identifier: MPL-2.0
// Local value objects only. Layout and result fields follow Decaf's Cafe
// nn_boss titleid, taskid, dataname, task and tasksetting definitions.
// No service registration, transfer, account lookup or change to host policy.
namespace cafe_records {
constexpr uint32_t ok=0x00200080u, invalid=0xc0203780u;
static bool readable(uint32_t p, uint32_t size=8) {
    return !(p&3) && cafe_sync::mapped(p,size);
}
static uint32_t target(uint32_t p, uint32_t size) {
    if (!p) p=mem::runtime_alloc(size,8);
    return !(p&3) && writable_buffer(p,size) ? p : 0;
}
static uint64_t value(Cpu* c) {
    auto p=arg(c,0);
    return readable(p)?ld64(p):0;
}
static uint32_t title(Cpu* c,uint64_t id) {
    auto p=target(arg(c,0),8);
    if (p) st64(p,id);
    return p;
}
static bool equal(Cpu* c) {
    auto a=arg(c,0), b=arg(c,1);
    if (!readable(a) || !readable(b)) return false;
    auto first=ld64(a), second=ld64(b);
    uint64_t mask=(first & 0x2000000000ull) ? 0xffffff00ffffffffull : ~uint64_t(0);
    return ((first^second)&mask)==0;
}
enum class Op { Empty, Copy, Assign, String, Equal, Different, Pointer };
template<unsigned N>
static uint32_t name(Cpu* c, Op op) {
    auto p=arg(c,0), src=arg(c,1);
    if (op==Op::Pointer) {
        return cafe_sync::mapped(p,N) && std::memchr(mem::ptr(p),0,N) ? p : 0;
    }
    if (op==Op::Equal || op==Op::Different) {
        if (!cafe_sync::mapped(p,N)) return 0;
        for (unsigned i=0;i<N;++i) {
            if (!cafe_sync::mapped(src,i+1)) return 0;
            auto ch=ld8(p+i);
            if (ch!=ld8(src+i)) return op==Op::Different;
            if (!ch) break;
        }
        return op==Op::Equal;
    }
    uint8_t bytes[N]{};
    if (op==Op::Copy) {
        if (!cafe_sync::mapped(src,N)) return 0;
        std::memcpy(bytes,mem::ptr(src),N);
    } else if (op!=Op::Empty) {
        for (unsigned i=0;i<N-1;++i) {
            if (!cafe_sync::mapped(src,i+1)) return 0;
            bytes[i]=ld8(src+i);
            if (!bytes[i]) break;
        }
    }
    if (!p && op!=Op::Assign) p=mem::runtime_alloc(N,4);
    if (!writable_buffer(p,N)) return 0;
    std::memcpy(mem::ptr(p),bytes,N);
    return p;
}
static uint32_t init(Cpu* c, unsigned form) {
    const auto p=arg(c,0), src=arg(c,form==2?2:1);
    auto account=form==1?arg(c,2):0u;
    if (form==2 && arg(c,1)) {
        if (arg(c,1)!=1 && arg(c,1)!=0xfe) return invalid;
        account=local_persistent_id;
    }
    if ((p&3) || !writable_buffer(p,0x20)) return invalid;
    uint8_t name[8]{};
    for (unsigned i=0;i<8;++i) {
        if (!cafe_sync::mapped(src,i+1)) return invalid;
        name[i]=ld8(src+i);
        if (!name[i]) break;
    }
    if (name[7]) return invalid;
    st32(p,account);
    std::memcpy(mem::ptr(p+8),name,8);
    return ok;
}
static uint32_t setting(Cpu* c, unsigned off) {
    const auto p=arg(c,0), n=arg(c,1);
    if ((p&3) || !writable_buffer(p,0x1000)) return invalid;
    switch(off) {
    case 0:
        // Leave the caller's virtual table at +0x1000 intact.
        std::memset(mem::ptr(p),0,0x1000);
        st8(p+0x2a,125); st32(p+0x30,28800); st64(p+0x38,7776000);
        break;
    case 1: st8(p+0x2c,(ld8(p+0x2c)&0xfd) | (n?2:0)); break;
    case 0x2a: case 0x2c: st8(p+off,uint8_t(n)); break;
    case 0x2e: st16(p+off,uint16_t(n)); break;
    case 0x30: st32(p+off,n); break;
    case 0x38: st64(p+off,arg64(c,5)); break;
    default: return invalid;
    }
    return ok;
}
}
HLE(nn_boss, __ct__Q3_2nn4boss7TitleIDFUL) { ret(c,cafe_records::title(c,arg64(c,5))); }
HLE(nn_boss, __ct__Q3_2nn4boss7TitleIDFv) { ret(c,cafe_records::title(c,0)); }
HLE(nn_boss, __ct__Q3_2nn4boss7TitleIDFRCQ3_2nn4boss7TitleID) {
    auto p=arg(c,1);
    ret(c,cafe_records::readable(p)?cafe_records::title(c,ld64(p)):0u);
}
HLE(nn_boss, GetValue__Q3_2nn4boss7TitleIDCFv) { ret64(c,cafe_records::value(c)); }
HLE(nn_boss, GetTitleId__Q3_2nn4boss7TitleIDCFv) { ret(c,uint32_t(cafe_records::value(c))); }
HLE(nn_boss, GetTitleCode__Q3_2nn4boss7TitleIDCFv) { ret(c,uint32_t(cafe_records::value(c))); }
HLE(nn_boss, GetUniqueId__Q3_2nn4boss7TitleIDCFv) { ret(c,(cafe_records::value(c)>>8)&0xffff); }
HLE(nn_boss, IsValid__Q3_2nn4boss7TitleIDCFv) { ret(c,cafe_records::value(c)!=0); }
HLE(nn_boss, __eq__Q3_2nn4boss7TitleIDCFRCQ3_2nn4boss7TitleID) { ret(c,cafe_records::equal(c)); }
HLE(nn_boss, __ne__Q3_2nn4boss7TitleIDCFRCQ3_2nn4boss7TitleID) { ret(c,!cafe_records::equal(c)); }
HLE(nn_boss, Initialize__Q3_2nn4boss4TaskFPCc) { ret(c,cafe_records::init(c,0)); }
HLE(nn_boss, Initialize__Q3_2nn4boss4TaskFPCcUi) { ret(c,cafe_records::init(c,1)); }
HLE(nn_boss, Initialize__Q3_2nn4boss4TaskFUcPCc) { ret(c,cafe_records::init(c,2)); }
HLE(nn_boss, GetAccountID__Q3_2nn4boss4TaskCFv) {
    auto p=arg(c,0);
    ret(c,cafe_records::readable(p,0x20)?ld32(p):0u);
}
HLE(nn_boss, InitializeSetting__Q3_2nn4boss11TaskSettingFv) { cafe_records::setting(c,0); }
HLE(nn_boss, SetRunPermissionInParentalControlRestriction__Q3_2nn4boss11TaskSettingFb) { cafe_records::setting(c,1); }
HLE(nn_boss, SetIntervalSecForShortSpanRetry__Q3_2nn4boss18PrivateTaskSettingSFRQ3_2nn4boss11TaskSettingUs) { ret(c,cafe_records::setting(c,0x2e)); }
HLE(nn_boss, SetIntervalSec__Q3_2nn4boss18PrivateTaskSettingSFRQ3_2nn4boss11TaskSettingUi) { ret(c,cafe_records::setting(c,0x30)); }
HLE(nn_boss, SetLifeTimeSec__Q3_2nn4boss18PrivateTaskSettingSFRQ3_2nn4boss11TaskSettingUL) { ret(c,cafe_records::setting(c,0x38)); }
HLE(nn_boss, SetPermission__Q3_2nn4boss18PrivateTaskSettingSFRQ3_2nn4boss11TaskSettingUc) { ret(c,cafe_records::setting(c,0x2c)); }
HLE(nn_boss, SetPriority__Q3_2nn4boss18PrivateTaskSettingSFRQ3_2nn4boss11TaskSettingQ3_2nn4boss12TaskPriority) { ret(c,cafe_records::setting(c,0x2a)); }
HLE(nn_boss, __as__Q3_2nn4boss6TaskIDFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Assign)); }
HLE(nn_boss, __as__Q3_2nn4boss8DataNameFPCc) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Assign)); }
HLE(nn_boss, __ct__Q3_2nn4boss6TaskIDFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::String)); }
HLE(nn_boss, __ct__Q3_2nn4boss6TaskIDFRCQ3_2nn4boss6TaskID) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Copy)); }
HLE(nn_boss, __ct__Q3_2nn4boss6TaskIDFv) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Empty)); }
HLE(nn_boss, __ct__Q3_2nn4boss8DataNameFPCc) { ret(c,cafe_records::name<32>(c,cafe_records::Op::String)); }
HLE(nn_boss, __ct__Q3_2nn4boss8DataNameFRCQ3_2nn4boss8DataName) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Copy)); }
HLE(nn_boss, __ct__Q3_2nn4boss8DataNameFv) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Empty)); }
HLE(nn_boss, __eq__Q3_2nn4boss6TaskIDCFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Equal)); }
HLE(nn_boss, __eq__Q3_2nn4boss6TaskIDCFRCQ3_2nn4boss6TaskID) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Equal)); }
HLE(nn_boss, __eq__Q3_2nn4boss8DataNameCFPCc) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Equal)); }
HLE(nn_boss, __eq__Q3_2nn4boss8DataNameCFRCQ3_2nn4boss8DataName) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Equal)); }
HLE(nn_boss, __ne__Q3_2nn4boss6TaskIDCFPCc) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Different)); }
HLE(nn_boss, __ne__Q3_2nn4boss6TaskIDCFRCQ3_2nn4boss6TaskID) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Different)); }
HLE(nn_boss, __ne__Q3_2nn4boss8DataNameCFPCc) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Different)); }
HLE(nn_boss, __ne__Q3_2nn4boss8DataNameCFRCQ3_2nn4boss8DataName) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Different)); }
HLE(nn_boss, __opPCc__Q3_2nn4boss6TaskIDCFv) { ret(c,cafe_records::name<8>(c,cafe_records::Op::Pointer)); }
HLE(nn_boss, __opPCc__Q3_2nn4boss8DataNameCFv) { ret(c,cafe_records::name<32>(c,cafe_records::Op::Pointer)); }
#include "background_parameters.inc"
