// Profile-specific wrappers adapted from nsmbu-recomp d35573d, runtime/src/hooks
#include "runtime.h"

#include <atomic>
#include <chrono>
#include <thread>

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

extern "C" void f_029EB5C8(Cpu*) { LOG("[coffeeport] visor de avisos del sistema no disponible"); }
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
