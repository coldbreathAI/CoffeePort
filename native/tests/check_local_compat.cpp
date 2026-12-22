// SPDX-License-Identifier: MPL-2.0
// Guest-side ABI checks. Only the first 96 KiB of MEM2 are required.
#include <algorithm>
#include <cassert>
#include <cstring>
#include <string_view>
#include <thread>
#define NEXO_GENERIC 1
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/local_services.cpp"
#include "../src/hle/offline_olv.cpp"
#include "../src/hle/peripheral_services.inc"
#include "../src/hle/lzma_records.inc"
#include "../src/hle/lzma_buffer.inc"
#include "../src/hle/lzma_stream.inc"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
static std::atomic<unsigned> released{}, resumed{};
static std::atomic<bool> cancelWait{};
void threads::block_begin() { ++released; }
void threads::block_end() { ++resumed; }
extern "C" void imp_coreinit_OSTestThreadCancel(Cpu*) {
    if (cancelWait.exchange(false)) throw GuestExit{UINT32_MAX};
}
extern "C" void imp_coreinit_OSInitEvent(Cpu* c) {
    assert(!arg(c,1) && arg(c,2)==1);
    st32(arg(c,0),0x65566e54);
}
extern "C" void imp_coreinit_OSGetTime(Cpu*) { std::abort(); }
extern "C" void imp_coreinit_OSTicksToCalendarTime(Cpu*) { std::abort(); }
uint32_t mem::runtime_alloc(uint32_t n, uint32_t align) {
    static uint32_t pos=mem::kMem2Start+0x14000;
    auto p=(pos+align-1)&~(align-1);
    assert(n<=0x1000 && p+n<=mem::kMem2Start+0x18000);
    pos=p+n;
    return p;
}
void mem::write_cstr(uint32_t, const std::string&, uint32_t) { std::abort(); }

constexpr uint32_t base = mem::kMem2Start, bytes = 0x30000, stack = base + 0x8000;
constexpr uint32_t sentinel = 0xa5a5a5a5u, error = 0xa0000000u, out = base + 0x104;
constexpr uint32_t callback = 0x02001000;
unsigned completions = 0;
static bool secondDecoder;
static unsigned attached,detached,keyCount;
static uint16_t lastText;
static uint32_t keyScratch;
static bool exitOnKey;

PpcFunc dispatch::lookup(uint32_t fn) {
    return fn == callback || fn == callback + 4 || fn==callback+12 || fn==callback+16 || fn==callback+20 || fn==callback+24 || fn==callback+28 ? +[](Cpu*) { std::abort(); } : nullptr;
}

uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    if(fn>=callback+20&&fn<=callback+28){
        assert(args.size()==1&&!ld8(*args.begin()));
        if(fn==callback+20)++attached;
        else if(fn==callback+24)++detached;
        else{
            ++keyCount;
            keyScratch=*args.begin();
            lastText=ld16(*args.begin()+12);
            usb_session::poll_keys(c);
            if(exitOnKey)throw GuestExit{42};
        }
        c->r[3]=0x1234;c->r[4]=0xdeadbeefu;
        return 0;
    }
    if (args.size()==2 && *args.begin()==base+0x300) {
        auto n=args.begin()[1];
        ++completions;
        if(fn==callback) {
            assert(n<=0x7800);
            if(secondDecoder)return n==4096 ? base+0x20000 : base+0x16000;
            return n==4096 ? base+0x11000 : base+0x9000;
        }
        assert(fn==callback+4&&(n==base+0x9000||n==base+0x11000||n==base+0x16000||n==base+0x20000));
        return 0;
    }
    if (args.size()==1 && (fn==callback || fn==callback+4)) {
        assert(*args.begin()==(fn==callback?128u:out+0x600));
        ++completions;
        return out+0x600;
    }
    if (fn==callback+12) {
        assert(args.size()==3 && args.begin()[0]==3 && args.begin()[1]==0 && args.begin()[2]==out);
        ++completions;
        return 0;
    }
    if (fn==callback+16) {
        assert(args.size()==2 && ld32(args.begin()[0])==0 && args.begin()[1]==out);
        ++completions;
        return 0;
    }
    if (fn==callback+4) {
        assert(args.size()==2 && args.begin()[0]==0 && args.begin()[1]==out);
        ++completions;
        return 0;
    }
    assert(fn == callback && args.size() == 2);
    const auto* v = args.begin();
    assert(v[1] == out && v[0] >= c->r[1]+8 && v[0] < stack && ld32(v[0]) == error);
    st32(v[1],ld32(v[0]));
    ++completions;
    return 42;
}

static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args = {}, uint32_t sp = stack) {
    Cpu cpu{};
    std::copy(args.begin(),args.end(),cpu.r + 3);
    cpu.r[1] = sp;
    fn(&cpu);
    assert(cpu.r[1] == sp);
    return cpu.r[3];
}

