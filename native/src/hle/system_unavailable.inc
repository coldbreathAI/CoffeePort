// SPDX-License-Identifier: MPL-2.0
// No IOS node is exposed by this profile. The typed system services use
// their own handles. A failed submission cannot schedule an IOS completion.
namespace raw_ios {
uint32_t open(Cpu* c) {
    uint32_t path=arg(c,0);
    if (arg(c,1)>3) return uint32_t(-16);
    for (uint32_t i=0;i<64;i++) {
        if (!cafe_sync::mapped(path+i,1)) return uint32_t(-29);
        if (!ld8(path+i)) return i ? uint32_t(-6) : uint32_t(-29);
    }
    return uint32_t(-23);
}
constexpr uint32_t invalid_handle=uint32_t(-28);
}
HLE(coreinit, IOS_Open) { ret(c,raw_ios::open(c)); }
HLE(coreinit, IOS_OpenAsync) { ret(c,raw_ios::open(c)); }
HLE(coreinit, IOS_Close) { ret(c,raw_ios::invalid_handle); }
HLE(coreinit, IOS_CloseAsync) { ret(c,raw_ios::invalid_handle); }
HLE(coreinit, IOS_Ioctl) { ret(c,raw_ios::invalid_handle); }
HLE(coreinit, IOS_IoctlAsync) { ret(c,raw_ios::invalid_handle); }
HLE(coreinit, IOS_Ioctlv) { ret(c,raw_ios::invalid_handle); }
HLE(coreinit, IOS_IoctlvAsync) { ret(c,raw_ios::invalid_handle); }
// WUT BSPError values for a board without exposed devices.
HLE(coreinit, bspGetConsoleTypeRaw) { ret(c,0x1000); }
HLE(coreinit, bspGetEntityVersion) { ret(c,1); }
HLE(coreinit, bspInitialize) { ret(c,1); }
HLE(coreinit, bspInitializeShimInterface) { ret(c,0x400); }
HLE(coreinit, bspQuery) { ret(c,0x1000); }
HLE(coreinit, bspRead) { ret(c,0x8000); }
HLE(coreinit, bspWrite) { ret(c,0x10000); }
HLE(coreinit, bspShutdown) { ret(c,1); }
// Reject operations that require an installable system, physical drive
// or diagnostic upload. Do not retain, inspect or modify the payload.
HLE(coreinit, MCP_ChangeEcoSettings) { ret(c,title_catalog::unsupported); }
HLE(coreinit, MCP_CompatLoadAVFile) { ret(c,title_catalog::unsupported); }
HLE(coreinit, MCP_InstallGetInfo) { ret(c,title_catalog::unsupported); }
// The single virtual MLC has no installation jobs. A status query can
// distinguish an idle installer from a failed request to modify storage.
HLE(coreinit, MCP_InstallGetProgress) {
    const auto p = arg(c,1);
    if (arg(c,0)!=1 || !writable_buffer(p,0x24)) { ret(c,title_catalog::invalid); return; }
    std::memset(mem::ptr(p),0,0x24);
    ret(c,0);
}
HLE(coreinit, MCP_InstallGetTargetDevice) {
    const auto p = arg(c,1);
    if (arg(c,0)!=1 || !writable_buffer(p,4)) { ret(c,title_catalog::invalid); return; }
    st32(p,0);
    ret(c,0);
}
HLE(coreinit, MCP_InstallSetTargetDevice) {
    if (arg(c,0)!=1 || arg(c,1)>1) { ret(c,title_catalog::invalid); return; }
    ret(c,arg(c,1) ? title_catalog::unsupported : 0);
}
HLE(coreinit, MCP_InstallSetTargetUsb) { ret(c,title_catalog::unsupported); }
HLE(coreinit, MCP_InstallTitleAbort) { ret(c,title_catalog::unsupported); }
HLE(coreinit, MCP_InstallTitleAsync) { ret(c,title_catalog::unsupported); }
HLE(coreinit, MCP_TriggerCrashLogCollection) { ret(c,title_catalog::unsupported); }
HLE(coreinit, MCP_UninstallTitleAsync) { ret(c,title_catalog::unsupported); }
