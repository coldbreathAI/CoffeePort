// Libraries the game uses for system integration and online features.
// Online services (Miiverse, SpotPass, accounts) report "unavailable".
#include <atomic>
#include "../crashrec.h"
#include "../runtime.h"
#include "../input.h"
#include "../controller_reapply.h"
#include "olv_park.h"
#include "../rumble.h"
#include "../motion/motion.h"

namespace interp { bool repeat_input(); bool fresh_sticks(); void trace_read(const char*); uint64_t logic_steps(); }

// nn::Result: bit 31 set = failure
static constexpr uint32_t kResultOk = 0;
static constexpr uint32_t kResultFail = 0xA0000000;

HLE(nn_act, Initialize__Q2_2nn3actFv) { ret(c, kResultOk); }
HLE(nn_act, Finalize__Q2_2nn3actFv) { ret(c, kResultOk); }
HLE(nn_act, GetSlotNo__Q2_2nn3actFv) { ret(c, 1); }
HLE(nn_act, GetPrincipalId__Q2_2nn3actFv) { ret(c, 0); }
HLE(nn_act, GetParentalControlSlotNoEx__Q2_2nn3actFPUcUc) { st8(arg(c, 0), 1); ret(c, kResultOk); }
HLE(nn_act, IsSlotOccupied__Q2_2nn3actFUc) { ret(c, arg(c, 0) == 1 ? 1 : 0); }
HLE(nn_act, GetNumOfAccounts__Q2_2nn3actFv) { ret(c, 1); }
#ifndef NEXO_GENERIC
HLE(nn_act, GetMiiEx__Q2_2nn3actFP12FFLStoreDataUc) {
    if (arg(c, 0)) memset(mem::ptr(arg(c, 0)), 0, 96);
    ret(c, kResultFail);
}
#endif
HLE(nn_act, GetTransferableIdEx__Q2_2nn3actFPULUiUc) {
    if (arg(c, 0)) st64(arg(c, 0), 1);
    ret(c, kResultOk);
}

#ifndef NEXO_GENERIC
HLE(nn_ac, Initialize__Q2_2nn2acFv) { ret(c, kResultOk); }
HLE(nn_ac, Finalize__Q2_2nn2acFv) { ret(c, kResultOk); }
HLE(nn_ac, Connect__Q2_2nn2acFv) { ret(c, kResultFail); }
HLE(nn_ac, Close__Q2_2nn2acFv) { ret(c, kResultOk); }
HLE(nn_ac, GetLastErrorCode__Q2_2nn2acFPUi) { st32(arg(c, 0), 1100); ret(c, kResultOk); }
#endif

HLE(nn_boss, Initialize__Q2_2nn4bossFv) { ret(c, kResultFail); }
HLE(nn_boss, IsInitialized__Q2_2nn4bossFv) { ret(c, 0); }
HLE(nn_boss, Finalize__Q2_2nn4bossFv) {}

HLE(nn_boss, __ct__Q3_2nn4boss17PlayReportSettingFv) { ret(c, arg(c, 0)); }
HLE(nn_boss, __dt__Q3_2nn4boss17PlayReportSettingFv) {}
HLE(nn_boss, Initialize__Q3_2nn4boss17PlayReportSettingFPvUi) {}
HLE(nn_boss, Set__Q3_2nn4boss17PlayReportSettingFUiT1) { ret(c, 1); }
HLE(nn_boss, __ct__Q3_2nn4boss4TaskFv) { ret(c, arg(c, 0)); }
HLE(nn_boss, __dt__Q3_2nn4boss4TaskFv) {}
#ifndef NEXO_GENERIC
HLE(nn_boss, Initialize__Q3_2nn4boss4TaskFPCcUi) { ret(c, kResultFail); }
#endif
HLE(nn_boss, IsRegistered__Q3_2nn4boss4TaskCFv) { ret(c, 0); }
HLE(nn_boss, Register__Q3_2nn4boss4TaskFRQ3_2nn4boss11TaskSetting) { ret(c, kResultFail); }
HLE(nn_boss, StartScheduling__Q3_2nn4boss4TaskFb) { ret(c, kResultFail); }
HLE(nn_boss, Run__Q3_2nn4boss4TaskFb) { ret(c, kResultFail); }
HLE(nn_boss, Unregister__Q3_2nn4boss4TaskFv) { ret(c, kResultFail); }
HLE(nn_boss, UpdateLifeTimeSec__Q3_2nn4boss4TaskFL) { ret(c, kResultFail); }
HLE(nn_boss, __ct__Q3_2nn4boss10TaskResultFQ2_2nn6Result) { ret(c, arg(c, 0)); }
HLE(nn_boss, ErrorCode__Q3_2nn4boss10TaskResultCFv) { ret(c, 0); }
HLE(nn_boss, __ct__Q3_2nn4boss15NbdlTaskSettingFv) { ret(c, arg(c, 0)); }
HLE(nn_boss, __dt__Q3_2nn4boss15NbdlTaskSettingFv) {}
HLE(nn_boss, Initialize__Q3_2nn4boss15NbdlTaskSettingFPCcLT1) { ret(c, kResultFail); }
#ifndef NEXO_GENERIC
HLE(nn_boss, __ct__Q3_2nn4boss7TitleIDFUL) { ret(c, arg(c, 0)); }
#endif
HLE(nn_boss, __ct__Q3_2nn4boss5TitleFUiQ3_2nn4boss7TitleID) { ret(c, arg(c, 0)); }
HLE(nn_boss, __dt__Q3_2nn4boss5TitleFv) {}
HLE(nn_boss, GetOptoutFlag__Q3_2nn4boss5TitleCFv) { ret(c, 1); }
HLE(nn_boss, SetOptoutFlag__Q3_2nn4boss5TitleFb) { ret(c, kResultOk); }

