// SPDX-License-Identifier: MPL-2.0
#include <cassert>
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#undef TRACE
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#define TRACE(...)
#include "../src/hle/padscore.cpp"
#include "../src/hle/proc_session.inc"
bool writable_buffer(uint32_t addr,uint32_t size) { return pad_config::destination(addr,size); }
#include "../src/hle/power_session.inc"
extern "C" const unsigned long long nexo_title_id=0x0005000012345600ULL;
uint64_t timebase::guest_now() { return 0x1020304050607080ULL; }
uint32_t mem::runtime_alloc(uint32_t n,uint32_t align) {
    static uint32_t cursor=kMem2Start+0x7000;
    cursor=(cursor+align-1)&~(align-1);
    const auto p=cursor;
    cursor+=n;
    assert(cursor<kMem2Start+65536);
    return p;
}
PpcFunc dispatch::lookup(uint32_t addr) {
    return addr==0x02005000 || addr==0x02006000 ? +[](Cpu*) {} : nullptr;
}
static unsigned replies;
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
static bool pro_mode=true;
bool input::pro_controller() { return pro_mode; }
input::PadState test_pad;
input::PadState input::read() { return test_pad; }
static unsigned samples=0, motion_events=0, clears=0, sensor_failures=0;
static bool vibrating;
static unsigned saved;
void rumble::pro_motor(uint32_t chan, bool on) { assert(!chan); vibrating=on; }
int threads::current_core() { return 1; }
uint32_t guest_call(Cpu*, uint32_t fn, std::initializer_list<uint32_t> args) {
    if (fn==0x02007000) {
        assert(args.size()==2);
        const auto channel=*args.begin(), status=*(args.begin()+1);
        assert(channel<2 && status==(channel ? UINT32_MAX : uint32_t(-4)));
        assert(pad_config::mutex.try_lock());
        pad_config::mutex.unlock();
        ++sensor_failures;
        return 0;
    }
    if (fn==0x02006000) {
        assert(args.size()==1 && !*args.begin());
        assert(pad_config::mutex.try_lock());
        pad_config::mutex.unlock();
        assert(motor_guard.try_lock());
        motor_guard.unlock();
        assert(!connected(0));
        ++clears;
        Cpu nested{};
        imp_padscore_WPADStartClearDevice(&nested);
        return 0;
    }
    if (fn==0x02005000) {
        assert(args.size()==2 && !*args.begin() && !*(args.begin()+1));
        assert(pad_config::mutex.try_lock());
        pad_config::mutex.unlock();
        ++replies;
        return 0;
    }
    if (fn==0x02003000) {
        assert(args.size()==1 && !*args.begin());
        ++samples;
        return 0;
    }
    if (fn==0x02004000) {
        assert(args.size()==2 && !*args.begin() && *(args.begin()+1)==(motion_events ? uint32_t(-2):0));
        ++motion_events;
        return 0;
    }
    assert(fn==0x02001000 && args.size()==1 && *args.begin()==27);
    ++saved;
    return 0;
}
static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args={}) {
    Cpu c{};
    std::copy(args.begin(),args.end(),c.r+3);
    fn(&c);
    return c.r[3];
}
int main() {
    constexpr uint32_t base=mem::kMem2Start, bytes=65536;
    auto* data=mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)==data);