static void guest_catalog() {
    uint32_t a=out+16, t=out+40;
    assert(call(imp_sysapp_SYSSwitchToBrowser,{0xffffffff})==~0u);
    assert(call(imp_nn_cmpt_CMPTGetDataSize,{out})==~0u && ld32(out)==sentinel);
    assert(!call(imp_nn_cmpt_CMPTAcctSetScreenType,{1}));
    assert(call(imp_nn_cmpt_CMPTAcctSetScreenType,{4})==~0u);
    assert(!call(imp_nn_cmpt_CMPTCheckScreenState));
    call(imp_avm_AVMSetTVEnable,{0});
    assert(call(imp_nn_cmpt_CMPTCheckScreenState)==~0u);
    call(imp_avm_AVMSetTVEnable,{1});
    assert(!call(imp_coreinit_MCP_GetTitleId,{1,a}) && ld64(a)==title_catalog::id());
    assert(call(imp_coreinit_MCP_TitleList,{1,out,t,0x60})!=0 && ld32(out)==sentinel);
    assert(!call(imp_coreinit_MCP_TitleList,{1,out,t,0x61}) && ld32(out)==1);
    assert(ld64(t)==title_catalog::id() && ld32(t+0x44)==0x80000000 && ld8(t+0x61)==0xa5);
    assert(!call(imp_coreinit_MCP_TitleListByDeviceType,{1,4,out,t,0x61}) && !ld32(out));
    assert(!call(imp_coreinit_MCP_GetTitleInfo,{1,0,ld32(a),ld32(a+4),t}));
    auto info=imp_coreinit_MCP_GetTitleInfoByTitleAndDevice;
    assert(!call(info,{1,0,ld32(a),ld32(a+4),t+0x56,t}) && ld64(t)==title_catalog::id());
    assert(call(info,{1,0,ld32(a),ld32(a+4),t+12,t})==uint32_t(-0x4000b));
    assert(call(info,{1,0,ld32(a),ld32(a+4),0,t})==title_catalog::invalid);
    assert(call(imp_coreinit_MCP_GetErrorCodeForViewer,{title_catalog::invalid})==1620005);
    assert(call(imp_coreinit_MCP_GetErrorCodeForViewer,{uint32_t(-1)})==1629999);
    assert(call(imp_coreinit_MCP_GetTitleInfo,{1,0,ld32(a),ld32(a+4)+1,t})!=0);
    assert(call(imp_coreinit_MCP_InstallTitleAsync,{1,t,a})==uint32_t(-0x40007));
    const auto job = out+0x100;
    const auto version=job+0x80;
    assert(call(imp_coreinit_MCP_GetSystemVersion,{0,version})==title_catalog::invalid && ld32(version)==sentinel);
    assert(call(imp_coreinit_MCP_GetSystemVersion,{1,mem::kMem2End-4})==title_catalog::invalid);
    assert(!call(imp_coreinit_MCP_GetSystemVersion,{1,version}));
    assert(ld32(version)==5 && ld32(version+4)==5 && ld32(version+8)==5);
    assert(ld8(version+12)=='E' && !ld8(version+15) && ld8(version+16)==0xa5);
    assert(call(imp_coreinit_MCP_InstallGetProgress,{0,job})==title_catalog::invalid && ld32(job)==sentinel);
    assert(!call(imp_coreinit_MCP_InstallGetProgress,{1,job}) && !ld32(job) && !ld32(job+32) && ld32(job+36)==sentinel);
    assert(!call(imp_coreinit_MCP_InstallSetTargetDevice,{1,0}));
    assert(call(imp_coreinit_MCP_InstallSetTargetDevice,{1,1})==title_catalog::unsupported);
    assert(call(imp_coreinit_MCP_InstallSetTargetDevice,{1,2})==title_catalog::invalid);
    assert(!call(imp_coreinit_MCP_InstallGetTargetDevice,{1,job+36}) && !ld32(job+36));
    assert(call(imp_coreinit_IOS_Open,{t+12,1})==uint32_t(-6));
    assert(call(imp_coreinit_IOS_IoctlAsync,{0,0,t,32,a,8,callback,0})==uint32_t(-28));
    assert(ld64(a)==title_catalog::id() && completions==0);
    assert(call(imp_coreinit_bspWrite,{out,0,t,1,a})==0x10000);
    call(imp_nn_acp_ACPTurnOnDrcLed,{0,7});
    call(imp_nn_acp_ACPGetDrcLedStatusOfPattern,{a+8,7});
    assert(ld32(a+8)==0x01a5a5a5);
    call(imp_nn_acp_ACPDrcLedStartTest);
    call(imp_nn_acp_ACPGetDrcLedStat,{a+8});
    assert(ld8(a+8)==0);
    call(imp_nn_acp_ACPDrcLedStopTest);
    call(imp_nn_acp_ACPGetDrcLedStat,{a+8});
    assert(ld8(a+8)==1);
    auto length=imp_nn_pdm_GetPlayLogLength__Q2_2nn3pdmFPii;
    assert(call(length,{a,0})==error);
    assert(!call(imp_nn_pdm_PDMInitialize));
    assert(!call(length,{a,0}) && ld32(a)==0);
    call(imp_nn_pdm_PDMNotifySetTimeBeginEvent);
    assert(call(length,{a,0})==error);
    call(imp_nn_pdm_PDMNotifySetTimeEndEvent);
    assert(!call(length,{a,0}));
}
static void video_settings() {
    st32(out,sentinel);
    call(imp_avm_AVMEnableCEC);
    call(imp_avm_AVMDisableCEC);
    assert(ld32(out)==sentinel);
    assert(call(imp_avm_AVMGetTVStereoCapability,{out}) && !ld32(out));
    assert(!call(imp_avm_AVMGetTVStereoCapability,{out+1}));
    assert(call(imp_avm_AVMProbeDRCState,{0}) && !call(imp_avm_AVMProbeDRCState,{1}));
    assert(!call(imp_avm_AVMProbeDRCState,{UINT32_MAX}));
    assert(call(imp_avm_AVMGetTVScanMode,{out}) && ld32(out)==4);
    assert(!call(imp_avm_AVMWriteSystemVideoOutConfig,{2,7}));
    assert(!call(imp_avm_AVMReadSystemVideoResConfig,{out}) && ld32(out)==7);
    assert(call(imp_avm_AVMGetTVScanMode,{out}) && ld32(out)==4);
    assert(call(imp_avm_AVMSetTVScanMode,{7,0,1})==1 && call(imp_tve_TVEGetCurrentPort)==1);
    assert(!call(imp_avm_AVMSetTVScanMode,{9,0,2}) && call(imp_tve_TVEGetCurrentPort)==1);
    assert(call(imp_avm_AVMSetTVUnderScan,{21})==~0u);
    assert(!call(imp_avm_AVMSetTVUnderScan,{20}));
    assert(!call(imp_avm_AVMGetTVUnderScan,{out}) && ld32(out)==20);
    assert(!call(imp_avm_AVMGetCurrentPort,{out+1}));
    assert(call(imp_avm_AVMGetSystemDRCAudioMode,{0xfffffffe})==uint32_t(-2));
    assert(call(imp_avm_AVMSetTVEnable,{0}) && !gx2::display::tv_enabled);
    assert(call(imp_avm_AVMSetTVEnable,{1}) && gx2::display::tv_enabled);
    st32(out,0x40000000);
    assert(call(imp_avm_AVMSetDRCGamma,{out}) && gx2::display::output_exponent(true,1.f)==.5f);
    st32(out,0x7fc00000);
    assert(!call(imp_avm_AVMSetDRCGamma,{out}));
    assert(!call(imp_avm_AVMIsDRCFirstFlippDone));
    gx2::display::presentations=8;
    assert(call(imp_avm_AVMIsDRCFirstFlippDone) && call(imp_avm_AVMGetDRCVertCount)==8);
    assert(ld32(out+4)==sentinel);
}
static void timers_and_policy() {
    uint32_t h=call(imp_coreinit_IM_Open), r=out+64;
    assert(!call(imp_coreinit_IMEnableAPD));
    assert(!call(imp_coreinit_IMIsAPDEnabledBySysSettings,{out}) && ld32(out)==0);
    assert(!call(imp_coreinit_IMIsAPDEnabled,{out}) && ld32(out)==1);
    assert(!call(imp_coreinit_IMStartAPDVideoMode));
    assert(!call(imp_coreinit_IMGetAPDPeriod,{out}) && ld32(out)==14400);
    assert(call(imp_coreinit_IMGetAPDPeriod,{out+1})==idle_policy::invalid && ld32(out)==14400);
    assert(!call(imp_coreinit_IM_GetParameters,{out}) && ld32(out+16)==14400 && ld32(out+20)==sentinel);
    assert(!call(imp_coreinit_IM_SetTimerElpasedSeconds,{h,r,1,14500}));
    assert(!call(imp_coreinit_IMGetTimeBeforeAPD,{out}) && ld32(out)==0);
    assert(!call(imp_coreinit_IM_SetParameter,{h,r,9,0,callback+4,out}) && completions==1);
    assert(!call(imp_coreinit_IMGetDimEnableTV,{out}) && ld32(out)==0);
    assert(call(imp_coreinit_IM_SetParameter,{h,r,9,1,callback+8,out})!=0 && completions==1);
    assert(!call(imp_coreinit_IMGetDimEnableTV,{out}) && ld32(out)==0);
    assert(call(imp_coreinit_IM_GetRuntimeParameter,{11,out})!=0 && ld32(out)==0);
    assert(!call(imp_coreinit_IM_SetDeviceState,{h,r,3}));
    assert(!call(imp_coreinit_IM_GetEventNotify,{h,r,out}) && ld32(out)==64);
    assert(call(imp_coreinit_IM_GetEventNotify,{h,r,out})==uint32_t(-10));
    assert(!call(imp_coreinit_IM_Close,{h}));
    assert(call(imp_coreinit_IM_GetParameter,{h,r,1,out})==uint32_t(-28));
    assert(call(imp_coreinit_IM_GetParameters,{0xfffffff8u})==uint32_t(-29));
}
static void stream_offsets() {
    uint32_t p=base+bytes-29;
    const uint8_t frames[]={3,4,0,0,0,1,0x67,1,0,0,1,0x68,2,0,0,1,0x65,0x80,
                            0,0,1,0x41,0x40,0,0,0,1,1,0x80};
    std::memcpy(mem::ptr(p),frames,sizeof(frames));
    assert(!call(imp_h264_H264DECFindDecstartpoint,{p,29,out}) && ld32(out)==2);
    assert(!call(imp_h264_H264DECFindIdrpoint,{p,29,out}) && ld32(out)==2);
    assert(!call(imp_h264_H264DECCheckDecunitLength,{out+16,p,29,2,out}) && ld32(out)==21);
    assert(!call(imp_h264_H264DECCheckSkipableFrame,{p,29,out}) && ld32(out)==0);
    assert(!call(imp_h264_H264DECCheckSkipableFrame,{p+23,6,out}) && ld32(out)==1);
    assert(call(imp_h264_H264DECFindIdrpoint,{p+23,6,out})==0x1000000 && ld32(out)==1);
    assert(call(imp_h264_H264DECCheckDecunitLength,{out,p,29,29,out})==0x1010000);
    assert(call(imp_h264_H264DECFindIdrpoint,{p,0xffffffff,out})==0x1010000);
    assert(ld32(out+4)==sentinel);
}
static void guest_devices() {
    call(imp_vpadbase_VPADBASEInit);
    assert(!call(imp_vpadbase_VPADBASEGetIRCStatus,{0}));
    call(imp_vpadbase_VPADBASEClearIRCEvent,{0});
    assert(!call(imp_vpadbase_VPADBASEGetIRCStatus,{0}));
    assert(call(imp_vpadbase_VPADBASEIsInit));
    call(imp_vpadbase_VPADBASESetGameControllerMode,{0,8});
    call(imp_vpadbase_VPADBASEGetGameControllerMode,{1,out});
    assert(ld32(out)==0);
    call(imp_vpadbase_VPADBASEGetGameControllerMode,{0,out});
    assert(ld32(out)==8);
    call(imp_vpadbase_VPADBASESetPowerButtonPressStatus,{0,7,5});
    call(imp_vpadbase_VPADBASEGetPowerButtonPressStatus,{0,out,0});
    assert(ld32(out)==8);
    call(imp_vpadbase_VPADBASEGetPowerButtonPressStatus,{0,out,out+4});
    assert(ld32(out)==7 && ld32(out+4)==5);
    call(imp_vpad_VPADDisablePowerButton,{0});
    call(imp_vpad_VPADEnablePowerButton,{1});
    call(imp_vpadbase_VPADBASEGetPowerButtonPressStatus,{0,out,out+4});
    assert(ld32(out)==7 && !ld32(out+4));
    call(imp_vpad_VPADEnablePowerButton,{0});
    call(imp_vpadbase_VPADBASEGetPowerButtonPressStatus,{0,out,out+4});
    assert(ld32(out)==7 && ld32(out+4)==5);
    assert(!call(imp_nn_ccr_CCRSysSetCurrentLCDMode,{5}));
    assert(call(imp_nn_ccr_CCRSysSetCurrentLCDMode,{6})==~0u);
    assert(!call(imp_nn_ccr_CCRSysGetCurrentLCDMode,{out}) && ld32(out)==5);
    assert(!call(imp_nsysccr_CCRCFGSetVersionCheckFlag,{1}));
    assert(!call(imp_nn_ccr_CCRSysGetVersionCheckFlag,{out}) && ld32(out)==1);
    assert(!call(imp_nsysccr_CCRCDCGetMultiDrc,{out+8}) && ld32(out+8)==0x01a5a5a5);
    assert(call(imp_nsysccr_CCRCDCGetMacAddress,{2,out})==~0u && ld32(out)==1);
    assert(call(imp_nsyskbd_KBDSetCountry,{0,1})==2);
    assert(!call(imp_nsyskbd_KBDSetup));
    assert(call(imp_nsyskbd_KBDInit)==3);
    assert(call(imp_nsyskbd_KBDSetCountry,{0,19})==4);
    assert(!call(imp_nsyskbd_KBDTeardown));
    assert(!call(imp_nsyshid_HIDSetup));
    for (uint32_t p : {out,out+8,out+16}) assert(!call(imp_nsyshid_HIDAddClient,{p,callback}));
    assert(call(imp_nsyshid_HIDAddClient,{out+4,callback})==~0u);
    assert(!call(imp_nsyshid_HIDDelClient,{out+8}) && ld32(out+16)==out);
    assert(call(imp_nsyshid_HIDRead,{0,out,32,callback,0})==~0u && ld32(out+16)==out);
    assert(!call(imp_nsyshid_HIDTeardown));
    assert(!call(imp_nn_hpad_HPADInit));
    assert(!call(imp_nn_hpad_HPADSetConnectCallback,{7,callback}));
    assert(call(imp_nn_hpad_HPADSetConnectCallback,{7,0})==callback);
    assert(!call(imp_nn_hpad_HPADGetGGGGStatus,{1,out}) && !ld32(out) && !ld32(out+8));
    assert(ld32(out+24)==sentinel);
}
static void network_profile() {
    assert(call(imp_nn_act_GetDefaultAccount__Q2_2nn3actFv)==1);
    assert(call(imp_nn_act_GetParentalControlSlotNo__Q2_2nn3actFv)==1);
    assert(call(imp_nn_act_IsCommitted__Q2_2nn3actFv)==1);
    assert(!call(imp_nn_act_IsServerAccountActive__Q2_2nn3actFv));
    assert(!call(imp_nn_act_IsServerAccountDeleted__Q2_2nn3actFv));
    assert(!call(imp_nn_act_IsPasswordCacheEnabled__Q2_2nn3actFv));
    for(auto slot:{0u,1u,2u,0xfeu,0xffu,0x101u}){
        assert(call(imp_nn_act_IsCommittedEx__Q2_2nn3actFUc,{slot})==(slot==1||slot==0xfe));
        assert(!call(imp_nn_act_IsServerAccountActiveEx__Q2_2nn3actFUc,{slot}));
        assert(!call(imp_nn_act_IsServerAccountDeletedEx__Q2_2nn3actFUc,{slot}));
        assert(!call(imp_nn_act_IsPasswordCacheEnabledEx__Q2_2nn3actFUc,{slot}));
    }
    call(imp_proc_ui_ProcUISetBucketStorage,{out,256});
    call(imp_proc_ui_ProcUISetBucketStorage,{0xffffff00u,512});
    assert(bucket_storage==out && ld32(out)==sentinel);
    call(imp_coreinit_OSReleaseForeground);
    assert(!bucket_storage);
    for (auto slot : {1u,0xfeu,0xffu}) {
        for (auto fn : {imp_nn_act_GetNfsPasswordEx__Q2_2nn3actFPcUc,
                        imp_nn_act_GetAccountIdEx__Q2_2nn3actFPcUc}) {
            st32(out,sentinel);
            assert(call(fn,{out,slot}) == error && ld32(out) == 0x00a5a5a5);
            assert(call(fn,{0xffffffff,slot})==error);
        }
        assert(!call(imp_nn_act_IsNetworkAccountEx__Q2_2nn3actFUc,{slot}));
        assert(call(imp_nn_act_GetPrincipalIdEx__Q2_2nn3actFPUiUc,{out,slot})==error && !ld32(out));
    }
    assert(call(imp_nn_act_GetHostServerSettings__Q2_2nn3actFP11ACTNnasTypeP10ACTNfsTypePUcUc,{0,0,out+4,1})==error);
    assert(ld32(out+4)==0x00a5a5a5);
    assert(!call(imp_nn_ac_GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status,{out}) && ld32(out)==~0u);
    assert(call(imp_nn_ac_GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status,{out+1})==error);
    assert(!call(imp_nn_ac_IsConnected__Q2_2nn2acFPbPQ3_2nn2ac6ApType,{out+8,out}));
    assert(ld32(out+8)==0x00a5a5a5 && !ld32(out));
    assert(call(imp_nn_boss_RestoreLifeTime__Q3_2nn4boss4TaskFv,{0})==error);
    assert(call(imp_nn_fp_AddRecentPlayRecord__Q2_2nn2fpFPCQ3_2nn2fp16RecentPlayRecordUi,{~0u,42})==error);
    assert(call(imp_nn_fp_GetRecentPlayRecord__Q2_2nn2fpFPQ3_2nn2fp18RecentPlayRecordExPUiUiT3,{~0u,out+4})==error);
    assert(!ld32(out+4) && ld32(out+12)==sentinel);
    std::memset(mem::ptr(out),0xa5,16);
}

