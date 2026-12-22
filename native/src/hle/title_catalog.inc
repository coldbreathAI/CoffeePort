// SPDX-License-Identifier: MPL-2.0
// One guest title, one virtual device. Queries cannot see another game or
// enumerate host paths. Update and DLC records are never synthesized.
#ifdef __SWITCH__
extern "C" const unsigned long long nexo_title_id;
#endif
namespace title_catalog {
#ifdef __SWITCH__
inline uint64_t id() { return nexo_title_id; }
#else
inline uint64_t id() { return 0x0005000012345600ull; } // host fixture
#endif
constexpr uint32_t invalid=uint32_t(-0x40005), unsupported=uint32_t(-0x40007);
constexpr uint32_t app=0x80000000u, record_size=0x61;
uint32_t unique() { return uint32_t(id()>>8)&0xfffff; }
bool mlc(uint32_t p, bool indexed=false) {
    const char* text=indexed ? "mlc01" : "mlc";
    for (unsigned i=0;;i++) {
        if (!cafe_sync::mapped(p+i,1) || ld8(p+i)!=uint8_t(text[i])) return false;
        if (!text[i]) return true;
    }
}
bool type(uint32_t d) { return d==1 || d==3 || d>=5; }
void title(uint32_t p) {
    char path[56]{};
    auto tid=id();
    std::snprintf(path,sizeof(path),"/vol/storage_mlc01/usr/title/%08x/%08x",uint32_t(tid>>32),uint32_t(tid));
    std::memset(mem::ptr(p),0,record_size);
    st64(p,tid);
    std::memcpy(mem::ptr(p+12),path,sizeof(path));
    st32(p+0x44,app);
    std::memcpy(mem::ptr(p+0x56),"mlc01",6);
}
void info(Cpu* c, uint64_t tid, uint32_t p) {
    if (arg(c,0)!=1 || !writable_buffer(p,record_size)) { ret(c,invalid); return; }
    if (tid!=id()) { ret(c,uint32_t(-0x4000b)); return; }
    title(p); ret(c,0);
}
void list(Cpu* c, unsigned first, bool match) {
    auto count=arg(c,first), p=arg(c,first+1), size=arg(c,first+2);
    if (arg(c,0)!=1 || !idle_policy::buffer(count) ||
        (match && (size<record_size || !writable_buffer(p,record_size) ||
                   (p<count+4 && count<p+record_size)))) {
        ret(c,invalid); return;
    }
    if (match) title(p);
    st32(count,match);
    ret(c,0);
}
void devices(Cpu* c) {
    auto count=arg(c,1), p=arg(c,2);
    constexpr uint32_t size=0x31b;
    if (arg(c,0)!=1 || !idle_policy::buffer(count) || arg(c,3)<size ||
        !writable_buffer(p,size) || (p<count+4 && count<p+size)) {
        ret(c,invalid); return;
    }
    std::memset(mem::ptr(p),0,size);
    std::memcpy(mem::ptr(p),"mlc",4);
    std::memcpy(mem::ptr(p+0x88),"wfs",4);
    std::memcpy(mem::ptr(p+0x90),"/vol/storage_mlc01",19);
    st32(p+0x317,1);
    st32(count,1);
    ret(c,0);
}
}
HLE(coreinit, MCP_GetSystemVersion) {
    const auto p=arg(c,1);
    if (arg(c,0)!=1 || !idle_policy::buffer(p,0x10)) return ret(c,title_catalog::invalid);
    // Virtual 5.5.5 compatibility profile. The reported region follows the
    // same product-area precedence as MCP_GetSysProdSettings.
#ifdef __SWITCH__
    const auto mask=nexo_region&0x77;
#else
    constexpr uint32_t mask=4;
#endif
    const char area=(!mask || (mask&4))?'E':(mask&2)?'U':(mask&1)?'J':
                    (mask&16)?'C':(mask&32)?'K':'T';
    st32(p,5); st32(p+4,5); st32(p+8,5); st32(p+12,uint32_t(area)<<24);
    ret(c,0);
}
HLE(coreinit, MCP_GetTitleId) {
    auto p=arg(c,1);
    if (arg(c,0)!=1 || !idle_policy::buffer(p,8)) { ret(c,title_catalog::invalid); return; }
    st64(p,title_catalog::id()); ret(c,0);
}
HLE(coreinit, MCP_GetOwnTitleInfo) { title_catalog::info(c,title_catalog::id(),arg(c,1)); }
HLE(coreinit, MCP_GetTitleInfo) { title_catalog::info(c,arg64(c,5),arg(c,4)); }
HLE(coreinit, MCP_GetTitleInfoByTitleAndDevice) {
    const auto device=arg(c,4);
    if (arg(c,0)!=1 || !cafe_sync::mapped(device,1) || !writable_buffer(arg(c,5),title_catalog::record_size))
        return ret(c,title_catalog::invalid);
    if (!title_catalog::mlc(device) && !title_catalog::mlc(device,true)) return ret(c,uint32_t(-0x4000b));
    title_catalog::info(c,arg64(c,5),arg(c,5));
}
HLE(coreinit, MCP_GetErrorCodeForViewer) {
    // Only MCP group 4 has an associated viewer code. The low word is signed.
    const auto error=arg(c,0);
    if (int32_t(error)>=0 || ((~error>>16)&0x3ff)!=4) return ret(c,1629999);
    ret(c,uint32_t(1620000-int16_t(error)));
}
HLE(coreinit, MCP_GetSystemMode) {
    if (arg(c,0)!=1 || !idle_policy::buffer(arg(c,1))) { ret(c,title_catalog::invalid); return; }
    st32(arg(c,1),0); ret(c,0);
}
HLE(coreinit, MCP_DeviceList) { title_catalog::devices(c); }
HLE(coreinit, MCP_FullDeviceList) { title_catalog::devices(c); }
HLE(coreinit, MCP_TitleCount) { ret(c,arg(c,0)==1 ? 1 : title_catalog::invalid); }
HLE(coreinit, MCP_TitleList) { title_catalog::list(c,1,true); }
HLE(coreinit, MCP_TitleListByDevice) { title_catalog::list(c,2,title_catalog::mlc(arg(c,1))); }
HLE(coreinit, MCP_TitleListByDeviceType) { title_catalog::list(c,2,title_catalog::type(arg(c,1))); }
HLE(coreinit, MCP_TitleListByAppType) { title_catalog::list(c,2,arg(c,1)==title_catalog::app); }
HLE(coreinit, MCP_TitleListByAppAndDevice) {
    title_catalog::list(c,3,arg(c,1)==title_catalog::app && title_catalog::mlc(arg(c,2)));
}
HLE(coreinit, MCP_TitleListByAppAndDeviceType) {
    title_catalog::list(c,3,arg(c,1)==title_catalog::app && title_catalog::type(arg(c,2)));
}
HLE(coreinit, MCP_TitleListByUniqueId) { title_catalog::list(c,2,arg(c,1)==title_catalog::unique()); }
HLE(coreinit, MCP_TitleListByUniqueIdAndIndexedDeviceAndAppType) {
    title_catalog::list(c,5,arg(c,1)==title_catalog::unique() && title_catalog::mlc(arg(c,2),true)
                        && arg(c,3)==0 && arg(c,4)==title_catalog::app);
}
