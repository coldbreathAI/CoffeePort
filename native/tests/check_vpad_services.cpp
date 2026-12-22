// SPDX-License-Identifier: MPL-2.0
#include <cassert>
#include <cstring>
#include "../src/runtime.h"
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
namespace nexo_pad { void service_pro(Cpu*) {} }
#include "../src/hle/vpad_read.inc"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif
HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
bool input::pro_controller() { return false; }
static unsigned sampled_count=0;
uint32_t guest_call(Cpu*,uint32_t fn,std::initializer_list<uint32_t> args) {
    assert(fn==0x02001000 && args.size()==1 && !*args.begin());
    ++sampled_count;
    return 0;
}
nexo_pad::Sample input_sample;
unsigned coffee_vpad::consume(Sample* dest,unsigned count) {
    return state.read(dest,count,input_sample.consume());
}
static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args={}) {
    Cpu cpu{};
    std::copy(args.begin(),args.end(),cpu.r+3);
    fn(&cpu);
    return cpu.r[3];
}
int main() {
    using namespace coffee_vpad;
    constexpr uint32_t base=mem::kMem2Start, bytes=65536;
    auto* data=mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==data);
#else
    assert(mmap(data,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0)==data);
#endif
    std::memset(data,0xa5,bytes);
    call(imp_vpad_VPADSetTVMenuInvalid,{0,1});
    assert(gamepad[0].tv_disabled && !call(imp_vpad_VPADGetTVMenuStatus,{0}));
    call(imp_vpad_VPADSetTVMenuInvalid,{0,0});
    assert(!gamepad[0].tv_disabled && !call(imp_vpad_VPADGetTVMenuStatus,{0}));
    Cpu magnetic{};
    auto weight=[&](unsigned channel) {
        magnetic.r[3]=channel;
        imp_vpad_VPADIsStartedGyroMagRevise(&magnetic);
        return magnetic.f[1].ps0;
    };
    assert(weight(0)==-1.);
    call(imp_vpad_VPADStartGyroMagRevise,{0});
    assert(weight(0)==0. && weight(1)==-1.);
    call(imp_vpad_VPADStopGyroMagRevise,{0});
    assert(weight(0)==-1.);
    constexpr uint32_t st=base+16, cmd=base+0x2000, err=base;
    input::PadState p;
    auto sample=[&](){ state.push(p); input_sample.push(p); };
    auto read=[&](uint32_t count){return call(imp_vpad_VPADRead,{0,st,count,err});};
    assert(call(imp_vpad_VPADRead,{1,st,1,err})==0 && ld32(err)==0xfffffffeu);
    assert(!call(imp_vpad_VPADRead,{0,0xfffffff0,16,err}) && ld32(err)==0xffffffffu);
    assert(!read(0) && ld32(st)==0xa5a5a5a5u);
    call(imp_vpad_VPADSetButtonProcMode,{0,1});
    call(imp_vpad_VPADSetButtonProcMode,{1,0});
    assert(call(imp_vpad_VPADGetButtonProcMode)==1);
    p.buttons=input::kA; sample();
    p.buttons=0; sample();
    p.buttons=input::kB; p.touch=true; p.tx=.5f; p.ty=.25f; sample();
    assert(read(16)==3 && !ld32(err));
    assert(ld32(st)==input::kB && ld32(st+4)==input::kB);
    assert(ld16(st+0x56)==1 && ld16(st+0x5E)==1 && ld16(st+0x66)==1);
    assert(ld32(st+0xac+8)==input::kA && ld32(st+0x158+4)==input::kA);
    assert(ld32(st+0x204)==0xa5a5a5a5u && ldf32(st+0x28)==1.f);
    assert(read(1)==1 && !ld32(st+4) && !ld32(st+8));
    assert(!call(imp_vpad_VPADSetAudioVolumeOverride,{0,1,85}));
    assert(call(imp_vpad_VPADSetAudioVolumeOverride,{1,1,90})==UINT32_MAX);
    assert(read(1)==1 && ld8(st+0xa0)==85 && ld8(st+0xa3)==85);
    assert(audio::drc_volume(3000)==1000);
    assert(!call(imp_vpad_VPADSetAudioVolumeOverride,{0,0,85}));
    assert(read(1)==1 && ld8(st+0xa0)==255 && audio::drc_volume(3000)==3000);
    call(imp_vpad_VPADSetButtonProcMode,{0,0});
    p.buttons=input::kX;p.touch=false; sample();p.buttons=0;sample();
    assert(read(16)==2 && ld32(st)==input::kX && ld32(st+0xac)==input::kX);
    assert(read(16)==1 && ld32(st+8)==input::kX);
    p.lx=.05f; p.rx=.8f; sample();
    call(imp_vpad_VPADSetStickOrigin);
    assert(read(1)==1 && !ldf32(st+12) && ldf32(st+0x14)>.79f);
    p.lx=1.f; sample(); read(1); assert(ldf32(st+12)==1.f);
    for (int i=0;i<32;++i) sample();
    assert(read(32)==16 && ld32(st+16*0xAC)==0xa5a5a5a5u);
    Cpu c{}; c.f[1].ps0=.5; c.f[2].ps0=.25; c.f[3].ps0=-.5;
    imp_vpad_VPADSetGyroAngle(&c);
    assert(read(1)==1 && ldf32(st+0x44)==.5f && ldf32(st+0x4c)==-.5f);
    float m[]={0,1,0,-1,0,0,0,0,1};
    for (int i=0;i<9;i++) stf32(cmd+i*4,m[i]);
    call(imp_vpad_VPADSetGyroDirection,{0,cmd});
    call(imp_vpad_VPADSetGyroDirReviseBase,{0,cmd});
    assert(state.pose.reference.axis[0].y==1.f);
    stf32(cmd+4,NAN);
    call(imp_vpad_VPADSetGyroDirection,{0,cmd});
    call(imp_vpad_VPADSetGyroDirection,{0,0xfffffffc});
    read(1);
    assert(ldf32(st+0x70)==1.f && ldf32(st+0x78)==-1.f);
    Pose q; Motion cfg;
    auto add=[&](uint64_t id,Vec3 v,uint64_t t=5000000){return q.update(id,t,v,{0,0,-1},cfg);};
    assert(add(1,{1,1,1}) && !q.value.angle.length());
    assert(!add(1,{1,1,1}) && !add(2,{0,NAN,0}));
    for (int i=2;i<=101;++i) assert(add(i,{0,.5f,0}));
    assert(std::abs(q.value.angle.z-.25f)<.0001f);
    assert(std::abs(q.read().dir[0].y-1.f)<.0001f && q.value.acc.y==-1);
    assert(add(102,{1,1,1},200000000) && !q.value.gyro.length());
    q.detach();
    assert(add(1,{1,1,1}) && !q.value.gyro.length());
    cfg.direction=true;cfg.direction_weight=1;
    assert(add(2,{0,0,0}) && q.read().dir[0].x==1.f);
    cfg.gain[0]=2;assert(add(3,{.25f,0,0}) && std::abs(q.value.gyro.x+.5f)<.0001f);
    call(imp_vpad_VPADShutdown);
    p={}; p.lx=.04f; p.ly=.71f; p.rx=.15f;
    call(imp_vpad_VPADEnableStickCrossClamp);
    call(imp_vpad_VPADDisableStickCrossClamp,{1});
    sample(); read(1); assert(!ldf32(st+12) && ldf32(st+16)>.7f);
    call(imp_vpad_VPADDisableStickCrossClamp);
    call(imp_vpad_VPADSetRStickClampThreshold,{0,24000,8000});
    call(imp_vpad_VPADSetRStickClampThreshold,{0,4000,8000});
    call(imp_vpad_VPADGetRStickClampThreshold,{0,cmd,cmd+4});
    assert(ld32(cmd)==24000 && ld32(cmd+4)==8000);
    sample(); read(1); assert(ldf32(st+12)>0 && !ldf32(st+20));
    call(imp_vpad_VPADDisableRStickZeroClamp);
    sample(); read(1); assert(ldf32(st+20)>.19f);
    call(imp_vpad_VPADShutdown);
    assert(!requested && !state.pose.value.angle.length());
    nexo_pad::sample_motion=[](uint32_t dst, float x, float y) {
        assert(x>.7f && !y && !ldf32(dst+0x38));
        stf32(dst+0x1c,x);
    };
    p={}; p.rx=.8f;
    state.pose.value.gyro={1,2,3};
    sample(); sample();
    assert(read(2)==1 && !ld32(st) && !ldf32(st+0x14) && ldf32(st+0x1c)>.7f);
    nexo_pad::sample_motion=nullptr;
    sample(); sample();
    assert(read(2)==2 && ldf32(st+0x14)>.7f && ldf32(st+0x38)==1);

    call(imp_vpad_VPADShutdown);
    assert(!call(imp_vpad_VPADSetSamplingCallback,{0,0x02001000}));
    assert(read(1)==1 && sampled_count==1);
    assert(call(imp_vpad_VPADSetSamplingCallback,{0,0})==0x02001000);
    assert(read(1)==1 && sampled_count==1);
    Cpu tp{};
    tp.r[1]=base+0x4000;
    tp.r[3]=cmd; tp.r[4]=100; tp.r[5]=4000; tp.r[6]=tp.r[7]=0;
    tp.r[8]=3300; tp.r[9]=400; tp.r[10]=1280;
    st32(tp.r[1]+8,720);
    imp_vpad_VPADCalcTPCalibrationParam(&tp);
    assert(tp.r[3]==1 && ld16(cmd)==100 && ld16(cmd+2)==96);
    tp.r[3]=cmd; tp.r[8]=100;
    imp_vpad_VPADCalcTPCalibrationParam(&tp);
    assert(tp.r[3]==UINT32_MAX && ld16(cmd)==100);
    call(imp_vpad_VPADSetTPCalibrationParam,{0,cmd});
    st16(st,1700); st16(st+2,2200); st16(st+4,1); st16(st+6,3);
    transform_touch(st,st,1920,1080);
    assert(ld16(st)==960 && ld16(st+2)==540 && ld16(st+4)==1 && ld16(st+6)==3);
    assert(!call(imp_vpad_VPADResetTPToDefault));
    call(imp_vpad_VPADGetTPCalibrationParam,{0,cmd});
    assert(ld16(cmd)==92 && ld16(cmd+2)==255);
    tp.r[3]=0; tp.r[8]=3300;
    imp_vpad_VPADWriteTPCalibrationValueToEEPROM(&tp);
    assert(!tp.r[3] && touch_memory.panel[6]==854 && touch_memory.panel[7]==480);
    tp.r[1]=0xfffffffcu;
    imp_vpad_VPADWriteTPCalibrationValueToEEPROM(&tp);
    assert(tp.r[3]==UINT32_MAX);
    call(imp_vpad_VPADShutdown);
    call(imp_vpad_VPADInit);
    call(imp_vpad_VPADGetTPCalibrationParam,{0,cmd});
    assert(ld16(cmd)==100 && ld16(cmd+2)==96);
    assert(!call(imp_vpad_VPADResetTPToDefault));
    assert(!call(imp_vpad_VPADSetSensorBar,{0,1}) && gamepad[0].sensor_bar);
    assert(call(imp_vpad_VPADSetSensorBar,{1,0})==UINT32_MAX && gamepad[0].sensor_bar);
    call(imp_vpad_VPADShutdown);
    assert(!gamepad[0].sensor_bar && state.calibration.x==92);
    assert(!call(imp_vpad_VPADSetLcdMode,{0,1}));
    assert(call(imp_vpad_VPADSetLcdMode,{0,2})==UINT32_MAX);
    assert(!call(imp_vpad_VPADGetLcdMode,{0,cmd}) && ld32(cmd)==1);
    call(imp_vpad_VPADSetAccPlayMode,{0,1});
    assert(call(imp_vpad_VPADGetAccPlayMode)==1);
    call(imp_vpad_VPADStartAccCalibration,{0,1});
    state.pose.update(1,5000000,{},{0,0,-1.05f},gamepad[0]);
    state.pose.update(2,5000000,{},{0,0,-1.05f},gamepad[0]);
    assert(!gamepad[0].calibrate_acc && std::abs(state.pose.value.acc_magnitude-1.f)<.001f);
    assert(!call(imp_vpad_VPADResetAccToDefault) && !call(imp_vpad_VPADGetAccPlayMode));
    Cpu settings{};
    settings.f[1].ps0=90; settings.f[2].ps0=45; settings.f[3].ps0=.4;
    imp_vpad_VPADSetCrossStickEmulationParamsL(&settings);
    p={}; p.lx=1; sample(); read(1);
    assert(ld32(st)==0x08000000u); // right deflection in a +90 degree coordinate frame
    Repeat pulse;
    pulse.set(.25f,.125f);
    auto now=Repeat::Clock::now();
    assert(!pulse.flag(4,now) && !pulse.flag(4,now+std::chrono::milliseconds(249)));
    assert(pulse.flag(4,now+std::chrono::milliseconds(250))==0x80000000u);
    assert(!pulse.flag(4,now+std::chrono::milliseconds(251)));
    assert(!pulse.flag(0,now+std::chrono::seconds(1)));
}