static void identity() {
    network_profile();
    const auto avatar = imp_nn_act_GetMii__Q2_2nn3actFP12FFLStoreData;
    const auto by_slot = imp_nn_act_GetMiiEx__Q2_2nn3actFP12FFLStoreDataUc;
    const auto name = imp_nn_act_GetMiiName__Q2_2nn3actFPw;
    const auto by_slot_name = imp_nn_act_GetMiiNameEx__Q2_2nn3actFPwUc;
    constexpr uint32_t other = out + 128, text = out + 256;
    assert(call(avatar,{out}) == 0 && ld32(out-4) == sentinel && ld32(out+96) == sentinel);
    assert(ld8(out) == 3 && ld8(out+3) == 0x30);
    // Independent CRC residue of the full record including the checksum.
    unsigned rem = 0;
    for (unsigned i = 0; i < 96; ++i) {
        for (int j = 7; j >= 0; --j) {
            rem = rem*2 + ((ld8(out+i) >> j) & 1);
            if (rem & 0x10000) rem ^= 0x11021;
        }
    }
    assert(rem == 0);
    assert(call(name,{text}) == 0 && ld16(text+22) == 0xa5a5 && ld16(text-2) == 0xa5a5);
    for (unsigned i = 0; i < 11; ++i) {
        const unsigned ch = i < 6 ? "Player"[i] : 0;
        assert(ld16(text+i*2) == ch);
        if (i < 10) assert(ld16(out+0x1a+i*2) == (ch << 8));
    }
    for (auto slot : {1u,0xfeu}) {
        assert(call(by_slot,{other,slot}) == 0 && !std::memcmp(mem::ptr(out),mem::ptr(other),96));
        assert(call(by_slot_name,{other,slot}) == 0 && !std::memcmp(mem::ptr(text),mem::ptr(other),22));
    }
    assert(call(by_slot,{other,2}) == error && ld32(other) == 0);
    assert(call(by_slot_name,{other,0}) == error);
    assert(call(name,{text+1}) == error && ld16(text) == 'P');
    for (auto bad : {0u,0x10000u,0xfffffffeu,mem::kMem2End-16}) {
        assert(call(avatar,{bad}) == error && call(name,{bad}) == error);
    }
    assert(call(imp_nn_fp_Initialize__Q2_2nn2fpFv) == 0);
    assert(call(imp_nn_fp_GetMyMii__Q2_2nn2fpFP12FFLStoreData,{other}) == 0);
    assert(!std::memcmp(mem::ptr(other),mem::ptr(out),96));
    assert(call(imp_nn_fp_GetMyScreenName__Q2_2nn2fpFPw,{other}) == 0);
    assert(!std::memcmp(mem::ptr(text),mem::ptr(other),22));
    assert(call(imp_nn_fp_GetMyPrincipalId__Q2_2nn2fpFv) == 0);
    assert(call(imp_nn_fp_GetMyAccountId__Q2_2nn2fpFPc,{other}) == error && !ld8(other));
}
static void friends_offline() {
    const auto login = imp_nn_fp_LoginAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv;
    const auto list = imp_nn_fp_GetFriendList__Q2_2nn2fpFPUiT1UiT3;
    const auto all = imp_nn_fp_GetFriendListAll__Q2_2nn2fpFPUiT1UiT3;
    const auto ids = imp_nn_fp_GetFriendAccountId__Q2_2nn2fpFPA17_cPCUiUi;
    assert(call(login,{callback,out}) == error && !completions);
    assert(call(list,{out+4,out,0,100}) == error && !ld32(out));
    assert(call(imp_nn_fp_Initialize__Q2_2nn2fpFv) == 0);
    assert(call(login,{0,out}) == error && call(login,{callback+1,out}) == error);
    assert(call(login,{callback+8,out}) == error && call(login,{callback,out},0) == error);
    assert(!completions && !ld32(out));
    assert(call(login,{callback,out}) == 0 && completions == 1 && ld32(out) == error);
    assert(ld32(stack) == sentinel && ld32(out+4) == sentinel);
    assert(!call(imp_nn_fp_HasLoggedIn__Q2_2nn2fpFv) && !call(imp_nn_fp_IsOnline__Q2_2nn2fpFv));
    for (auto fn : {list, all}) {
        assert(call(fn,{out+4,out,0,100}) == 0 && !ld32(out) && ld32(out+4) == sentinel);
        assert(call(fn,{0,out,0,0}) == 0);
        assert(call(fn,{0,out,0,1}) == error && call(fn,{out+4,out+1,0,1}) == error);
    }
    assert(call(ids,{0,0,0}) == 0 && call(ids,{out+4,out+8,1}) == error && ld32(out+4) == sentinel);
    assert(call(imp_nn_fp_Logout__Q2_2nn2fpFv) == 0);
    assert(call(imp_nn_fp_Finalize__Q2_2nn2fpFv) == 0);
    assert(call(login,{callback,out}) == error && completions == 1);
}

static void microphone() {
    for (uint32_t instance : {0u,1u,99u}) {
        assert(call(imp_mic_MICInit,{instance,0,out+32,out}) == ~0u);
        assert(ld32(out) == uint32_t(-8) && ld32(out+32) == sentinel);
    }
    assert(call(imp_mic_MICInit,{0,0,0,out+1}) == ~0u && ld32(out+4) == sentinel);
    assert(call(imp_mic_MICInit,{0,0,0,0}) == ~0u);
    for (auto fn : {imp_mic_MICOpen,imp_mic_MICClose,imp_mic_MICUninit,
                    imp_mic_MICSetState,imp_mic_MICSetDataConsumed})
        assert(call(fn,{~0u}) == uint32_t(-2));
    assert(call(imp_mic_MICGetStatus,{~0u,out}) == uint32_t(-2));
    assert(!ld32(out) && !ld32(out+4) && !ld32(out+8) && ld32(out+12) == sentinel);
    assert(call(imp_mic_MICGetStatus,{0,mem::kMem2End-4}) == uint32_t(-2));
    assert(call(imp_mic_MICGetState,{~0u,1,out+12}) == uint32_t(-2));
    assert(!ld32(out+12) && ld32(out+16) == sentinel);
}

static void external_data() {
    const auto download = imp_nn_olv_DownloadExternalBinaryData__Q3_2nn3olv18DownloadedDataBaseCFPvPUiUi;
    assert(!call(imp_nn_olv_GetExternalBinaryDataSize__Q3_2nn3olv18DownloadedDataBaseCFv,{out+4}));
    assert(call(download,{out+4,out+8,out,32}) == error && !ld32(out));
    assert(call(download,{out+4,out+8,~0u,32}) == error);
    assert(call(imp_nn_olv_SetExternalBinaryData__Q3_2nn3olv15UploadParamBaseFPCUcUi,{out+4,out+8,32}) == error);
    assert(call(imp_nn_olv_SetFlags__Q3_2nn3olv19UploadPostDataParamFUi,{out+4,1}) == error);
    for (unsigned i = 4; i < 40; ++i) assert(ld8(out+i) == 0xa5);
}

static void lzma_values(){
    constexpr auto config=out+128, p=out+4096, input=base+0x2000, dest=base+0x8000;
    call(imp_lzma920_Lzma2EncProps_Init,{config});
    assert(ld32(config+60)==sentinel && ld32(config)==5 && ld32(config+56)==UINT32_MAX);
    assert(call(imp_lzma920_LzmaEncProps_GetDictSize,{config})==0x1000000);
    call(imp_lzma920_Lzma2EncProps_Normalize,{config});
    assert(ld32(config+48)==0x4000000 && ld32(config+52)==1 && ld32(config+8)==3);
    call(imp_lzma920_LzmaEncProps_Init,{config});
    st32(config,0);call(imp_lzma920_LzmaEncProps_Normalize,{config});
    assert(ld32(config+4)==16384 && ld32(config+20)==0 && ld32(config+36)==16);
    call(imp_lzma920_MatchFinder_Construct,{p});
    assert(ld32(p+116)==0x77073096 && ld32(p+1136)==sentinel);
    st32(p+4,10);st32(p+8,12);st32(p+12,14);
    call(imp_lzma920_MatchFinder_ReduceOffsets,{p,8});
    assert(ld32(p+4)==2 && ld32(p+8)==4 && ld32(p+12)==6);
    st32(p+48,input);st32(p,input+8);st32(p+60,16);st32(p+64,2);st32(p+68,8);
    assert(call(imp_lzma920_MatchFinder_NeedMove,{p}));
    std::memcpy(mem::ptr(input+6),"abcdef",6);
    call(imp_lzma920_MatchFinder_MoveBlock,{p});
    assert(call(imp_lzma920_MatchFinder_GetPointerToCurrentPos,{p})==input+2);
    assert(!std::memcmp(mem::ptr(input),"abcdef",6));
    call(imp_lzma920_MatchFinder_Normalize3,{3,p+4,3});
    assert(!ld32(p+4)&&ld32(p+8)==1&&ld32(p+12)==3);
    auto file=std::fopen("vectors.bin","rb");assert(file);
    unsigned count=0;
    while(std::fread(mem::ptr(out),1,16,file)==16){
        ++count;
        const auto n=ld32(out+8),expected=ld32(out+12);
        assert(n<0x6000 && expected<0x8000);
        assert(std::fread(mem::ptr(input),1,n,file)==n);
        auto reference=base+0x10000;
        assert(std::fread(mem::ptr(reference),1,expected,file)==expected);
        assert(!call(imp_lzma920_LzmaProps_Decode,{config,out,5}) && ld32(config+12)==65536);
        auto run=[&](uint32_t cap,uint32_t bytes){
            st32(out+16,cap);st32(out+20,bytes);st8(dest+cap,0xcf);
            auto rc=call(imp_lzma920_LzmaUncompress,{dest,out+16,input,out+20,out,5});
            assert(ld8(dest+cap)==0xcf&&ld32(out+16)<=cap&&ld32(out+20)<=bytes);
            return rc;
        };
        assert(!run(expected+20,n)&&ld32(out+16)==expected);
        assert(!std::memcmp(mem::ptr(dest),mem::ptr(reference),expected));
        assert(!run(expected/2,n)&&ld32(out+16)==expected/2);
        assert(!std::memcmp(mem::ptr(dest),mem::ptr(reference),expected/2));
        assert(run(expected+20,4)==6 && run(expected+20,n-3)!=0);
        st8(out,225);assert(run(expected,n)==4);
        assert(call(imp_lzma920_LzmaUncompress,{input,out+16,input,out+20,out,5})==5 || !expected);
    }
    assert(count>=10);
    std::fclose(file);
}

static void background_records() {
    constexpr auto a=out, b=out+0x100, task=out+0x200, config=out+0x400;
    assert(call(imp_nn_boss___ct__Q3_2nn4boss7TitleIDFUL,{a,0,0x50020,0x76543210})==a);
    assert(ld64(a)==0x0005002076543210ull);
    assert(call(imp_nn_boss_GetUniqueId__Q3_2nn4boss7TitleIDCFv,{a})==0x5432);
    assert(call(imp_nn_boss___ct__Q3_2nn4boss7TitleIDFRCQ3_2nn4boss7TitleID,{b,a})==b);
    st32(b,0x50000);
    assert(call(imp_nn_boss___eq__Q3_2nn4boss7TitleIDCFRCQ3_2nn4boss7TitleID,{a,b})==1);
    st8(b+7,0);
    assert(call(imp_nn_boss___ne__Q3_2nn4boss7TitleIDCFRCQ3_2nn4boss7TitleID,{a,b})==1);
    std::memcpy(mem::ptr(a),"abcdefghijk",12);
    assert(call(imp_nn_boss___ct__Q3_2nn4boss6TaskIDFPCc,{b,a})==b);
    assert(!std::memcmp(mem::ptr(b),"abcdefg",8) && ld8(b+8)==0xa5);
    assert(call(imp_nn_boss___as__Q3_2nn4boss8DataNameFPCc,{b,b+1})==b);
    assert(!std::memcmp(mem::ptr(b),"bcdefg",7) && ld8(b+32)==0xa5);
    assert(call(imp_nn_boss_Initialize__Q3_2nn4boss4TaskFPCc,{task,a})==cafe_records::invalid);
    assert(ld32(task)==sentinel && ld32(task+8)==sentinel);
    assert(call(imp_nn_boss_Initialize__Q3_2nn4boss4TaskFPCcUi,{task,b,42})==cafe_records::ok);
    assert(call(imp_nn_boss_GetAccountID__Q3_2nn4boss4TaskCFv,{task})==42);
    assert(!std::memcmp(mem::ptr(task+8),"bcdefg",7));
    call(imp_nn_boss_InitializeSetting__Q3_2nn4boss11TaskSettingFv,{config});
    assert(ld32(config+0x1000)==sentinel && ld8(config+0x2a)==125);
    assert(ld32(config+0x30)==28800 && ld64(config+0x38)==7776000);
    auto life=imp_nn_boss_SetLifeTimeSec__Q3_2nn4boss18PrivateTaskSettingSFRQ3_2nn4boss11TaskSettingUL;
    assert(call(life,{config,0,2,7})==cafe_records::ok && ld64(config+0x38)==0x200000007ull);
    assert(call(life,{0xfffffff0,0,2,7})==cafe_records::invalid);
    st8(config+0x2c,0x81);
    call(imp_nn_boss_SetRunPermissionInParentalControlRestriction__Q3_2nn4boss11TaskSettingFb,{config,1});
    assert(ld8(config+0x2c)==0x83);
    assert(call(imp_nn_boss___as__Q3_2nn4boss8DataNameFPCc,{a,0xfffffff0})==0);
    assert(ld32(a)==0x61626364);
}

