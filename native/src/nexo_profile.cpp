// Profile-specific wrappers adapted from nsmbu-recomp d35573d, runtime/src/hooks
#include "runtime.h"

#include <atomic>
#include <chrono>
#include <thread>
#include "guest_addr.h"
#include "nexo_pad.h"
#include "hle/coreinit_generic_range.inc"
#include "hle/save_root.h"
#include <cstring>

namespace {
std::atomic<int16_t> platform_angle{0};
void set_platform_tilt(float stick) {
    const auto angle = std::lround(std::clamp(stick,-1.f,1.f) * 16384.f);
    platform_angle.store(int16_t(angle), std::memory_order_relaxed);
}
// NSMBU-Recomp d35573d (MPL-2.0), hle/pad_players.h and
// recomp/builds/nsmbu_nslu_eu.json. The current translation uses the actual
// European RPX offsets, so the USA MainGame pointer maps to this build once.
static void apply_owner(bool gamepad) {
    const uint32_t main = ld32(0x101F59C4u);
    if ((main & 3u) || main < mem::kMem2Start || main >= mem::kMem2End - 0x14u) return;
    // Doors and world-map transitions may drop the host GamePad ownership bit.
    const auto flag = ld8(main + 0x14);
    if (flag <= 1 && flag != unsigned(gamepad)) st8(main + 0x14, uint8_t(gamepad));
}
static void apply_motion(uint32_t st,float x,float y) {
    set_platform_tilt(x);
    const nexo_pad::Tilt m(x,y);
    stf32(st + 0x1C, m.ax);
    stf32(st + 0x20, m.ay);
    stf32(st + 0x24, m.az);
    stf32(st + 0x28, 1.0f);
    const float xy = std::hypot(m.ax, m.ay);
    if (xy > .1f) { stf32(st + 0x30, m.ax / xy); stf32(st + 0x34, m.ay / xy); }
    stf32(st + 0x44, m.pitch);
    stf32(st + 0x48, m.roll);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) stf32(st + 0x6C + i * 12 + j * 4, m.basis[i][j]);
}
struct InstallProfile {
    InstallProfile() {
        if (std::strcmp(g_guest_build_rpx_sha256,
            "1faa7ce3e07de9376a0495f95f32331c910282397e3eb7551bf714a6aba2a285")) return;
        hle_fs::bundled_aoc = "/content/RDashRes";
        hle_fs::separate_persistent_id = true;
        nexo_pad::ownership = apply_owner;
        nexo_pad::sample_motion = apply_motion;
    }
} install_profile;
}
// 0250ECAC in the reference maps to 0250EF20 in this EU combo RPX. The first
// load at 0250EF24 consumes the signed platform angle at offset 0x130.
extern "C" void f_0250EF20_orig(Cpu* c);
extern "C" void f_0250EF20(Cpu* c) {
    static const bool combo = !std::strcmp(g_guest_build_rpx_sha256,
        "1faa7ce3e07de9376a0495f95f32331c910282397e3eb7551bf714a6aba2a285");
    if (combo && cafe_sync::mapped(c->r[3],0x132) && !input::pro_controller())
        st16(c->r[3] + 0x130, uint16_t(platform_angle.load(std::memory_order_relaxed)));
    f_0250EF20_orig(c);
}

extern "C" void f_02B3BE30_orig(Cpu* c);

static thread_local int g_depth;

struct Depth {
    explicit Depth(int& d) : d(d) { ++d; }
    ~Depth() { --d; }
    int& d;
};

extern "C" void f_02B3BE30(Cpu* c) {
    if (g_depth > 0) {
        uint32_t ring = c->r[3] + 0x4A8u;
        if (ld32(ring) == 0) {
            static std::atomic<int> logged{0};
            if (logged.exchange(1) == 0)
                LOG("[heap] frame allocator waits for its buffer");
            BlockingScope block;
            while (ld32(ring) == 0) {
                
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }
    Depth depth(g_depth);
    f_02B3BE30_orig(c);
}
#include "runtime.h"

#include <atomic>

extern "C" void f_024D76FC_orig(Cpu* c);
extern "C" void f_02A11C24(Cpu* c);

static void drop_null_models(Cpu* c, uint32_t list) {
    for (;;) {
        const uint32_t count = ld32(list);
        if (count == 0)
            return;
        const uint32_t arr = ld32(list + 8);
        if (arr == 0)
            return;
        bool removed = false;
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t node = ld32(arr + i * 4);
            if (node == 0 || ld32(node + 0x28) != 0)
                continue;
            static std::atomic<int> logged{0};
            if (logged.exchange(1) == 0)
                LOG("[gfx] drop draw item with null model");
            const uint32_t free_head = ld32(list + 0xC);
            st32(node, free_head);
            st32(list + 0xC, node);
            const uint32_t save3 = c->r[3], save4 = c->r[4], save5 = c->r[5], save_lr = c->lr;
            c->r[3] = list;
            c->r[4] = i;
            c->r[5] = 1;
            f_02A11C24(c);
            c->r[3] = save3;
            c->r[4] = save4;
            c->r[5] = save5;
            c->lr = save_lr;
            removed = true;
            break;
        }
        if (!removed)
            return;
    }
}

extern "C" void f_024D76FC(Cpu* c) {
    const uint32_t self = c->r[3];
    drop_null_models(c, self + 0x268u);
    drop_null_models(c, self + 0xE7Cu);
    drop_null_models(c, self + 0x1A90u);
    drop_null_models(c, self + 0x26A4u);
    f_024D76FC_orig(c);
}

extern "C" void f_029EB5C8(Cpu*) { LOG("[coffeeport] system notices unavailable"); }
extern "C" void f_024E27C4_orig(Cpu*);
extern "C" void f_024E27C4(Cpu* c){
    for(int r=4;r<=10;r++) if(c->r[r]<0x10000) c->r[r]=0;
    f_024E27C4_orig(c);
}
extern "C" void f_024E2B88_orig(Cpu*);
extern "C" void f_024E2B88(Cpu* c){if(c->r[3]>=0x10000)f_024E2B88_orig(c);}
static bool mii_ready(){
    const uint32_t p=ld32(0x101E0144);
    return p>=mem::kMem2Start && p<mem::kMem2End-0x400 && ld32(p+0x3D0);
}
extern "C" void f_024F0028_orig(Cpu*);
extern "C" void f_024F026C_orig(Cpu*);
extern "C" void f_024F0028(Cpu*c){if(mii_ready())f_024F0028_orig(c);}
extern "C" void f_024F026C(Cpu*c){if(mii_ready())f_024F026C_orig(c);}
extern "C" void f_025CF2B0_orig(Cpu*);
extern "C" void f_0252FB74_orig(Cpu*);
extern "C" void f_0252DC34_orig(Cpu*);
extern "C" void f_025CF2B0(Cpu*c){if(ld32(0x101dea18))f_025CF2B0_orig(c);else ret(c,0);}
extern "C" void f_0252FB74(Cpu*c){if(ld32(0x101dea18))f_0252FB74_orig(c);}
extern "C" void f_0252DC34(Cpu*c){if(ld32(0x101dea18))f_0252DC34_orig(c);}
