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
    assert(!requested && !state.pose.value.angle.length());
}