HLE(nn_olv, Initialize__Q2_2nn3olvFPCQ3_2nn3olv15InitializeParam) { ret(c, kResultFail); }
HLE(nn_olv, IsInitialized__Q2_2nn3olvFv) { ret(c, 0); }
HLE(nn_olv, Finalize__Q2_2nn3olvFv) { ret(c, kResultOk); }

// Stubs, not implementations. Miiverse (nn_olv) is offline here, so the post objects get
// constructed empty and reports go nowhere. These replace the generated "unimplemented"
// fallback, so they no longer log to [hle].
HLE(nn_olv, __ct__Q3_2nn3olv18DownloadedPostDataFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, SetReportTypes__Q3_2nn3olv6ReportFUi) {}


namespace hle_olv { bool parked(){return true;} void set_parked(bool){} }
// ---- sockets / curl
#ifndef NEXO_GENERIC
HLE(nsysnet, socket_lib_init) { ret(c, 0); }
HLE(nsysnet, socket_lib_finish) { ret(c, 0); }
HLE(nsysnet, NSSLInit) { ret(c, 0); }
#endif
#ifndef NEXO_GENERIC
HLE(nsysnet, NSSLFinish) { ret(c, 0); }
#endif
HLE(nlibcurl, curl_global_init_mem) { ret(c, 0); }
HLE(nlibcurl, curl_global_cleanup) {}

// ---- proc_ui (foreground/background lifecycle)
#ifdef NEXO_GENERIC
#include "peripheral_services.inc"
#include "proc_session.inc"
#else
HLE(proc_ui, ProcUIInit) {}
HLE(proc_ui, ProcUIShutdown) {}
HLE(proc_ui, ProcUIRegisterCallback) {}
HLE(proc_ui, ProcUIDrawDoneRelease) {}
HLE(proc_ui, ProcUIProcessMessages) { ret(c, 0); }  // PROCUI_STATUS_IN_FOREGROUND
#endif

// ---- vpad (single player, with a separate GamePad display)
#include "../nexo_pad.h"
#include "guest_addr.h"
#include <cstring>
#include <mutex>

namespace nexo_pad {
void service_pro(Cpu* c);
}
#include "vpad_read.inc"

static void tp_to_screen(uint32_t out, uint32_t raw, int w, int h) {
    coffee_vpad::transform_touch(out,raw,w,h);
}
HLE(vpad, VPADGetTPCalibratedPoint) { tp_to_screen(arg(c, 1), arg(c, 2), 1280, 720); }
HLE(vpad, VPADGetTPCalibratedPointEx) {
    const auto res = arg(c, 1);
    tp_to_screen(arg(c, 2), arg(c, 3), res == 0 ? 1920 : res == 2 ? 854 : 1280,
                 res == 0 ? 1080 : res == 2 ? 480 : 720);
}
// The GamePad motor: the game sends a pattern of up to 120 bits (not bytes), played at 120 bits a
// second; it stops by itself at the end, and an empty pattern or VPADStopMotor stops it at once.
// rumble.h turns that into what the host controllers' motors do.
HLE(vpad, VPADControlMotor) {
    // (chan, uint8* pattern, uint8 length in bits) -> int32 error
    uint32_t chan = arg(c, 0), pattern = arg(c, 1), nbits = std::min<uint32_t>(arg(c, 2) & 0xFF, rumble::Motor::kMaxBits);
    uint8_t bits[rumble::Motor::kMaxBits / 8] = {};
    for (uint32_t i = 0; pattern && i < (nbits + 7) / 8; i++) bits[i] = ld8(pattern + i);
    TRACE("[pad] VPADControlMotor(%u, %u bits)", chan, nbits);
    rumble::gamepad_pattern(chan, pattern ? bits : nullptr, nbits);
    ret(c, 0);
}
HLE(vpad, VPADStopMotor) { rumble::gamepad_stop(arg(c, 0)); }
HLE(vpadbase, VPADBASEGetHeadphoneStatus) { ret(c, 0); }

// ---- padscore (Wii Remote / Pro Controller): see padscore.cpp

// ---- sysapp
HLE(sysapp, SYSLaunchSettings) { ret(c, 0); }
HLE(sysapp, SYSLaunchAccount) { ret(c, 0); }

HLE(sysapp, SYSSwitchToSyncControllerOnHBM) {ret(c,0);}
#ifdef NEXO_GENERIC
#include "sysapp_local.inc"
#else
HLE(sysapp, _SYSGetSystemApplicationTitleId) { ret64(c,0); }
#endif