static void social() {
    constexpr auto rec=out+0x1000, buf=out+0x400;
    std::memset(mem::ptr(rec),0,0x12000);
    st32(rec,7); st32(rec+4,42); st32(rec+8,78);
    st16(rec+12,0x3042); st32(rec+0x10c,1);
    st32(rec+0x314,0x01020304); st32(rec+0x714,4);
    st32(buf,sentinel); st32(buf+4,sentinel);
    assert(call(imp_nn_olv_GetOwnerPid__Q3_2nn3olv23DownloadedCommunityDataCFv,{rec})==78);
    assert(call(imp_nn_olv_GetCommunityId__Q3_2nn3olv21UploadedCommunityDataCFv,{rec})==42);
    assert(call(imp_nn_olv_GetTitleText__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFPwUi,
        {rec,buf,2})==cafe_community::ok && ld32(buf)==0x30420000 && ld32(buf+4)==sentinel);
    auto app=imp_nn_olv_GetAppData__Q3_2nn3olv21UploadedCommunityDataCFPUcPUiUi;
    assert(call(app,{rec,buf,buf+4,2})==cafe_community::ok && ld32(buf)==0x01020000 && ld32(buf+4)==2);
    st32(rec+0x714,1025); st32(buf,sentinel);
    assert(call(app,{rec,buf,0,9})==kMissingData && ld32(buf)==sentinel);
    assert(call(app,{0xffffffe0,buf,0,2})==cafe_community::invalid && ld32(buf)==sentinel);
    constexpr auto addr=out+0x100;
    assert(call(imp_nn_fp_GetMyPreference__Q2_2nn2fpFPQ3_2nn2fp10Preference,{addr})==error && ld32(addr)==sentinel);
    assert(!call(imp_nn_fp_Initialize__Q2_2nn2fpFv));
    assert(!call(imp_nn_fp_SetNotificationHandler__Q2_2nn2fpFUiPFQ3_2nn2fp16NotificationTypeUiPv_vPv,{8,callback+12,out}));
    assert(!call(imp_nn_fp_SetLedEventMask__Q2_2nn2fpFUi,{8}));
    st32(addr,0x010001ff);
    assert(!call(imp_nn_fp_UpdatePreferenceAsync__Q2_2nn2fpFPCQ3_2nn2fp10PreferencePFQ2_2nn6ResultPv_vPv,{addr,callback+16,out}));
    assert(completions==2 && call(imp_nn_fp_IsPreferenceValid__Q2_2nn2fpFv));
    assert(!call(imp_nn_fp_GetMyPreference__Q2_2nn2fpFPQ3_2nn2fp10Preference,{out}) && ld32(out)==0x01000100);
    assert(!call(imp_nn_fp_GetLastLedEvent__Q2_2nn2fpFPUiT1,{addr,addr+4}) && ld32(addr)==3);
    assert(!call(imp_nn_fp_ClearLedEvent__Q2_2nn2fpFv));
    assert(!call(imp_nn_fp_GetLastLedEvent__Q2_2nn2fpFPUiT1,{addr,addr+4}) && !ld32(addr));
    assert(!call(imp_nn_fp_RemoveFriendAsync__Q2_2nn2fpFUiPFQ2_2nn6ResultPv_vPv,{2,callback,out}) && completions==3 && ld32(out)==error);
    assert(call(imp_nn_fp_RemoveFriendAsync__Q2_2nn2fpFUiPFQ2_2nn6ResultPv_vPv,{2,callback+1,out})==error && completions==3);
    st32(addr,0x00410000);
    assert(!call(imp_nn_fp_UpdateCommentAsync__Q2_2nn2fpFPCwPFQ2_2nn6ResultPv_vPv,{addr,callback+16,out}) && completions==4);
    assert(!call(imp_nn_fp_GetMyComment__Q2_2nn2fpFPQ3_2nn2fp7Comment,{out}) && ld16(out+2)==65 && !ld16(out+4));
    assert(!call(imp_nn_fp_UpdateGameModeEx__Q2_2nn2fpFPCQ3_2nn2fp8GameModePCw,{addr,addr}));
    assert(!call(imp_nn_fp_GetMyPresence__Q2_2nn2fpFPQ3_2nn2fp10MyPresence,{out}) && ld16(out)==65 && ld16(out+0x30)==65);
    assert(!call(imp_nn_fp_GetBlackList__Q2_2nn2fpFPUiT1UiT3,{out,addr,0,1}) && !ld32(addr));
    assert(call(imp_nn_fp_GetFriendProfile__Q2_2nn2fpFPQ3_2nn2fp7ProfilePCUiUi,{out,addr,1})==error);
    assert(!call(imp_nn_fp_Finalize__Q2_2nn2fpFv) && !call(imp_nn_fp_IsPreferenceValid__Q2_2nn2fpFv));
}

static void radio() {
    const auto fd=out, msg=out+0x80, dst=out+0x100, length=out+0x180;
    assert(call(imp_nn_uds_CreateEndpoint__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptor,{fd})==error);
    assert(call(imp_nn_uds_Initialize__Q3_2nn3uds4CafeFPvUi,{base,0x40})==error);
    assert(!call(imp_nn_uds_Initialize__Q3_2nn3uds4CafeFPvUi,{base,0x14000}));
    assert(!call(imp_nn_uds_CreateEndpoint__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptor,{fd}) && ld32(fd));
    assert(call(imp_nn_uds_Attach__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptorUsUcUi,{fd,1,1,62})==error);
    assert(!call(imp_nn_uds_Attach__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptorUsUcUi,{fd,0xffff,1,1536}));
    assert(!call(imp_nn_uds_CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3T1,{1,2,0,msg,16,6}));
    assert(!call(imp_nn_uds_GetConnectionStatus__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe16ConnectionStatus,{dst}) && ld16(dst+8)==1 && ld8(dst+44)==1);
    st32(msg,0x12436752);
    assert(!call(imp_nn_uds_SetApplicationDataToBeacon__Q3_2nn3uds4CafeFPCvUi,{msg,4}));
    assert(!call(imp_nn_uds_GetApplicationDataFromBeacon__Q3_2nn3uds4CafeFPvPUiUi,{dst,length,8}) && ld32(dst)==ld32(msg));
    assert(call(imp_nn_uds_SendTo__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPCvUiUsUcT5,{fd,msg,4,2,1,0})==error);
    assert(!call(imp_nn_uds_SendTo__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPCvUiUsUcT5,{fd,msg,4,1,1,0}));
    st32(msg,0);
    assert(call(imp_nn_uds_Receive__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPvPUiUiUc,{fd,dst,length,0,1})==error);
    assert(!call(imp_nn_uds_ReceiveFrom__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPvPUiPUsUiUc,{fd,dst,length,length+4,4,1}));
    assert(ld32(length)==4 && ld32(dst)==0x12436752 && ld16(length+4)==1);
    assert(call(imp_nn_uds_Receive__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPvPUiUiUc,{fd,dst,length,4,1})==error && ld32(length)==0);
    assert(!call(imp_nn_uds_DestroyEndpoint__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptor,{fd}) && !ld32(fd));
    assert(!call(imp_nn_uds_DestroyNetwork__Q3_2nn3uds4CafeFv));
    call(imp_nn_uds_Finalize__Q3_2nn3uds4CafeFv);
    assert(!call(imp_nn_dlp_Initialize__Q4_2nn3dlp4Cafe6ServerSFPbUcUiT2PQ4_2nn3cfg3CTR8UserName,{fd,4,0,0,0}) && !ld8(fd));
    assert(call(imp_nn_dlp_OpenSessions__Q4_2nn3dlp4Cafe6ServerSFbUc,{0,99})==error);
    assert(!call(imp_nn_dlp_OpenSessions__Q4_2nn3dlp4Cafe6ServerSFbUc,{1,11}));
    assert(!call(imp_nn_dlp_GetState__Q4_2nn3dlp4Cafe6ServerSFPQ4_2nn3dlp4Cafe11ServerState,{dst}) && ld32(dst)==2);
    assert(!call(imp_nn_dlp_GetConnectingClients__Q4_2nn3dlp4Cafe6ServerSFPUsT1Us,{length,fd,8}) && !ld16(length));
    assert(!call(imp_nn_dlp_CloseSessions__Q4_2nn3dlp4Cafe6ServerSFv) && !call(imp_nn_dlp_Finalize__Q4_2nn3dlp4Cafe6ServerSFv));
}

static void socket_buffers() {
    constexpr auto opt = imp_nn_nets2_somemopt;
    assert(call(imp_nsysnet_set_multicast_state,{1})==~0u);
    assert(!call(imp_nsysnet_socket_lib_init));
    assert(!call(imp_nsysnet_set_multicast_state,{1})&&socket_pool::state.multicast);
    assert(!call(imp_nsysnet_set_multicast_state,{0})&&!socket_pool::state.multicast);
    assert(call(opt,{5})==~0u && call(opt,{2})==~0u);
    assert(call(opt,{1,base+1,0x20000,0})==~0u);
    assert(call(opt,{1,base,0x1ffff,0})==~0u);
    assert(call(opt,{1,base,0x300001,0})==~0u);
    assert(call(opt,{1,base,0x20000,2})==~0u);
    assert(call(opt,{1,mem::kMem2End-64,0x20000,1})==~0u);
    auto blocked=[](unsigned count){
        const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while(released.load()==count) {
            assert(std::chrono::steady_clock::now()<limit);
            std::this_thread::yield();
        }
    };
    for(unsigned flags=0; flags<2; ++flags) {
        uint32_t result=10, ready=10;
        auto before=released.load();
        std::thread waiter([&]{ready=call(opt,{3});});
        blocked(before);
        std::thread service([&]{
            try { result=call(opt,{1,base,0x20000,flags}); }
            catch(GuestExit& ex) { result=ex.value; }
        });
        waiter.join();
        assert(!ready && !call(opt,{2}) && !call(opt,{3}));
        assert(call(opt,{1,base,0x20000,0})==~0u);
        assert(!call(opt,{4}) && !call(opt,{2}));
        assert(socket_pool::state.largeBytes==(flags?0x10000:0x6640));
        if(flags)cancelWait=true;
        else call(imp_nsysnet_socket_lib_finish);
        service.join();
        assert(result==(flags?~0u:0u) && call(opt,{2})==~0u);
        assert(released.load()==resumed.load());
        call(imp_nsysnet_socket_lib_init);
    }
    for(unsigned finish=0;finish<2;++finish) {
        auto before=released.load();
        uint32_t result=0;
        std::thread waiter([&]{result=call(opt,{3});});
        blocked(before);
        if(finish)call(imp_nsysnet_socket_lib_finish);
        else call(opt,{4});
        waiter.join();
        assert(result==~0u && released.load()==resumed.load());
    }
    assert(!socket_pool::state.initialized && !socket_pool::state.multicast);
}