#endif
    std::memset(data,0xa5,bytes);
    constexpr uint32_t buffer=base+0x100, scratch=base+0x500;
    constexpr uint32_t queue=base+0x1000, slots=queue+0x100;
    st32(queue,0x0301abcd);
    st32(queue+4,slots);
    st32(queue+8,4);
    assert(call(imp_padscore_WPADiIsAvailableCmdQueue,{queue,1}));
    assert(!call(imp_padscore_WPADiIsAvailableCmdQueue,{queue,2}));
    call(imp_padscore_WPADiClearQueue,{queue});
    assert(ld32(queue)==0xabcd && ld32(queue+4)==slots && ld32(queue+8)==4);
    assert(call(imp_padscore_WPADiIsAvailableCmdQueue,{queue,3}));
    assert(!call(imp_padscore_WPADiIsAvailableCmdQueue,{queue,4}));
    st32(queue+4,UINT32_MAX-3);
    assert(!call(imp_padscore_WPADiIsAvailableCmdQueue,{queue,1}));
    st32(queue+4,slots);
    st32(queue+8,UINT32_MAX);
    assert(!call(imp_padscore_WPADiIsAvailableCmdQueue,{queue,1}));
    call(imp_padscore_WPADiClearQueue,{UINT32_MAX-3});
    assert(call(imp_padscore_WPADiGetGameType)==0x80);
    call(imp_padscore_wpad_im_setup);
    call(imp_padscore_wpad_im_state_inactive,{0});
    assert(idle_policy::events==2);
    call(imp_padscore_wpad_im_state_active,{0});
    call(imp_padscore_wpad_im_state_home,{4,2});
    call(imp_padscore_wpad_im_state_power);
    assert(idle_policy::events==99 && idle_policy::home_type==4 && idle_policy::home_index==2);
    call(imp_padscore_wpad_im_teardown);
    idle_policy::events=0;
    call(imp_padscore_wpad_im_state_active,{0});
    assert(!idle_policy::events);
    assert(!call(imp_padscore_WPADIsEnabledWBC));
    assert(!call(imp_padscore_WBCGetProductArea,{0xa5a5a5a5}));
    call(imp_padscore_WPADEnableWBC);
    assert(call(imp_padscore_WPADIsEnabledWBC) && call(imp_padscore_WPADIsEnableWBC));
    assert(call(imp_padscore_WBCRead)==UINT32_MAX);
    // Enabling Balance Board discovery does not create physical sensors.
    assert(!call(imp_padscore_WBCGetABSWeight));
    assert(!call(imp_padscore_WBCGetCalibrationStatus));
    assert(!call(imp_padscore_WBCSetupCalibration));
    assert(call(imp_padscore_WBCGetTCWeight,{buffer,scratch})==UINT32_MAX);
    assert(call(imp_padscore_WBCGetTGCWeight,{buffer,scratch})==UINT32_MAX);
    assert(ld32(buffer)==0xa5a5a5a5 && ld32(scratch)==0xa5a5a5a5);
    assert(!call(imp_padscore_WPADGetRadioSensitivity,{0}));
    for (auto fn : {imp_padscore_WPADSetVSMInputSource,imp_padscore_WPADSetVSMLEDDrivePWMDuty,
                    imp_padscore_WPADSetVSMPOT1State,imp_padscore_WPADSetVSMPOT2State}) {
        call(fn,{0,1,0x02007000});
        call(fn,{1,1,0x02007000});
        call(fn,{0,1,0});
    }
    assert(sensor_failures==8);
    assert(call(imp_padscore_WPADGetAcceptConnection));
    assert(!call(imp_padscore_WBCGetProductArea,{UINT32_MAX}));
    assert(call(imp_padscore_WPADIsEnabledWBC));
    assert(!call(imp_padscore_WPADSetClearDeviceCallback,{0x02006000}));
    call(imp_padscore_WPADControlMotor,{0,1});
    assert(vibrating);
    call(imp_padscore_WPADStartClearDevice);
    assert(clears==1 && !vibrating && !connected(0));
    assert(call(imp_padscore_WPADSetClearDeviceCallback,{0})==0x02006000);
    call(imp_padscore_WPADSetAcceptConnection,{1});
    assert(connected(0));
    call(imp_padscore_WPADSetAcceptConnection,{0});
    assert(!call(imp_padscore_WPADGetAcceptConnection));
    assert(!call(imp_padscore_WPADProbe,{0,base}));
    call(imp_padscore_WPADDisconnect,{0});
    assert(call(imp_padscore_WPADProbe,{0,base})==UINT32_MAX);
    call(imp_padscore_WPADSetAcceptConnection,{1});
    assert(!call(imp_padscore_WPADProbe,{0,base}));
    assert(call(imp_padscore_WPADGetInfo,{1,buffer})==uint32_t(-2));
    assert(call(imp_padscore_WPADControlDpd,{0,1})==uint32_t(-4));
    assert(call(imp_padscore_WPADControlLed,{0,16})==uint32_t(-8));
    assert(!call(imp_padscore_WPADControlLed,{0,3,0x02005000}));
    assert(!call(imp_padscore_WPADGetInfoAsync,{0,buffer,0x02005000}));
    assert(replies==2 && ld8(buffer+0x14)==4 && ld8(buffer+0x15)==3 && ld8(buffer+0x18)==0xa5);
    assert(call(imp_padscore_WPADGetInfoAsync,{0,buffer,0x02005004})==uint32_t(-4));
    assert(call(imp_padscore_WPADGetInfoAsync,{0,UINT32_MAX-3,0x02005000})==uint32_t(-4));
    assert(replies==2);
    st16(buffer+2,650); st16(buffer+4,uint16_t(-650)); st16(buffer+6,10);
    call(imp_padscore_WPADClampAcc,{0,buffer,0});
    assert(ld16(buffer+2)==396 && int16_t(ld16(buffer+4))==-396 && ld16(buffer+6)==10);
    call(imp_padscore_WPADClampAcc,{0,buffer,1});
    assert(ld16(buffer+2)==280 && int16_t(ld16(buffer+4))==-280);
    call(imp_padscore_WPADGetCLTriggerThreshold,{0,buffer,buffer+1});
    assert(ld16(buffer)==0x8080);
    st8(buffer+0x28,2); st16(buffer+0x2a,0); st16(buffer+0x34,0x7f80);
    call(imp_padscore_WPADClampTrigger,{0,buffer,1});
    assert(ld16(buffer+0x34)==0xff);
    std::memset(mem::ptr(buffer),0xa5,0x90);
    Cpu interval{};
    interval.r[3]=0x1234;
    interval.r[4]=buffer;
    const auto sensitivity=pad_config::dpd_sensitivity.load();
    imp_padscore_KPADSetObjInterval(&interval);
    assert(interval.r[3]==0x1234 && interval.r[4]==buffer);
    assert(ld32(buffer)==0xa5a5a5a5 && pad_config::dpd_sensitivity==sensitivity);
    call(imp_padscore_WPADGetAccGravityUnit,{0,0,scratch+2});
    assert(ld16(scratch)==0xa5a5 && ld16(scratch+2)==99 && ld16(scratch+4)==99);
    assert(ld16(scratch+6)==99 && ld16(scratch+8)==0xa5a5);
    call(imp_padscore_WPADGetAccGravityUnit,{7,0,scratch+8});
    assert(ld16(scratch+8)==0xa5a5);
    st64(scratch,0x02000180002307ffull);
    call(imp_padscore_WPADGetCalibratedDPDObject,{scratch+8,scratch});
    assert(ld64(scratch+8)==ld64(scratch) && ld16(scratch+16)==0xa5a5);
    call(imp_padscore_KPADSetReviseMode,{0,1});
    call(imp_padscore_WPADRestoreDpdData,{0,0,1,1});
    assert(pad_config::remote[0].revise && !pad_config::remote[1].revise);
    assert(pad_config::remote[1].request_ir && !pad_config::remote[0].request_ir);
    st8(scratch,0x1f);
    assert(call(imp_padscore_WPADiHIDParser,{0,scratch})==UINT32_MAX);
    st8(scratch,0x30);
    assert(call(imp_padscore_WPADiHIDParser,{0,scratch})==uint32_t(-4));
    assert(call(imp_padscore_WPADiHIDParser,{1,scratch})==UINT32_MAX);
    assert(call(imp_padscore_WPADiHIDParser,{0,UINT32_MAX})==UINT32_MAX);
    call(imp_padscore_WPADControlMotor,{0,1});
    assert(vibrating);
    call(imp_padscore_WPADDisableBluetooth);
    assert(!vibrating && !call(imp_padscore_WPADIsEnabledURC));
    call(imp_padscore_WPADEnableURCC,{1});
    assert(call(imp_padscore_WPADIsEnabledURC));
    call(imp_padscore_WPADEnableURCC,{0});
    assert(!call(imp_padscore_WPADIsEnabledURC));
    assert(call(imp_padscore_WPADProbe,{0,base})==UINT32_MAX && ld32(base)==253);
    call(imp_padscore_WPADEnableURCC,{1});
    assert(!call(imp_padscore_WPADProbe,{0,base}) && ld32(base)==31);
    assert(!call(imp_padscore_WPADSetDataFormat,{0,22}));
    assert(call(imp_padscore_WPADGetDataFormat,{0})==22);
    call(imp_padscore_WPADSetAutoSamplingBuf,{0,buffer,2});
    assert(!call(imp_padscore_WPADSetSamplingCallback,{0,0x02003000}));
    test_pad.buttons=input::kA; test_pad.lx=1;
    call(imp_padscore_WPADRead,{0,scratch});
    assert(samples==1 && ld32(buffer+0x2c)==0x10 && ld16(buffer+0x30)==1024);
    assert(!call(imp_padscore_WPADGetLatestIndexInBuf));
    test_pad.buttons=input::kB;
    call(imp_padscore_WPADRead,{0,scratch});
    assert(samples==2 && ld32(buffer+0x6c)==0x40 && ld32(buffer+0x80)==0xa5a5a5a5);
    assert(call(imp_padscore_WPADGetLatestIndexInBuf)==1);
    call(imp_padscore_WPADSetAutoSamplingBuf,{0,UINT32_MAX-3,4});
    call(imp_padscore_WPADRead,{0,UINT32_MAX-3});
    assert(samples==2);
    call(imp_padscore_WPADiCopyOut,{0});
    assert(samples==3);
    call(imp_padscore_KPADGetUnifiedWpadStatus,{0,scratch,1});
    assert(ld8(scratch+0x40)==22 && ld32(scratch+0x2c)==0x40);
    call(imp_padscore_KPADSetControlMplsCallback,{0,0x02004000});
    call(imp_padscore_KPADEnableMpls,{0,5});
    assert(motion_events==2 && call(imp_padscore_KPADGetMplsStatus)==0);
    assert(call(imp_padscore_WBCRead)==UINT32_MAX);
    call(imp_padscore_KPADEnableAimingMode,{1});
    assert(call(imp_padscore_KPADIsEnableAimingMode,{1}) && !call(imp_padscore_KPADIsEnableAimingMode,{0}));
    Cpu cfg{};
    cfg.f[1].ps0=.75; cfg.f[2].ps0=.25;
    imp_padscore_KPADSetHoriParam(&cfg);
    call(imp_padscore_KPADGetHoriParam,{0,base,base+4});
    assert(ldf32(base)==.75f && ldf32(base+4)==.25f);
    for (unsigned i=0;i<17;++i) st16(scratch+2*i,0x3042);
    call(imp_padscore_WPADSetGameTitleUtf16,{scratch});
    auto& title=pad_config::remote[0].pending_title;
    assert(title[0]==0x3042 && title[15]==0x3042 && !title[16]);
    assert(!pad_config::remote[1].pending_title[0]);
    st16(scratch+30,0xd800);
    call(imp_padscore_WPADSetGameTitleUtf16,{scratch});
    assert(title[14]==0x3042 && !title[15]);
    st32(scratch,0x00550000);
    call(imp_padscore_WPADSetGameTitleUtf16,{scratch});
    call(imp_padscore_WPADSetGameTitleUtf16,{UINT32_MAX-1});
    assert(title[0]==0x55 && !title[1] && !title[14]);
    assert(call(imp_padscore_WPADGetGameTitleUtf16,{0,scratch})==uint32_t(-4));
    call(imp_padscore_KPADShutdown);
    assert(!title[0]);
    assert(!call(imp_padscore_KPADIsEnableAimingMode,{1}) && !call(imp_padscore_WPADSetSamplingCallback,{0,0}));
    assert(call(imp_padscore_WPADIsMotorEnabled));
    call(imp_padscore_WPADControlMotor,{0,1});
    assert(vibrating);
    call(imp_padscore_WPADEnableMotor,{0});
    assert(!vibrating && !call(imp_padscore_WPADIsMotorEnabled));
    call(imp_padscore_WPADControlMotor,{0,1});
    assert(!vibrating);
    call(imp_padscore_WPADEnableMotor,{1});
    call(imp_padscore_WPADControlMotor,{1,1});
    assert(!vibrating);
    call(imp_padscore_WPADControlMotor,{0,1});
    assert(vibrating);
    call(imp_padscore_WPADControlMotor,{0,0});
    assert(!vibrating);
    assert(call(imp_padscore_KPADGetMaxControllers)==4);
    assert(call(imp_padscore_KPADSetMaxControllers,{3})!=0);
    assert(call(imp_padscore_KPADSetMaxControllers,{7})==0);
    assert(call(imp_padscore_KPADGetGameMaxControllers)==7);
    call(imp_padscore_KPADShutdown);
    assert(call(imp_padscore_KPADGetMaxControllers)==4);
    test_pad={}; test_pad.lx=.1f;
    call(imp_padscore_WPADRecalibrate,{0});
    assert(call(imp_padscore_WPADGetCalibrationStatus,{0}));
    call(imp_padscore_WPADSetDataFormat,{0,22});
    call(imp_padscore_WPADRead,{0,scratch});
    assert(!ld16(scratch+0x30));
    test_pad.lx=1;
    call(imp_padscore_WPADRead,{0,scratch});
    assert(ld16(scratch+0x30)==1024);
    pro_mode=false;
    call(imp_padscore_WPADEnableWiiRemote,{1});
    assert(call(imp_padscore_WPADProbe,{0,base})==UINT32_MAX);
    call(imp_padscore_WPADEnableURCC,{0});
    assert(!call(imp_padscore_WPADProbe,{0,base}) && !ld32(base));
    assert(!call(imp_padscore_WPADIsMplsIntegrated));
    call(imp_padscore_KPADEnableMpls,{0,4});
    assert(!call(imp_padscore_KPADGetMplsStatus));
    auto& host=coffee_vpad::state;
    input::PadState held{};
    held.buttons=input::kA|input::kLeft;
    held.touch=true; held.tx=.75; held.ty=.25;
    host.push(held);
    assert(!call(imp_padscore_WPADIsEnabledWBC));
    assert(!call(imp_padscore_WBCGetProductArea,{0xa5a5a5a5}));
    assert(call(imp_padscore_WPADControlDpd,{0,2})==uint32_t(-8));
    assert(!call(imp_padscore_WPADControlDpd,{0,5,0x02005000}));
    assert(call(imp_padscore_WPADIsDpdEnabled,{0}) && call(imp_padscore_WPADGetDpdFormat,{0})==5);
    assert(!call(imp_padscore_WPADGetInfo,{0,scratch}) && ld32(scratch)==1);
    call(imp_padscore_WPADEnableSensorBar,{1});
    call(imp_padscore_WPADSetDataFormat,{0,9});
    st16(scratch+0x5a,0xface);
    call(imp_padscore_WPADRead,{0,scratch});
    assert(ld16(scratch+8)==ld16(scratch+0x2a) && ld16(scratch+0x32)==1 && ld16(scratch+0x5a)==0xface);
    call(imp_padscore_WPADControlDpd,{0,0});
    assert(!call(imp_padscore_WPADIsDpdEnabled,{0}));
    assert(!call(imp_padscore_WPADAttachDummyExtension,{0,3}));
    for (unsigned ext:{1u,2u}) {
        assert(call(imp_padscore_WPADAttachDummyExtension,{0,ext}));
        assert(!call(imp_padscore_WPADAttachDummyExtension,{0,ext}));
        assert(call(imp_padscore_WPADiIsDummyExtension));
        assert(!call(imp_padscore_WPADProbe,{0,base}) && ld32(base)==ext);
        held.lx=1;
        held.buttons|=input::kL;
        host.push(held);
        call(imp_padscore_WPADSetDataFormat,{0,ext*3});
        auto end=ext==1 ? 0x32 : 0x36;
        st16(scratch+end,0xface);
        call(imp_padscore_WPADRead,{0,scratch});
        assert(ld8(scratch+0x28)==ext && ld16(scratch+end)==0xface);
        assert(ext==1 ? ld8(scratch+0x30)==127 : ld16(scratch+0x2c)==511);
        assert(call(imp_padscore_KPADReadEx,{0,scratch,1,base})==1);
        assert(ld8(scratch+0x5c)==ext && ldf32(scratch+(ext==1 ? 0x60 : 0x6c))==1);
        assert(call(imp_padscore_WPADDetachDummyExtension));
        assert(!call(imp_padscore_WPADiIsDummyExtension));
    }
    assert(host.available==3); // Parallel WPAD reads never consume GamePad events.
    host.flush();
    held.lx=0;
    held.buttons=input::kA|input::kLeft;
    host.push(held);
    constexpr uint32_t cb=0x02005000;
    assert(ld32(call(imp_padscore_WPADiGetGameCode))==uint32_t(nexo_title_id));
    assert(call(imp_padscore_WPADiReadGameData,{0,scratch,4,0,cb})==uint32_t(-6));
    st32(scratch,0x00410000);
    call(imp_padscore_WPADSetGameTitleUtf16,{scratch});
    st32(scratch,0x01234567);
    assert(!call(imp_padscore_WPADiWriteGameData,{0,scratch,4,0,cb}));
    assert(!call(imp_padscore_WPADiReadGameData,{0,buffer,4,0,cb}) && ld32(buffer)==0x01234567);
    assert(!call(imp_padscore_WPADGetGameTitleUtf16,{0,buffer}));
    assert(ld32(ld32(buffer))==0x00410000 && !ld16(ld32(buffer)+32));
    assert(!call(imp_padscore_WPADGetGameDataTimeStamp,{0,buffer}) && ld64(buffer)==timebase::guest_now());
    assert(!call(imp_padscore_WPADReadMemoryAsync,{0,buffer,4,0x9a,cb}) && ld32(buffer)==0x01234567);
    assert(!call(imp_padscore_WPADWriteMemoryAsync,{0,scratch,4,0x16fc,cb}));
    assert(call(imp_padscore_WPADWriteMemoryAsync,{0,scratch,4,0x16fd,cb})==uint32_t(-4));
    assert(call(imp_padscore_WPADReadMemoryAsync,{0,buffer,4,0x04000000,cb})==uint32_t(-4));
    assert(call(imp_padscore_WPADiWriteGameData,{0,scratch,4,UINT32_MAX,cb})==uint32_t(-4));
    assert(call(imp_padscore_WPADiReadGameData,{0,UINT32_MAX-1,4,0,cb})==uint32_t(-4));
    assert(replies==7);
    call(imp_padscore_WPADSetSensorBar,{1});
    call(imp_padscore_KPADEnableDPD,{0});
    assert(call(imp_padscore_WPADGetDpdFormat,{0})==1);
    auto poll=[&]{
        assert(call(imp_padscore_KPADReadEx,{0,scratch,1,base})==1);
        assert(!ld32(base) && ld32(scratch)==0x801);
    };
    poll();
    assert(ld32(scratch+4)==0x801 && ld8(scratch+0x5e)==1);
    assert(ldf32(scratch+0x20)==.5f && ldf32(scratch+0x24)==-.5f);
    assert(call(imp_padscore_KPADCalibrateDPD,{0})==2);
    poll();
    assert(!ld32(scratch+4) && !ldf32(scratch+0x20));
    assert(host.available==1); // KPAD never drains VPAD transition history
    auto& pose=host.pose;
    pose.started=true;
    pose.value.acc={0,-1,0};
    pose.value.acc_magnitude=1;
    pose.value.gyro={.01f,0,0};
    assert(call(imp_padscore_WPADIsMplsIntegrated));
    assert(!call(imp_padscore_WPADIsMplsAttached,{0,base,0}) && ld32(base)==1);
    call(imp_padscore_KPADEnableMpls,{0,4});
    assert(call(imp_padscore_KPADGetMplsStatus)==4 && call(imp_padscore_WPADiGetMplsStatus)==4);
    assert(!call(imp_padscore_WPADProbe,{0,base}) && ld32(base)==5);
    poll();
    assert(ld8(scratch+0x5c)==5 && !ldf32(scratch+0xb0)); // workspace required
    call(imp_padscore_KPADSetMplsWorkarea,{base+0x4000});
    call(imp_padscore_KPADStartMplsCalibration,{0});
    auto progress=[] {
        Cpu c{};
        imp_padscore_KPADWorkMplsCalibration(&c);
        return c.f[1].ps0;
    };
    poll();
    assert(ldf32(scratch+0xb0)==.01f && progress()==1);
    for (unsigned i=0;i<24;i++) { ++pose.last; poll(); }
    assert(!progress() && call(imp_padscore_WPADGetCalibrationStatus));
    assert(std::abs(ldf32(scratch+0xb0))<.0001f);
    pose.value.gyro={.11f,0,0};
    pose.value.angle={.125f,0,0};
    poll();
    assert(std::abs(ldf32(scratch+0xb0)-.1f)<.0001f && ldf32(scratch+0xbc)==.125f);
    st32(buffer+28,0xfeedfeed);
    call(imp_padscore_WPADiGetMplsCalibration,{0,buffer,buffer+32});
    assert(ldf32(buffer)==8192.f && ld32(buffer+24)==2000 && ld32(buffer+56)==440);
    assert(ld32(buffer+28)==0xfeedfeed);
    call(imp_padscore_KPADStopMplsCalibration,{0});
    assert(progress()<0);
    call(imp_padscore_WPADSetDataFormat,{0,16});
    st16(scratch+0x3e,0xface);
    call(imp_padscore_WPADRead,{0,scratch});
    assert(ld16(scratch)==0x801 && ld16(scratch+4)==uint16_t(-99));
    assert(ld8(scratch+0x36)==0x8e && ld16(scratch+0x38)>8192);
    assert(ld16(scratch+0x3e)==0xface);
    call(imp_padscore_WPADSetAutoSamplingBuf,{0,buffer,2});
    poll(); poll();
    assert(ld16(buffer+0x3e)==0x801 && ld8(buffer+0x3e + 0x36)==0x8e);
    held.buttons|=input::kL|input::kZL;
    held.lx=1;
    host.push(held);
    call(imp_padscore_KPADEnableMpls,{0,5});
    assert(call(imp_padscore_KPADGetMplsStatus)==5);
    assert(call(imp_padscore_KPADReadEx,{0,scratch,1,base})==1);
    assert(ld8(scratch+0x5c)==6 && ldf32(scratch+0x60)==1 && ld32(scratch+0x7c)==0x6000);
    call(imp_padscore_KPADEnableMpls,{0,7});
    assert(call(imp_padscore_KPADGetMplsStatus)==7);
    assert(call(imp_padscore_KPADReadEx,{0,scratch,1,base})==1);
    assert(ld8(scratch+0x5c)==7 && ldf32(scratch+0x7c)==1);
    call(imp_padscore_WPADRead,{0,scratch});
    assert(ld16(scratch+0x2c)==511 && ld8(scratch+0x34)==255 && ld8(scratch+0x36)==0xcf);
    held.buttons=input::kA|input::kLeft;
    call(imp_padscore_KPADEnableMpls,{0,4});
    pose.detach();
    held.touch=false; host.push(held);
    poll();
    assert(!ld8(scratch+0x5e) && !ld8(scratch+0x5c) && !ldf32(scratch+0xb0));
    assert(!call(imp_padscore_KPADGetMplsStatus));
    assert(call(imp_padscore_KPADCalibrateDPD,{0})==UINT32_MAX);
    call(imp_padscore_KPADDisableMpls,{0});
    call(imp_padscore_WPADEnableWiiRemote,{0});
    assert(call(imp_padscore_WPADProbe,{0,base})==UINT32_MAX);
    call(imp_padscore_KPADShutdown);
    pro_mode=true;
    for (unsigned i=0;i<4;i++) stf64(scratch+i*8,i+.25);
    assert(!call(imp_padscore_WBCSetZEROPoint,{scratch,4}));
    assert(call(imp_padscore_WBCSetZEROPoint,{scratch,5})==uint32_t(-4));
    assert(!call(imp_padscore_WBCGetZEROPoint,{buffer,4}));
    assert(ldf64(buffer)==.25 && ldf64(buffer+24)==3.25);
    call(imp_padscore_KPADResetWbcZeroPoint);
    assert(call(imp_padscore_WBCGetZEROPoint,{buffer,4})==UINT32_MAX);
    call(imp_proc_ui_ProcUIInit,{0x02002000});
    assert(!call(imp_proc_ui_ProcUIInShutdown));
    call(imp_proc_ui_ProcUISetSaveCallback,{0x02001000,27});
    Cpu c{};
    cafe_proc::messages(&c,true);
    cafe_proc::messages(&c,true);
    assert(saved==1 && call(imp_proc_ui_ProcUIInShutdown));
    call(imp_proc_ui_ProcUIShutdown);
    call(imp_proc_ui_ProcUIInit);
    assert(!call(imp_proc_ui_ProcUIInShutdown));
    cafe_proc::messages(&c,true);
    assert(saved==1);
}
