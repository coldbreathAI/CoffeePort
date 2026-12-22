// SPDX-License-Identifier: MPL-2.0
// Software RGBX double buffers. ABI: devkitPro/wut coreinit/screen.h.
// The DRC has 854 visible columns in a 896-pixel linear-aligned stride.
#include "../gx2/gx2_cmd.h"
extern "C" {
void imp_gx2_GX2Init(Cpu*);
void imp_gx2_GX2SetTVBuffer(Cpu*);
void imp_gx2_GX2SetDRCBuffer(Cpu*);
void imp_gx2_GX2CopyColorBufferToScanBuffer(Cpu*);
void imp_gx2_GX2SwapScanBuffers(Cpu*);
void imp_gx2_GX2WaitForFlip(Cpu*);
}

namespace cafe_screen {
struct Display {
    uint32_t width,height,pitch;
    uint32_t base=0,work=0;
    bool enabled=false,visible=false;
    uint32_t size() const { return pitch*height*4; }
    uint32_t address() const { return base+work*size(); }
};
static std::mutex lock;
static Display screens[2]={{1280,720,1280},{854,480,896}};
static bool active;
static uint32_t storage[2]{};
static std::atomic<uint32_t> snapshot[2]{};
static std::atomic_flag sending[2]{};

// Called by the render thread. A normal GX2 render target never opts into
// CPU uploads by merely having the same pitch or resolution.
bool scan_source(uint32_t target,uint32_t address) {
    return (target==1 || target==4) && address && snapshot[target==4].load()==address;
}
static bool valid(uint32_t addr,uint32_t bytes) {
    if (addr&255) return false;
    const auto end=uint64_t(addr)+bytes;
    return (addr>=mem::kMem2Start && end<=mem::kMem2End) ||
           (addr>=mem::kMem1 && end<=mem::kMem1+mem::kMem1Size) ||
           (addr>=mem::kFgBucket && end<=mem::kFgBucket+mem::kFgBucketSize);
}
static Display* ready(uint32_t id) {
    return active && id<2 && screens[id].base ? &screens[id] : nullptr;
}
// Original fixed-width 5x7 ASCII strokes in a 16x24 cell. Row masks from top
// to bottom, bit 4 on the left. Edge samples blend into the existing pixels.
static constexpr uint8_t rows[][7]={
    {},{4,4,4,4,4,0,4},{10,10,10},{10,31,10,10,31,10},{4,15,20,14,5,30,4},
    {25,25,2,4,8,19,19},{12,18,20,8,21,18,13},{4,4,4},{2,4,8,8,8,4,2},{8,4,2,2,2,4,8},
    {0,4,21,14,21,4},{0,4,4,31,4,4},{0,0,0,0,0,4,8},{0,0,0,31},{0,0,0,0,0,0,4},{1,1,2,4,8,16,16},
    {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2},{31,16,16,30,1,1,30},{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14},{14,17,17,15,1,1,14},{0,4,0,0,0,4},{0,4,0,0,0,4,8},{2,4,8,16,8,4,2},
    {0,0,31,0,31},{8,4,2,1,2,4,8},{14,17,1,2,4,0,4},{14,17,23,21,23,16,15},
    {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{15,16,16,16,16,16,15},{30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{15,16,16,23,17,17,15},{17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14},{7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},{30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},{14,8,8,8,8,8,14},{16,16,8,4,2,1,1},{14,2,2,2,2,2,14},
    {4,10,17},{0,0,0,0,0,0,31},{8,4},{0,0,14,1,15,17,15},{16,16,30,17,17,17,30},{0,0,15,16,16,16,15},
    {1,1,15,17,17,17,15},{0,0,14,17,31,16,14},{6,9,8,30,8,8,8},{0,0,15,17,15,1,14},
    {16,16,30,17,17,17,17},{4,0,12,4,4,4,14},{2,0,6,2,2,18,12},{16,16,18,20,24,20,18},{12,4,4,4,4,4,14},
    {0,0,26,21,21,17,17},{0,0,30,17,17,17,17},{0,0,14,17,17,17,14},{0,0,30,17,30,16,16},
    {0,0,15,17,15,1,1},{0,0,22,25,16,16,16},{0,0,15,16,14,1,30},{8,8,30,8,8,9,6},
    {0,0,17,17,17,17,15},{0,0,17,17,17,10,4},{0,0,17,17,21,21,10},{0,0,17,10,4,10,17},
    {0,0,17,17,15,1,14},{0,0,31,2,4,8,31},{3,4,4,8,4,4,3},{4,4,4,4,4,4,4},{24,4,4,2,4,4,24},{0,0,9,22}
};
static_assert(sizeof rows==95*7);
static void text(Display& d,uint32_t col,uint32_t row,uint32_t str) {
    if (col>=d.width/16 || row>=d.height/24) return;
    uint32_t x=col*16,y=row*24;
    for (unsigned i=0;i<4096 && y<d.height && cafe_sync::mapped(str+i,1);++i) {
        const auto ch=ld8(str+i);
        if (!ch) break;
        if (ch=='\n') { y+=24; x=col*16; continue; }
        if (ch>=32 && ch<=126 && x<d.width) {
            for (unsigned v=0;v<21;v++) for (unsigned u=0;u<15 && x+u<d.width;u++) {
                if (!(rows[ch-32][v/3]&(16>>(u/3)))) continue;
                auto p=mem::ptr(d.address()+4*((y+1+v)*d.pitch+x+u));
                if (u%3!=1 && v%3!=1)
                    for (int j=0;j<3;j++) p[j]=uint8_t((p[j]+765)/4);
                else p[0]=p[1]=p[2]=255;
                p[3]=255;
            }
        }
        if (ch!='\r') x+=16;
    }
}
// Keep private staging bytes until GX2 consumes the copy, even if a callback
// immediately recycles the caller's allocation. Never lock over a guest wait.
static void show(Cpu* c,uint32_t id,bool flip) {
    if (id>=2 || gx2::recording_display_list() || sending[id].test_and_set()) return;
    struct Release { unsigned id; ~Release(){ sending[id].clear(); } } release{id};
    Cpu gpu=*c;
    {
        std::lock_guard guard(lock);
        auto* d=ready(id);
        if (!d) return;
        if (flip) { d->work^=1; d->visible=true; }
        if (!d->visible || (flip && !d->enabled)) return;
        auto& image=storage[id];
        if (!image) image=mem::host_alloc(256+d->size(),256)+256;
        const uint32_t cb=image-256;
        auto* output=reinterpret_cast<uint32_t*>(mem::ptr(image));
        if (!d->enabled) std::fill_n(output,d->size()/4,0xff000000u);
        else {
            const auto* input=reinterpret_cast<const uint32_t*>(mem::ptr(d->base+(1-d->work)*d->size()));
            for (unsigned i=0;i<d->size()/4;i++) output[i]=input[i]|0xff000000u;
        }
        std::memset(mem::ptr(cb),0,0x9c);
        st32(cb,1); st32(cb+4,d->width); st32(cb+8,d->height);
        st32(cb+12,1); st32(cb+16,1); st32(cb+20,0x1a); // 2D UNORM RGBA8
        st32(cb+0x1c,2); st32(cb+0x20,d->size()); st32(cb+0x24,image);
        st32(cb+0x30,1); st32(cb+0x38,256); st32(cb+0x3c,d->pitch);
        st32(cb+0x7c,1);
        snapshot[id].store(image);
        gpu.r[3]=cb; gpu.r[4]=id ? 4 : 1;
    }
    imp_gx2_GX2CopyColorBufferToScanBuffer(&gpu);
    gx2::wait_for_buffer_users();
    imp_gx2_GX2SwapScanBuffers(&gpu);
    imp_gx2_GX2WaitForFlip(&gpu);
}
}
HLE(coreinit, OSScreenInit) {
    using namespace cafe_screen;
    {
        std::lock_guard guard(lock);
        if (active) return;
        active=true;
    }
    Cpu gpu=*c;
    gpu.r[3]=0;
    imp_gx2_GX2Init(&gpu);
    for (unsigned id=0;id<2;id++) {
        gpu.r[3]=0; gpu.r[4]=screens[id].size()*2; gpu.r[5]=id ? 1 : 3;
        gpu.r[6]=0x1a; gpu.r[7]=2;
        (id ? imp_gx2_GX2SetDRCBuffer : imp_gx2_GX2SetTVBuffer)(&gpu);
    }
}
HLE(coreinit, OSScreenShutdown) {
    std::lock_guard guard(cafe_screen::lock);
    cafe_screen::active=false;
    for (auto& image:cafe_screen::snapshot) image=0;
    for (auto& d:cafe_screen::screens) {
        d.base=d.work=0;
        d.enabled=d.visible=false;
    }
}
HLE(coreinit, OSScreenGetBufferSizeEx) {
    const auto id=arg(c,0);
    ret(c,id<2 ? cafe_screen::screens[id].size()*2 : 0);
}
HLE(coreinit, OSScreenSetBufferEx) {
    using namespace cafe_screen;
    const auto id=arg(c,0),base=arg(c,1);
    std::lock_guard guard(lock);
    if (!active || id>=2) return;
    auto& d=screens[id];
    snapshot[id]=0;
    d.base=valid(base,d.size()*2) ? base : 0;
    d.work=0;
    d.visible=false;
}
HLE(coreinit, OSScreenClearBufferEx) {
    std::lock_guard guard(cafe_screen::lock);
    if (auto* d=cafe_screen::ready(arg(c,0))) {
        const auto color=arg(c,1);
        auto* pixels=reinterpret_cast<uint32_t*>(mem::ptr(d->address()));
        std::fill_n(pixels,d->size()/4,__builtin_bswap32(color));
    }
}
HLE(coreinit, OSScreenPutPixelEx) {
    std::lock_guard guard(cafe_screen::lock);
    auto* d=cafe_screen::ready(arg(c,0));
    const auto x=arg(c,1),y=arg(c,2);
    if (d && x<d->width && y<d->height) st32(d->address()+4*(y*d->pitch+x),arg(c,3));
}
HLE(coreinit, OSScreenPutFontEx) {
    std::lock_guard guard(cafe_screen::lock);
    if (auto* d=cafe_screen::ready(arg(c,0))) cafe_screen::text(*d,arg(c,1),arg(c,2),arg(c,3));
}
HLE(coreinit, OSScreenEnableEx) {
    const auto id=arg(c,0);
    {
        std::lock_guard guard(cafe_screen::lock);
        if (!cafe_screen::active || id>=2) return;
        auto& d=cafe_screen::screens[id];
        if (d.enabled==bool(arg(c,1))) return;
        d.enabled=bool(arg(c,1));
    }
    cafe_screen::show(c,id,false);
}
HLE(coreinit, OSScreenFlipBuffersEx) { cafe_screen::show(c,arg(c,0),true); }