static void radio_waits() {
    constexpr auto fd=out, msg=out+0x80, dst=out+0x100, length=out+0x180;
    constexpr auto poll=imp_nn_uds_PollStateChange__Q3_2nn3uds4CafeFUc;
    constexpr auto dlpPoll=imp_nn_dlp_PollStateChange__Q4_2nn3dlp4Cafe6ServerSFUc;
    constexpr auto host=imp_nn_uds_CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3T1;
    constexpr auto send=imp_nn_uds_SendTo__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPCvUiUsUcT5;
    constexpr auto receive=imp_nn_uds_Receive__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPvPUiUiUc;
    constexpr auto receiveFrom=imp_nn_uds_ReceiveFrom__Q3_2nn3uds4CafeFRCQ4_2nn3uds4Cafe18EndpointDescriptorPvPUiPUsUiUc;
    const auto handoff = [&](auto wait, auto wake) {
        const auto before = released.load();
        uint32_t result = 1;
        std::thread consumer([&] {
            try { result = wait(); }
            catch (GuestExit& ex) { result = ex.value; }
        });
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (before == released.load()) {
            assert(std::chrono::steady_clock::now() < limit);
            std::this_thread::yield();
        }
        wake();
        consumer.join();
        assert(released.load() == resumed.load());
        return result;
    };
    assert(!call(imp_nn_uds_Initialize__Q3_2nn3uds4CafeFPvUi,{base,0x14000}));
    assert(call(host,{255,2,0,msg,16,6}) == error);
    assert(call(poll,{1})==error && call(poll,{2})==error && !released.load());
    assert(handoff([&]{return call(poll,{0});},[&]{assert(!call(host,{1,2,0,msg,16,6}));})==0);
    assert(!call(imp_nn_uds_CreateEndpoint__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptor,{fd}));
    assert(!call(imp_nn_uds_Attach__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptorUsUcUi,{fd,1,1,1536}));
    st32(msg,0x12345678);
    const auto enqueue = [&]{assert(!call(send,{fd,msg,4,1,1,0}));};
    const auto read = [&]{return call(receive,{fd,dst,length,4,0});};
    auto before = released.load();
    assert(call(receive,{fd,dst,length,4,2})==error && ld32(length)==sentinel);
    assert(call(receiveFrom,{fd,dst,length,length+4,4,2})==error && ld32(length)==sentinel);
    assert(call(receive,{fd,dst,length,4,1})==error && !ld32(length) && before==released.load());
    assert(!handoff(read,enqueue) && ld32(dst)==0x12345678 && ld32(length)==4);
    assert(!handoff([&]{return call(receiveFrom,{fd,dst,length,length+4,4,0});},enqueue));
    assert(ld16(length+4)==1 && ld32(length)==4);
    st32(length,sentinel);
    assert(handoff(read,[]{cancelWait=true;}) == UINT32_MAX && ld32(length)==sentinel);
    assert(handoff(read,[&]{
        assert(!call(imp_nn_uds_DestroyEndpoint__Q3_2nn3uds4CafeFPQ4_2nn3uds4Cafe18EndpointDescriptor,{fd}));
    }) == error && ld32(length)==sentinel);
    assert(handoff([&]{return call(poll,{0});},[]{
        call(imp_nn_uds_Finalize__Q3_2nn3uds4CafeFv);
    }) == error);
    assert(!call(imp_nn_dlp_Initialize__Q4_2nn3dlp4Cafe6ServerSFPbUcUiT2PQ4_2nn3cfg3CTR8UserName,{fd,4,0,0,0}));
    assert(call(dlpPoll,{2})==error && !call(dlpPoll,{1}));
    assert(!handoff([&]{return call(dlpPoll,{0});},[]{
        assert(!call(imp_nn_dlp_OpenSessions__Q4_2nn3dlp4Cafe6ServerSFbUc,{1,11}));
    }));
    before=released.load();
    assert(call(dlpPoll,{0})==error && before<released.load() && released.load()==resumed.load());
    assert(handoff([&]{return call(dlpPoll,{0});},[]{
        assert(!call(imp_nn_dlp_Finalize__Q4_2nn3dlp4Cafe6ServerSFv));
    })==error);
}

static void peripherals() {
    constexpr auto plain=out+0x800, result=out+0xb00;
    std::memset(mem::ptr(plain),0,512);
    st32(plain+0x20,0x4e4f4654); st8(plain+0x24,1);
    st16(plain+0x198,0x40); st16(plain+0x19c,0x60);
    st16(plain+0x40,0x5257); st16(plain+0x60,0x524f);
    st16(plain+0x44,0x100); st16(plain+0x64,0x30);
    auto tag=[&]{return call(imp_ntag_NTAGParseHeader,{plain,result,result+8,result+24,result+40});};
    assert(!tag() && ld32(result)==0x4e4f4654 && ld16(result+40)==0x524f);
    st32(result,sentinel); st16(plain+0x198,497);
    assert(tag()!=0 && ld32(result)==sentinel);
    std::memset(mem::ptr(plain),0,512);
    assert(call(imp_nn_nfp_StartDetection__Q2_2nn3nfpFv));
    assert(!call(imp_nn_nfp_Initialize__Q2_2nn3nfpFv));
    assert(!call(imp_nn_nfp_SetActivateEvent__Q2_2nn3nfpFP7OSEvent,{out}) && ld32(out)==0x65566e54);
    assert(!call(imp_nn_nfp_StartDetection__Q2_2nn3nfpFv) && call(imp_nn_nfp_GetNfpState__Q2_2nn3nfpFv)==2);
    assert(call(imp_nn_nfp_Mount__Q2_2nn3nfpFv) && call(imp_nn_nfp_ReadApplicationArea__Q2_2nn3nfpFPvUi,{out,8}));
    assert(ld32(out)==0x65566e54);
    assert(!call(imp_nn_nfp_StopDetection__Q2_2nn3nfpFv) && !call(imp_nn_nfp_Finalize__Q2_2nn3nfpFv));
    assert(!call(imp_nn_nfp_InitializeCreateInfo__Q2_2nn3nfpFPQ3_2nn3nfp25ApplicationAreaCreateInfo,{out}) && !ld32(out+0x38) && ld32(out+0x3c)==sentinel);
    assert(!call(imp_nsysccr_CCRCFGInit));
    st32(out+8,sentinel);
    st32(out,0x00030102); st8(out+4,3);
    assert(!call(imp_nsysccr_CCRCDCPerSetUicConfig,{2,out}));
    assert(!call(imp_nsysccr_CCRCFGGetCachedEeprom,{0,0x200,out+8,3}) && ld32(out+8)==0x010203a5);
    assert(call(imp_nsysccr_CCRCFGSetCachedEeprom,{0,0x2ff,out,2})==~0u);
    assert(!call(imp_nsysccr_CCRCDCSetMultiDrc,{2}));
    assert(!call(imp_nsysccr_CCRCFGGetCachedEeprom,{1,0x200,out+8,3}) && ld32(out+8)==0xa5);
    assert(!call(imp_nsysccr_CCRCDCPerGetUicEepromEx,{2,out+16,callback+4,out}));
    assert(completions==1 && ld32(out+16+4+0x200)==0x01020300);
    assert(!call(imp_nsysccr_CCRCDCPerClearUicConfig,{2}));
    assert(!call(imp_nsysccr_CCRCFGGetCachedEeprom,{0,0x200,out+8,3}) && ld32(out+8)==0xa5);
    call(imp_nn_ccr_CCRSysInit);
    assert(call(imp_avm_AVMProbeDRCNum)==2);
    assert(!call(imp_nn_ccr_CCRSysDRCShutdown));
    assert(!call(imp_avm_AVMProbeDRCNum) && !call(imp_avm_AVMProbeDRCState,{0}));
    assert(call(imp_nsysccr_CCRCDCDevicePing,{3})==~0u);
    assert(!call(imp_nsysccr_CCRCDCSysGetDrcState,{3,out}) && ld8(out)==6);
    call(imp_nn_ccr___CCRSysInitReattach,{1});
    assert(call(imp_avm_AVMGetDRCMode,{out}) && ld32(out)==1);
    assert(call(imp_avm_AVMProbeDRCState,{1}) && !call(imp_nsysccr_CCRCDCDevicePing,{3}));
    assert(!call(imp_nsysccr_CCRCDCSysGetDrcState,{3,out}) && ld8(out)==12);
}

static void smd() {
    constexpr auto p=base+0x1000;
    assert(!call(imp_coreinit_smdSimpleBufPoolCreate,{p,512,0xffffffff,0xffffffff,0}));
    assert(call(imp_coreinit_smdSimpleBufPoolCreate,{p,512,64,2,1})==p);
    assert(!call(imp_coreinit_smdSimpleBufAlloc,{p,out}));
    assert(!call(imp_coreinit_smdSimpleBufAlloc,{p,out+4}));
    const auto first=ld32(out);
    assert(!(first&31) && first+64==ld32(out+4));
    assert(call(imp_coreinit_smdSimpleBufAlloc,{p,out+8})==~0u);
    assert(!call(imp_coreinit_smdSimpleBufFree,{p,first}));
    assert(call(imp_coreinit_smdSimpleBufFree,{p,first})==~0u);
    assert(!call(imp_coreinit_smdSimpleBufGetStatistics,{p,out,out+4}));
    assert(ld32(out)==1 && ld32(out+4)==1);
    assert(!call(imp_coreinit_smdSimpleBufAlloc,{p,out}) && ld32(out)==first);
    st32(p+0x48,0);
    assert(call(imp_coreinit_smdSimpleBufFree,{p,first})==~0u);

    st32(out,0x41424300);
    assert(!call(imp_coreinit_smdPpcInit,{p,0x880,2,out,0}));
    assert(call(imp_coreinit_smdPpcInit,{p,0x1000,2,out,0})==p);
    assert(!call(imp_coreinit_smdPpcGetCtrlTableVectors,{p,out}));
    const auto peer=ld32(out)+0x80, tx=ld32(out+8), rx=ld32(out+16);
    assert(rx==tx+0x200 && tx==p+0x680);
    assert(!call(imp_coreinit_smdPpcOpen,{p}));
    assert(!call(imp_coreinit_smdPpcGetInterfaceState,{p,out,out+4}));
    assert(ld32(out)==0x2222 && ld32(out+4)==0x3333);
    assert(call(imp_coreinit_smdPpcSendMessage,{p,out,4})==~0u);
    st32(peer,0x2222);  // synthetic peer
    assert(!call(imp_coreinit_smdPpcSendMessage,{p,out,4}));
    assert(ld32(tx)==0 && ld32(tx+4)==4 && ld32(tx+8)==0x2222);
    assert(call(imp_coreinit_smdPpcSendMessage,{p,out,249})==~0u);
    assert(call(imp_coreinit_smdPpcReceive,{p,out})==~0u);
    st32(rx,0); st32(rx+4,0x81); st32(peer+0x180,1);
    assert(call(imp_coreinit_smdPpcReceive,{p,out})==~0u);
    assert(!ld32(peer+0x100));
    st32(rx+4,4); st32(rx+8,0x1234);
    assert(!call(imp_coreinit_smdPpcReceive,{p,out}) && ld32(out+8)==0x1234);
    st32(out,7); st32(out+4,1); st32(out+8,out+44); st32(out+12,32);
    assert(call(imp_coreinit_smdPpcSendVectorSpec,{p,7,out+8,5})==~0u);
    assert(!call(imp_coreinit_smdPpcSendVectorSpec,{p,7,out+8,1}));
    assert(ld32(tx+0x100)==1 && ld32(tx+0x110)==out+44);
    assert(call(imp_coreinit_smdPpcSendVector,{p,out})==~0u);
    st32(p+0x80+0x340+0x100,1);
    assert(!call(imp_coreinit_smdPpcSendVector,{p,out}));
    assert(ld32(tx)==2 && ld32(tx+8)==out);
    assert(!call(imp_coreinit_smdPpcClose,{p}));
    assert(call(imp_coreinit_smdPpcReceive,{p,out})==~0u);
}

