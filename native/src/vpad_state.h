// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "nexo_pad.h"
#include "motion/fusion.h"
#include <array>
#include <mutex>
#include <atomic>

// The host owns the sensor handle. This state operates only on samples, so
// switching a controller or returning from HOME never replays old sensor data.
namespace coffee_vpad {
using motion::Vec3;
using motion::VpadMotion;
constexpr float tau = 6.28318530718f;
constexpr unsigned capacity = 16;
struct Pair {
    float tolerance = 0.f;
    float sensitivity = 1.f;
};
struct Motion {
    Pair acceleration, correction{.03f, .4f};
    uint32_t drift = 1;
    float zero_radius = 0, direction_weight = 0;
    float gain[3] = {1, 1, 1};
    bool zero_play = false, direction = false, gravity = false;
};
struct Basis {
    Vec3 axis[3]{{1,0,0},{0,1,0},{0,0,1}};
    Vec3 apply(Vec3 v) const { return axis[0]*v.x + axis[1]*v.y + axis[2]*v.z; }
    bool normalize() {
        const float len = axis[0].length();
        if (!(len > .0001f && len < 1000.f)) return false;
        Vec3 x = axis[0]*(1/len);
        Vec3 y = axis[1] - x*x.dot(axis[1]);
        const float h = y.length();
        if (!(h > .0001f && h < 1000.f)) return false;
        y = y*(1/h);
        Vec3 z = x.cross(y);
        if (!(z.dot(axis[2]) > .0001f && axis[2].length() < 1000.f)) return false;
        axis[0]=x; axis[1]=y; axis[2]=z;
        return true;
    }
    void rotate(Vec3 radians) {
        const float amount = radians.length();
        if (!(amount > 0)) return;
        auto q = motion::Quat::axis_angle(radians,amount);
        for (auto& v : axis) v = q.rotate(v);
        normalize();
    }
};
struct Pose {
    motion::Fusion filter;
    Basis basis, reference;
    VpadMotion value;
    uint64_t last = 0;
    bool started = false;
    void detach() {
        filter = {};
        started = false;
        value.gyro = {};
        value.acc_variation = 0;
    }
    bool direction(Basis matrix, bool target) {
        if (!matrix.normalize()) return false;
        if (target) reference = matrix;
        else basis = matrix;
        return true;
    }
    void set_angle(Vec3 a) {
        if (std::isfinite(a.length())) value.angle = a;
    }
    VpadMotion read() const {
        auto result = value;
        for (unsigned i=0;i<3;i++) result.dir[i]=basis.axis[i];
        return result;
    }
    // Same HOS-to-controller axes as the reference port. Keep all three
    // body axes, rather than applying a game's two-axis aiming response.
    bool update(uint64_t seq, uint64_t ns, Vec3 rate, Vec3 acc, const Motion& cfg) {
        if (started && seq <= last) return false;
        if (!(rate.length() < 100 && acc.length() < 100)) return false;
        const float dt = !started || !ns || ns > 50000000 ? 0.f : float(ns)*1.e-9f;
        last=seq; started=true;
        const Vec3 w = Vec3{rate.x,-rate.z,rate.y}*tau;
        const Vec3 g{acc.x,-acc.z,acc.y};
        filter.update(dt,w,g,motion::kYawAxis);
        filter.take();
        const Vec3 corrected = cfg.drift==3 ? w : w-filter.bias();
        Vec3 v = corrected*(1/tau);
        if (v.length() < std::max(motion::Fusion::kNoise/tau,cfg.zero_play ? cfg.zero_radius:0.f)) v={};
        const auto gain = [&](int i){return std::clamp(cfg.gain[i],-100.f,100.f);};
        value.gyro = dt ? Vec3{-v.x*gain(0),-v.y*gain(1),v.z*gain(2)} : Vec3{};
        value.angle = value.angle + value.gyro*dt;
        basis.rotate(value.gyro*(dt*tau));
        const Vec3 force{-g.x,-g.y,g.z};
        value.acc_variation = dt ? (value.acc-force).length() : 0.f;
        value.acc = force;
        value.acc_magnitude = force.length();
        if (value.acc_magnitude>.001f) {
            value.acc_xy[0] = std::hypot(force.x,force.y)/value.acc_magnitude;
            value.acc_xy[1] = force.z/value.acc_magnitude;
        }
        if (dt && cfg.gravity && std::abs(value.acc_magnitude-1.f)<=cfg.correction.sensitivity) {
            const Vec3 down = basis.apply(force*(-1.f/value.acc_magnitude));
            basis.rotate(down.cross({0,1,0}) * std::clamp(cfg.correction.tolerance*dt*60.f,0.f,1.f));
        }
        if (dt && cfg.direction && cfg.direction_weight>0.f) {
            const float k = 1.f-std::pow(1.f-cfg.direction_weight,60.f*dt);
            Basis adjusted = basis;
            for (unsigned i=0;i<3;i++)
                adjusted.axis[i] = basis.axis[i]*(1-k)+reference.axis[i]*k;
            if (adjusted.normalize()) basis=adjusted;
        }
        return true;
    }
};
struct Sample {
    input::PadState pad;
    uint32_t hold=0, down=0, up=0;
    VpadMotion motion;
    uint16_t tx=92, ty=3841;
};
struct State {
    Pose pose;
    input::PadState origin, latest;
    std::array<Sample,capacity> ring{};
    uint32_t last=0, edge=0, mode=0;
    unsigned next=0, available=0;
    uint16_t tx=92,ty=3841;
    void flush() {
        available=next=0;
        edge=last;
    }
    void reset_input() {
        flush();
        pose.detach();
        latest=origin={};
        last=edge=0;
    }
    void calibrate() {
        // Never learn a stick held over as the new centre.
        auto offset=[](float x){ return std::abs(x)<.2f ? x:0.f; };
        origin.lx=offset(latest.lx); origin.ly=offset(latest.ly);
        origin.rx=offset(latest.rx); origin.ry=offset(latest.ry);
        flush();
    }
    Sample capture(input::PadState p,uint32_t previous) {
        auto center=[](float a,float b){ return std::clamp((a-b)/(1.f-(a>b ? b:-b)),-1.f,1.f); };
        p.lx=center(p.lx,origin.lx); p.ly=center(p.ly,origin.ly);
        p.rx=center(p.rx,origin.rx); p.ry=center(p.ry,origin.ry);
        uint32_t hold=nexo_pad::directions(p,previous);
        if (p.touch) {
            tx=uint16_t(std::lround(std::clamp(p.tx,0.f,1.f)*3883.f+92.f));
            ty=uint16_t(std::lround(3841.f-std::clamp(p.ty,0.f,1.f)*3694.f));
        }
        return {p,hold,hold & ~previous,previous & ~hold,pose.read(),tx,ty};
    }
    void push(const input::PadState& p) {
        latest=p;
        ring[next]=capture(p,edge);
        edge=ring[next].hold;
        next=(next+1)%capacity;
        available=std::min(capacity,available+1);
    }
    unsigned read(Sample* dest,unsigned count,const input::PadState& latched) {
        if (!count) return 0;
        const unsigned n=std::min(count,std::max(1u,available));
        const auto current = capture(latched,last);
        for (unsigned i=0;i<n;++i) {
            auto& out=dest[i];
            out=available ? ring[(next+capacity-i-1)%capacity] : current;
            if (!mode || !available) {
                if (!i) out=current;
                out.pad.buttons=current.pad.buttons;
                out.hold=current.hold; out.down=current.down; out.up=current.up;
            }
        }
        last=dest[0].hold;
        flush();
        return n;
    }
};
inline std::mutex mutex;
inline State state;
inline Motion gamepad[2];
inline std::atomic<bool> requested{false};
unsigned consume(Sample* dest,unsigned count);
} // namespace coffee_vpad