static void offline_session() {
    constexpr uint32_t not_ready = uint32_t(-0x280011), ac_error = 0xa0d00000;
    assert(call(imp_nsysnet_netconf_get_ifstate,{0,out}) == ~0u);
    assert(!call(imp_nsysnet_netconf_init) && !call(imp_nsysnet_netconf_init));
    assert(!call(imp_nsysnet_netconf_close));
    assert(call(imp_nsysnet_netconf_get_ifstate,{2,out}) == ~0u && ld32(out)==sentinel);
    assert(call(imp_nsysnet_netconf_get_ifstate,{1,mem::kMem2End-4}) == ~0u);
    assert(!call(imp_nsysnet_netconf_get_ifstate,{1,out}));
    assert(ld32(out)==0x00020002 && ld32(out+4)==0x00020000 && ld32(out+8)==sentinel);
    for (auto fn : {imp_nsysnet_netconf_get_if_macaddr,imp_nsysnet_netconf_get_assigned_address,
                    imp_nsysnet_netconf_get_assigned_dns,imp_nsysnet_netconf_get_assigned_gateway,
                    imp_nsysnet_netconf_get_assigned_subnet,imp_nsysnet_netconf_nv_read,
                    imp_nsysnet_netconf_nv_write,imp_nsysnet_netconf_nv_load,
                    imp_nsysnet_netconf_set_if_admin_state,imp_nsysnet_netconf_delete_profile}) {
        assert(call(fn,{0,out+8,out+12})==~0u);
        assert(ld32(out+8)==sentinel && ld32(out+12)==sentinel);
    }
    const auto cfg = out+0x800;
    assert(!call(imp_nsysnet_netconf_set_if_admin_state,{1,1}));
    assert(call(imp_nsysnet_netconf_get_if_adminstate,{1})==1);
    assert(!call(imp_nsysnet_netconf_get_ifstate,{1,cfg}));
    assert(ld16(cfg)==1 && ld16(cfg+2)==2 && ld16(cfg+4)==2);
    assert(!call(imp_nsysnet_netconf_set_interface_mtu,{1,1492}));
    assert(call(imp_nsysnet_netconf_set_interface_mtu,{1,0})==~0u);
    st32(cfg,0xc0000201); st32(cfg+4,0xc0000202);
    assert(!call(imp_nsysnet_netconf_set_dns,{1,cfg,cfg+4}));
    st32(cfg,0);
    assert(call(imp_nsysnet_netconf_get_dns,{1,cfg,0})==~0u && !ld32(cfg));
    assert(!call(imp_nsysnet_netconf_get_dns,{1,cfg,cfg+4}));
    assert(ld32(cfg)==0xc0000201 && ld32(cfg+4)==0xc0000202);
    assert(!call(imp_nsysnet_netconf_get_if_ipv4_info_ex,{1,cfg}));
    assert(ld32(cfg+16)==0xc0000201);
    assert(!call(imp_nsysnet_netconf_set_if_ipv4_info,{cfg}));
    assert(!call(imp_nsysnet_netconf_nv_store,{5}));
    assert(call(imp_nsysnet_netconf_nv_store,{6})==~0u);
    assert(!call(imp_nsysnet_netconf_set_startup_profile_id,{5}));
    assert(!call(imp_nn_ac_ACInitialize));
    assert(!call(imp_nn_ac_ACGetStartupId,{cfg}) && ld32(cfg)==6);
    assert(!call(imp_nn_ac_ACIsApplicationConnected,{cfg}) && ld32(cfg)==0);
    assert(!call(imp_nn_ac_ACClose) && !call(imp_nn_ac_ACGetCloseStatus));
    assert(!call(imp_nn_ac_ReadConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumP16netconf_profile_,{6,cfg}));
    assert(ld32(cfg+0x94)==1492 && ld32(cfg+24)==0xc0000201);
    st16(cfg+0x44,33);
    assert(call(imp_nsysnet_netconf_nv_write,{5,cfg})==~0u);
    assert(!call(imp_nsysnet_netconf_set_interface_mtu,{1,1270}));
    assert(!call(imp_nsysnet_netconf_nv_load,{5}));
    assert(!call(imp_nsysnet_netconf_get_interface_mtu,{1,cfg}) && ld32(cfg)==1492);
    assert(!call(imp_nsysnet_netconf_delete_profile,{5}));
    assert(call(imp_nn_ac_ACGetStartupId,{cfg})==ac_error);
    assert(!call(imp_nn_ac_IsConfigExisting__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumPb,{6,cfg}) && !ld8(cfg));
    memset(mem::ptr(cfg),0,0x1b0);
    st8(cfg+2,7);
    assert(!call(imp_nsysnet_netconf_write_aoss_config,{2,cfg}));
    assert(!call(imp_nsysnet_netconf_read_aoss_config,{2,cfg+0x200}) && ld8(cfg+0x202)==7);
    assert(!call(imp_nsysnet_netconf_delete_profile,{2}));
    assert(!call(imp_nsysnet_netconf_get_proxy_config,{out}));
    assert(!ld32(out) && !ld32(out+0x1c4) && ld32(out+0x1c8)==sentinel);
    assert(!call(imp_nsysnet_netconf_close) && call(imp_nsysnet_netconf_close)==~0u);
    assert(call(imp_nsysnet_netconf_get_proxy_config,{out})==~0u);
    assert(!call(imp_nsysnet_SOGetProxyConfig,{out}));
    for (auto fn : {imp_nsysnet_NSSLInit,imp_nsysnet_NSSLCreateContext,imp_nsysnet_NSSLDestroyContext,
                    imp_nsysnet_NSSLCreateConnection,imp_nsysnet_NSSLDestroyConnection,
                    imp_nsysnet_NSSLAddServerPKI,imp_nsysnet_NSSLAddServerPKIGroups,
                    imp_nsysnet_NSSLAddServerPKIExternal,imp_nsysnet_NSSLRead,imp_nsysnet_NSSLWrite}) {
        std::memset(mem::ptr(out),0xa5,12);
        assert(call(fn,{1,~0u,42,out+4})==not_ready);
        assert(ld32(out+4)==(fn==imp_nsysnet_NSSLRead || fn==imp_nsysnet_NSSLWrite ? 0u : sentinel));
        assert(ld32(out)==sentinel && ld32(out+8)==sentinel);
        assert(call(fn,{0,0,0,0xfffffffe})==not_ready);
    }
    assert(call(imp_nsysnet_NSSLFinish)==~0u);
    assert(!call(imp_nn_ac_ACGetConnectStatus,{out}) && ld32(out)==~0u);
    assert(call(imp_nn_ac_ACIsFailure,{out}) && !call(imp_nn_ac_ACIsSuccess,{out}));
    assert(!call(imp_nn_ac_ACGetStatus,{out}) && ld32(out)==~0u);
    assert(call(imp_nn_ac_ACGetStatus,{out+1})==ac_error);
    st32(out,0);
    assert(!call(imp_nn_ac_ACIsFailure,{out}) && call(imp_nn_ac_ACIsSuccess,{out}));
    st32(out+4,sentinel);
    assert(!call(imp_nn_ac_IsReadyToConnect__Q2_2nn2acFPb,{out+4}) && ld32(out+4)==0x00a5a5a5);
    assert(!call(imp_nn_ac_IsConfigExisting__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumPb,{1,out+8}));
    assert(ld32(out+8)==0x00a5a5a5);
    assert(call(imp_nn_ac_ConnectWithRetry__Q2_2nn2acFv)==ac_error);
    auto status = imp_nn_ac_GetCloseStatus__Q2_2nn2acFPQ3_2nn2ac6Status;
    assert(!call(status,{out}) && ld32(out)==~0u);
    assert(!call(imp_nn_ac_CloseAll__Q2_2nn2acFv));
    assert(!call(status,{out}) && !ld32(out));
    call(imp_nn_ac_ACFinalize);
    assert(!call(status,{out}) && ld32(out)==~0u);
    assert(!call(imp_nn_ac_Initialize__Q2_2nn2acFv));
    assert(!call(imp_nn_ac_ACClose));
    assert(!call(status,{out}) && !ld32(out));
    assert(call(imp_nn_ac_ACConnectAsync)==ac_error && call(imp_nn_ac_ACGetCloseStatus)==ac_error);
    assert(!call(imp_nn_ac_Close__Q2_2nn2acFv) && !call(imp_nn_ac_ACGetCloseStatus));
    call(imp_nn_ac_Finalize__Q2_2nn2acFv);
    assert(call(imp_nn_ac_ACClose)==ac_error);
    call(imp_nn_ac_ClearConfig__Q2_2nn2acFP16netconf_profile_,{out});
    assert(!ld32(out+0x27c) && ld32(out+0x280)==sentinel);
}

static void resolver() {
    const auto fn = imp_nsysnet_set_resolver_allocator;
    assert(call(fn,{0,0}) == 0);
    assert(call(fn,{callback,0}) == ~0u && call(fn,{callback,callback+1}) == ~0u);
    assert(call(fn,{callback,callback+8}) == ~0u);
    assert(call(fn,{callback,callback+4}) == 0);
    assert(!call(imp_nsysnet_gethostbyname,{out}) && call(imp_nsysnet_socketlasterr) == 38);
    assert(!completions && ld32(out) == sentinel);
    auto host=out+32, service=out+64, hints=out+96;
    std::memcpy(mem::ptr(host),"127.0.0.1",10);
    std::memcpy(mem::ptr(service),"65535",6);
    std::memset(mem::ptr(hints),0,32);
    st32(hints,2);
    auto resolve=[&]{return call(imp_nsysnet_getaddrinfo,{host,service,hints,out});};
    assert(!resolve() && completions==1);
    auto p=ld32(out);
    assert(p==out+0x600 && ld32(p+28)==p+64 && ld32(p+12)==6 && ld32(p+64+12)==17);
    assert(ld16(p+32)==2 && ld16(p+34)==65535 && ld32(p+36)==0x7f000001);
    st32(host,sentinel);
    assert(call(imp_nsysnet_getnameinfo,{p+32,16,host,16,service,3,10})==14 && ld32(host)==sentinel);
    assert(!call(imp_nsysnet_getnameinfo,{p+32,16,host,16,service,6,10}));
    assert(!std::memcmp(mem::ptr(host),"127.0.0.1",10));
    auto record=call(imp_nsysnet_gethostbyaddr,{p+36,4,2});
    assert(record && ld32(ld32(ld32(record+16)))==0x7f000001);
    assert(call(imp_nsysnet_gethostbyname,{host})==record);
    assert(!call(fn,{0,0}));
    call(imp_nsysnet_freeaddrinfo,{p});
    call(imp_nsysnet_freeaddrinfo,{p});
    assert(completions==2);
    assert(!resolve() && ld32(out)!=p);
    p=ld32(out);
    call(imp_nsysnet_freeaddrinfo,{p});
    assert(!resolve() && ld32(out)==p);
    std::memcpy(mem::ptr(host),"a.invalid",10);
    assert(resolve()==8 && ld32(out)==p);
    assert(call(imp_nsysnet_inet_ntoa_r,{0x7f000001,host})==host);
    assert(!std::memcmp(mem::ptr(host),"127.0.0.1",10));
    assert(call(imp_nsysnet_gai_strerror,{8})!=0);
}

static void test_optional_services(){
    auto out=base+128;
    assert(!call(imp_nn_act_GetUuid__Q2_2nn3actFP7ACTUuid,{out}));
    assert(ld8(out-1)==0xa5 && ld8(out+16)==0xa5);
    assert(call(imp_nn_act_GetSlotNoEx__Q2_2nn3actFRC7ACTUuid,{out})==1);
    assert(!call(imp_nn_act_GetUuidEx__Q2_2nn3actFP7ACTUuidUcUi,{out+32,0xfe,0}));
    assert(!std::memcmp(mem::ptr(out),mem::ptr(out+32),16));
    assert(call(imp_nn_act_GetUuidEx__Q2_2nn3actFP7ACTUuidUc,{out,2})==unavailable);
    assert(call(imp_nn_act_GetUuid__Q2_2nn3actFP7ACTUuidUi,{0xfffffff8,0})==unavailable);
    st8(out,0);
    assert(!call(imp_nn_act_GetSlotNoEx__Q2_2nn3actFRC7ACTUuidUi,{out}));
    assert(!call(imp_nn_act_GetSimpleAddressIdEx__Q2_2nn3actFPUiUc,{out,1})&&!ld32(out));
    assert(!call(imp_nn_act_GetSimpleAddressId__Q2_2nn3actFv));
    assert(call(imp_nn_act_GetHostServerSettings__Q2_2nn3actFPcT1Uc,{out+64,0,1})==unavailable);
    assert(ld8(out+64)==0xa5);
    assert(call(imp_nn_act_GetHostServerSettings__Q2_2nn3actFPcT1Uc,{out+64,out+68,1})==unavailable);
    assert(!ld8(out+64)&&!ld8(out+68)&&ld8(out+65)==0xa5&&ld8(out+69)==0xa5);
    for(auto f:{imp_nsysnet_mw_socket,imp_nsysnet_recvfrom_ex,imp_nsysnet_sendto_multi,
        imp_nsysnet_sendto_multi_ex,imp_nsysnet_recvfrom_multi,imp_nsysnet_getpeername,
        imp_nsysnet_get_socket_rm_fd,imp_nsysnet_getsocklibopt,imp_nsysnet_setsocklibopt}){
        socket_error=0;
        assert(call(f,{1,out,16})==~0u&&call(imp_nsysnet_socketlasterr)==38);
    }
    assert(!call(imp_nlibcurl_mw_curl_easy_init));
    assert(call(imp_nlibcurl_curl_easy_perform,{0})==43);
    assert(call(imp_nlibcurl_curl_easy_perform,{out})==2);
    call(imp_nn_ndm_EnableHomeButtonMenuAndBgProcess__Q2_2nn3ndmFi,{0});
    assert(!home_menu_enabled&&!background_enabled);
    call(imp_nn_ndm_NDMEnableHomeButtonMenuAndBgProcess,{1});
    assert(home_menu_enabled&&background_enabled);
    st32(out,0xc1b00180);
    assert(call(imp_nn_nfp_GetErrorCode__Q2_2nn3nfpFRCQ2_2nn6Result,{out})==1680003);
    st32(out,0xc1a00180);
    assert(call(imp_nn_nfp_GetErrorCode__Q2_2nn3nfpFRCQ2_2nn6Result,{out})==1680000);
    st32(out,0xffffffff);
    assert(!call(imp_nsysnet_inet_ntop,{2,out,out+80,15})&&ld8(out+80)==0xa5);
    assert(call(imp_nsysnet_inet_ntop,{2,out,out+80,16})==out+80);
    assert(!std::strcmp((char*)mem::ptr(out+80),"255.255.255.255")&&ld8(out+96)==0xa5);
}

static void lifecycle_cases() {
    auto ready=imp_nn_ndm_IsInitialized__Q2_2nn3ndmFv;
    auto status=imp_nn_ndm_GetDaemonStatus__Q2_2nn3ndmFPQ4_2nn3ndm7IDaemon6StatusQ4_2nn3ndm4Cafe10DaemonName;
    auto count=imp_nn_ndm_GetDaemonDisableCount__Q2_2nn3ndmFPiQ4_2nn3ndm4Cafe10DaemonName;
    auto own=imp_nn_ndm_GetDaemonDisableCountByProcess__Q2_2nn3ndmFPiQ4_2nn3ndm4Cafe10DaemonName;
    assert(!call(ready)&&call(status,{out,1})==error&&ld32(out)==sentinel);
    assert(!call(imp_nn_ndm_NDMInitialize)&&!call(imp_nn_ndm_Initialize__Q2_2nn3ndmFv));
    assert(!call(imp_nn_ndm_NDMFinalize)&&call(ready));
    assert(!call(imp_nn_ndm_SuspendDaemons__Q2_2nn3ndmFUi,{6}));
    assert(!call(imp_nn_ndm_SuspendDaemons__Q2_2nn3ndmFUi,{2}));
    assert(!call(status,{out,0})&&ld32(out)==1);
    assert(!call(status,{out,2})&&ld32(out)==3);
    assert(!call(count,{out,1})&&ld32(out)==2);
    assert(!call(imp_nn_ndm_ResumeDaemons__Q2_2nn3ndmFUi,{6}));
    assert(!call(own,{out,1})&&ld32(out)==1);
    assert(!call(imp_nn_ndm_NDMDisableResumeDaemons));
    assert(!call(imp_nn_ndm_DisableResumeDaemons__Q2_2nn3ndmFv));
    assert(!call(imp_nn_ndm_NDMEnableResumeDaemons));
    assert(!call(status,{out,0})&&ld32(out)==3);
    assert(!call(imp_nn_ndm_EnableResumeDaemons__Q2_2nn3ndmFv));
    assert(!call(status,{out,0})&&ld32(out)==1);
    assert(call(status,{out,3})==error&&ld32(out)==1);
    assert(call(status,{out+1,1})==error&&ld32(out+4)==sentinel);
    assert(!call(imp_nn_ndm_Finalize__Q2_2nn3ndmFv)&&!call(ready));
    assert(!call(imp_nn_ndm_NDMInitialize)&&!call(own,{out,1})&&!ld32(out));
    assert(!call(imp_nn_ndm_NDMFinalize));
    assert(call(imp_nsyskbd_KBDGetChannelStatus,{2,out})==2);
    assert(!call(imp_nsyskbd_KBDSetup,{0,0,0}));
    assert(!call(imp_nsyskbd_KBDGetChannelStatus,{2,out})&&ld32(out)==1);
    assert(call(imp_nsyskbd_KBDGetKey,{4,out+8})==error&&ld32(out+8)==sentinel);
    assert(!call(imp_nsyskbd_KBDGetKey,{3,out+8})&&ld8(out+8)==3&&!ld8(out+9));
    assert(!ld32(out+12)&&!ld16(out+20)&&ld8(out+22)==0xa5&&ld32(out+24)==sentinel);
    assert(!call(imp_nsyskbd_KBDTeardown));
}

static void scheduler_cases(){
    auto count=imp_nn_ndm_GetSchedulerDisableCount__Q2_2nn3ndmFPi;
    auto pause=imp_nn_ndm_SuspendDaemonsAndDisconnect__Q2_2nn3ndmFv;
    auto wifi=imp_nn_ndm_SuspendDaemonsAndDisconnectIfWireless__Q2_2nn3ndmFv;
    auto resume=imp_nn_ndm_ResumeDaemonsAndConnect__Q2_2nn3ndmFv;
    auto status=imp_nn_ndm_GetDaemonStatus__Q2_2nn3ndmFPQ4_2nn3ndm7IDaemon6StatusQ4_2nn3ndm4Cafe10DaemonName;
    auto own=imp_nn_ndm_GetDaemonDisableCountByProcess__Q2_2nn3ndmFPiQ4_2nn3ndm4Cafe10DaemonName;
    assert(call(count,{out})==error&&ld32(out)==sentinel);
    assert(!call(imp_nn_ndm_NDMInitialize)&&!call(imp_nn_ndm_Initialize__Q2_2nn3ndmFv));
    assert(!call(imp_nn_ac_ACInitialize));
    assert(!call(imp_nn_ndm_SuspendDaemons__Q2_2nn3ndmFUi,{1}));
    assert(!call(wifi)&&call(imp_nn_ac_ACGetCloseStatus));
    assert(!call(pause)&&!call(imp_nn_ac_ACGetCloseStatus));
    assert(!call(count,{out})&&ld32(out)==2);
    assert(!call(own,{out,0})&&ld32(out)==3);
    assert(!call(status,{out,1})&&ld32(out)==3);
    assert(!call(imp_nn_ndm_NDMFinalize));
    assert(!call(resume)&&!call(imp_nn_ac_ACGetCloseStatus));
    assert(call(resume)==cafe_net_session::ac_error&&call(imp_nn_ac_ACGetCloseStatus));
    assert(!call(own,{out,0})&&ld32(out)==1);
    assert(!call(status,{out,1})&&ld32(out)==1);
    assert(!call(imp_nn_ndm_NDMEnableHomeButtonMenuAndBgProcess,{0}));
    assert(!call(status,{out,1})&&ld32(out)==3);
    assert(!call(imp_nn_ndm_NDMEnableHomeButtonMenuAndBgProcess,{1}));
    assert(!call(status,{out,1})&&ld32(out)==1);
    assert(!call(imp_nn_ac_ACFinalize));
    assert(!call(imp_nn_ndm_NDMFinalize));
    assert(call(pause)==error&&call(resume)==error);
}

static void key_cases(){
    using namespace coffee_keyboard;
    Bits sampleA{1u<<4,0,0,0};
    sample(sampleA,0,true);
    assert(!requested.load());
    assert(call(imp_nsyskbd_KBDSetup,{1,0,0})==error);
    assert(!call(imp_nsyskbd_KBDSetup,{callback+20,callback+24,callback+28}));
    assert(!call(imp_nsyskbd_KBDGetChannelStatus,{0,out})&&ld32(out)==1);
    sample(sampleA,2,true);
    sample(sampleA,2,true);
    for(auto sp:{base+32,stack-2}){
        assert(!call(imp_nsyskbd_KBDGetChannelStatus,{0,out},sp)&&!ld32(out));
        assert(!attached&&!keyCount&&callbacks.count==2);
    }
    assert(!call(imp_nsyskbd_KBDGetChannelStatus,{0,out})&&!ld32(out));
    assert(attached==1&&keyCount==1&&lastText=='A');
    assert(!call(imp_nsyskbd_KBDGetKey,{2,out})&&!ld8(out+1));
    assert(!call(imp_nsyskbd_KBDGetKey,{0,out})&&ld8(out+1)==4&&ld32(out+4)==1);
    assert(ld16(out+12)=='A'&&ld16(out+14)==0xa5a5);
    sample({},0,true);
    assert(!call(imp_nsyskbd_KBDGetKey,{0,out})&&ld8(out+1)==4&&!ld32(out+4));
    assert(keyCount==2&&!lastText);
    sample(sampleA,0,true);sample({},0,false);
    assert(!call(imp_nsyskbd_KBDGetKey,{0,out})&&!ld8(out+1));
    assert(detached==1&&keyCount==2);
    // Neither the held key nor its release should cross a focus boundary.
    sample({},0,false);sample(sampleA,0,true);sample(sampleA,0,true);
    assert(!call(imp_nsyskbd_KBDGetKey,{0,out})&&!ld8(out+1));
    assert(!connected&&attached==1&&keyCount==2);
    sample(Bits{(1u<<4)|(1u<<5),0,0,0},0,true);
    assert(!call(imp_nsyskbd_KBDGetKey,{0,out})&&ld8(out+1)==5&&ld16(out+12)=='b');
    assert(attached==2&&keyCount==3);
    sample({},0,true);
    assert(!call(imp_nsyskbd_KBDGetKey,{0,out})&&ld8(out+1)==5&&!ld32(out+4));
    assert(!call(imp_nsyskbd_KBDGetKey,{0,out})&&!ld8(out+1)&&keyCount==4);
    sample(sampleA,0,true);
    exitOnKey=true;
    try { call(imp_nsyskbd_KBDGetChannelStatus,{0,out});assert(false); }
    catch(const GuestExit& ex){assert(ex.value==42);}
    exitOnKey=false;
    assert(keyCount==5&&lastText=='a'&&keyScratch);
    for(unsigned i=0;i<16;++i)assert(!ld8(keyScratch+i));
    sample({},0,true);
    assert(!call(imp_nsyskbd_KBDGetChannelStatus,{0,out})&&keyCount==6);
    assert(!call(imp_nsyskbd_KBDTeardown));
    sample(sampleA,0,true);
    assert(!connected&&!events.count&&!callbacks.count);
    assert(character(30,2)=='!'&&character(29,256)=='Z'&&!character(5,1));
    assert(character(55,0)=='.'&&character(56,2)=='?');
    assert(!call(imp_nsyskbd_KBDInit,{0,0,0,0}));
    for(unsigned i=0;i<200;++i)sample((i%2)?Bits{}:sampleA,0,true);
    assert(events.count==128&&callbacks.count==128);
    assert(!call(imp_nsyskbd_KBDTeardown));
}

static void stream_cases() {
    constexpr uint32_t dec=base+0x400,alloc=base+0x300,props=base+0x330;
    constexpr uint32_t src=base+0x5000,dst=base+0x1000,dn=out,sn=out+4,status=out+8;
    st32(alloc,callback);st32(alloc+4,callback+4);st32(stack+8,alloc);
    st8(props,93);st8(props+1,0);st8(props+2,16);st8(props+3,0);st8(props+4,0);
    auto* f=std::fopen("stream.bin","rb");
    assert(f);
    unsigned vectors=0;
    while(true){
        int kind=std::fgetc(f);
        if(kind<0)break;
        bool two=kind==2;
        unsigned char lengths[8]{},expected[15000]{};
        assert(std::fread(lengths,1,8,f)==8);
        unsigned n=lengths[0]*256+lengths[1],size=lengths[2]*256+lengths[3];
        assert(n<12000&&size<=sizeof expected);
        assert(std::fread(mem::ptr(src),1,n,f)==n&&std::fread(expected,1,size,f)==size);
        st32(dn,size);st32(sn,n);st8(dst+size,0x5a);
        auto single=[&](uint32_t sp=stack){return two?call(imp_lzma920_Lzma2Decode,{dst,dn,src,sn,0,1,status,alloc},sp):
            call(imp_lzma920_LzmaDecode,{dst,dn,src,sn,props,5,1,status},sp);};
        const auto initial=completions;
        // The extra argument is readable, but the callback frame below sp is not.
        constexpr auto lowStack=base+32;
        st32(lowStack+8,alloc);
        assert(single(lowStack)==5&&single(stack-2)==5&&completions==initial);
        assert(ld32(dn)==size&&ld32(sn)==n);
        assert(!single()&&completions==initial+2&&ld32(dn)==size&&ld32(sn)==n&&ld32(status)==1);
        assert(ld8(dst+size)==0x5a&&!std::memcmp(expected,mem::ptr(dst),size));
        st32(sn,n-1);st32(dn,size);assert(single()!=0);
        st32(sn,n);st32(dn,size);
        assert(call(imp_lzma920_Lzma2Decode,{src,dn,src,sn,0,1,status,alloc})==5||size==0);
        for(bool full:{false,true}){
            std::memset(mem::ptr(dec),0,140);
            std::memset(mem::ptr(dst),0x51,size);
            auto count=completions;
            auto fn=two?(full?imp_lzma920_Lzma2Dec_Allocate:imp_lzma920_Lzma2Dec_AllocateProbs):
                (full?imp_lzma920_LzmaDec_Allocate:imp_lzma920_LzmaDec_AllocateProbs);
            for(auto sp:{lowStack,stack-2}){
                assert((two?call(fn,{dec,0,alloc},sp):call(fn,{dec,props,5,alloc},sp))==5);
                assert(!ld32(dec+16)&&!cafe_stream::active.count(dec)&&completions==count);
            }
            assert(!(two?call(fn,{dec,0,alloc}):call(fn,{dec,props,5,alloc})));
            assert(!(two?call(fn,{dec,0,alloc}):call(fn,{dec,props,5,alloc})));
            if(!full){st32(dec+20,dst);st32(dec+40,15000);}
            call(two?imp_lzma920_Lzma2Dec_Init:imp_lzma920_LzmaDec_Init,{dec});
            assert(!ld32(dec+72)&&ld32(dec+76)==1&&ld32(dec+80)==1);
            if(two)assert(ld32(dec+128)&&ld32(dec+132)&&ld32(dec+136));
            const auto drops=completions;
            const auto freeFn=full?imp_lzma920_LzmaDec_Free:imp_lzma920_LzmaDec_FreeProbs;
            for(auto sp:{lowStack,stack-2}){
                call(freeFn,{dec,alloc},sp);
                assert(ld32(dec+16)&&cafe_stream::active.count(dec)&&completions==drops);
            }
            st32(sn,n);st32(dn,size);
            assert(call(two?imp_lzma920_Lzma2Dec_DecodeToBuf:imp_lzma920_LzmaDec_DecodeToBuf,
                {dec,src,dn,src,sn,1,status})==5||!size);
            if(!full){
                const auto before=ld32(dec+28);
                st32(dec+28,before^1);
                assert(call(two?imp_lzma920_Lzma2Dec_DecodeToDic:imp_lzma920_LzmaDec_DecodeToDic,
                    {dec,size,src,sn,1,status})==5);
                st32(dec+28,before);
                st32(dec+40,0);
                assert(call(two?imp_lzma920_Lzma2Dec_DecodeToDic:imp_lzma920_LzmaDec_DecodeToDic,
                    {dec,size,src,sn,1,status})==5);
                assert(cafe_stream::active.at(dec)->capacity==15000);
                st32(dec+40,15000);
                assert(!call(two?imp_lzma920_Lzma2Dec_DecodeToDic:imp_lzma920_LzmaDec_DecodeToDic,
                    {dec,size,src,sn,1,status}));
                assert(ld32(dec+36)==size);
                if(two&&ld8(src)==1)assert(!ld32(dec+128)&&ld32(dec+132)&&ld32(dec+136));
            }else{
                unsigned consumed=0,produced=0;
                for(unsigned j=0;j<10000;++j){
                    unsigned avail=std::min(n-consumed,19u),room=std::min(size-produced,117u);
                    st32(sn,avail);st32(dn,room);
                    assert(!call(two?imp_lzma920_Lzma2Dec_DecodeToBuf:imp_lzma920_LzmaDec_DecodeToBuf,
                        {dec,dst+produced,dn,src+consumed,sn,produced+room==size?1u:0u,status}));
                    assert(ld32(sn)<=avail&&ld32(dn)<=room);
                    consumed+=ld32(sn);produced+=ld32(dn);
                    if(ld32(status)==1)break;
                    assert(ld32(sn)||ld32(dn));
                }
                assert(consumed==n&&produced==size);
            }
            assert(ld32(status)==1&&!std::memcmp(expected,mem::ptr(dst),size)&&ld8(dst+size)==0x5a);
            call(full?imp_lzma920_LzmaDec_Free:imp_lzma920_LzmaDec_FreeProbs,{dec,alloc});
            assert(!ld32(dec+16)&&completions-count==(full?4u:2u));
            assert(call(imp_lzma920_LzmaDec_DecodeToDic,{dec,size,src,sn,1,status})==5);
        }
        if(size>240){
            constexpr auto other=base+0x600,moved=base+0x700;
            auto make=two?imp_lzma920_Lzma2Dec_Allocate:imp_lzma920_LzmaDec_Allocate;
            auto feed=two?imp_lzma920_Lzma2Dec_DecodeToBuf:imp_lzma920_LzmaDec_DecodeToBuf;
            for(auto q:{dec,other}){
                secondDecoder=q==other;
                std::memset(mem::ptr(q),0,140);
                assert(!(two?call(make,{q,0,alloc}):call(make,{q,props,5,alloc})));
                call(two?imp_lzma920_Lzma2Dec_Init:imp_lzma920_LzmaDec_Init,{q});
            }
            secondDecoder=false;
            st32(sn,n);st32(dn,203);
            assert(!call(feed,{dec,dst,dn,src,sn,0,status})&&ld32(dn)==203);
            auto consumed=ld32(sn);
            auto model=ld32(other+16),window=ld32(other+20);
            std::memcpy(mem::ptr(other),mem::ptr(dec),two?140:112);
            st32(other+16,model);st32(other+20,window);
            std::memcpy(mem::ptr(model),mem::ptr(ld32(dec+16)),ld32(dec+84)*2);
            std::memcpy(mem::ptr(window),mem::ptr(ld32(dec+20)),ld32(dec+40));
            st32(sn,n-consumed);st32(dn,size-203);
            st32(other+52,777);
            assert(call(feed,{other,dst+203,dn,src+consumed,sn,1,status})==5);
            st32(other+52,ld32(dec+52));
            // Even a valid clone must not replace the target state on an
            // invalid call. Here the output overlaps its own dictionary.
            assert(call(feed,{other,window,dn,src+consumed,sn,1,status})==5);
            assert(!cafe_stream::active.at(other)->value.decoder.dicPos);
            assert(!call(feed,{other,dst+203,dn,src+consumed,sn,1,status}));
            assert(ld32(status)==1&&!std::memcmp(expected,mem::ptr(dst),size));
            call(imp_lzma920_LzmaDec_Free,{other,alloc});
            std::memcpy(mem::ptr(moved),mem::ptr(dec),two?140:112);
            auto dic=two?imp_lzma920_Lzma2Dec_DecodeToDic:imp_lzma920_LzmaDec_DecodeToDic;
            st32(sn,n-consumed);
            assert(call(dic,{moved,ld32(dec+40)+1,src+consumed,sn,1,status})==5);
            assert(cafe_stream::active.count(dec)&&!cafe_stream::active.count(moved));
            std::memset(mem::ptr(dec),0,140);
            std::memset(mem::ptr(dst+203),0xa7,size-203);
            st32(sn,n-consumed);st32(dn,size-203);
            assert(!call(feed,{moved,dst+203,dn,src+consumed,sn,1,status}));
            assert(ld32(status)==1&&!std::memcmp(expected,mem::ptr(dst),size));
            call(imp_lzma920_LzmaDec_Free,{moved,alloc});
            // Streams can also move before the first decode or during teardown.
            std::memset(mem::ptr(dec),0,140);
            assert(!(two?call(make,{dec,0,alloc}):call(make,{dec,props,5,alloc})));
            auto reset=two?imp_lzma920_Lzma2Dec_Init:imp_lzma920_LzmaDec_Init;
            const auto length=two?140:112;
            std::memcpy(mem::ptr(moved),mem::ptr(dec),length);
            st32(moved+52,777);
            call(reset,{moved});
            assert(cafe_stream::active.count(dec)&&!cafe_stream::active.count(moved));
            std::memcpy(mem::ptr(moved),mem::ptr(dec),length);
            std::memset(mem::ptr(dec),0,length);
            call(reset,{moved});
            assert(cafe_stream::active.at(moved)->ready&&!cafe_stream::active.count(dec));
            std::memcpy(mem::ptr(other),mem::ptr(moved),length);
            std::memset(mem::ptr(moved),0,length);
            const auto beforeFree=completions;
            call(imp_lzma920_LzmaDec_FreeProbs,{other,alloc});
            assert(!ld32(other+16)&&ld32(other+20)&&completions==beforeFree+1);
            call(imp_lzma920_LzmaDec_FreeProbs,{other,alloc});
            std::memcpy(mem::ptr(dec),mem::ptr(other),length);
            call(imp_lzma920_LzmaDec_Free,{dec,alloc});
            call(imp_lzma920_LzmaDec_Free,{other,alloc});
            assert(completions==beforeFree+2&&!ld32(dec+20)&&cafe_stream::active.empty());
        }
        ++vectors;
    }
    assert(vectors==8);std::fclose(f);
}

int main(int argc,char** argv) {
    assert(argc == 2);
    auto* data = mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE) == data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0) == data);
#endif
    std::memset(data,0xa5,bytes);
    const std::string_view mode = argv[1];
    if (mode == "optional") test_optional_services();
    else if (mode == "scheduler") scheduler_cases();
    else if (mode == "keys") key_cases();
    else if (mode == "lifecycle") lifecycle_cases();
    else if (mode == "stream_cases") stream_cases();
    else if (mode == "lzma") lzma_values();
    else if (mode == "identity") identity();
    else if (mode == "friends") friends_offline();
    else if (mode == "mic") microphone();
    else if (mode == "external") external_data();
    else if (mode == "guest_devices") guest_devices();
    else if (mode == "timers_and_policy") timers_and_policy();
    else if (mode == "video_settings") video_settings();
    else if (mode == "stream_offsets") stream_offsets();
    else if (mode == "guest_catalog") guest_catalog();
    else if (mode == "resolver") resolver();
    else if (mode == "peripherals") peripherals();
    else if (mode == "social") social();
    else if (mode == "background_records") background_records();
    else if (mode == "sockets") socket_buffers();
    else if (mode == "radio") radio();
    else if (mode == "radio_waits") radio_waits();
    else if (mode == "smd") smd();
    else if (mode == "offline_session") offline_session();
    else return 1;
}
