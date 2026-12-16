// Test guest alias selection without allocating images on the host.
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace {
constexpr int DkImageType_3D = 3;
struct SurfaceImage { int type = 2; };
struct FormatInfo {};
struct GuestLayout;
struct Surface;
Surface* found(Surface* s) { return s; }
uint64_t next_write_seq() { static uint64_t seq = 0; return ++seq; }
int selectionsLogged = 0;
void LOG(std::string_view message) {
    if (message == "[scene] depth alias selected") ++selectionsLogged;
}
#include "texture_lookup.inc"

constexpr uint32_t float32 = 0x80e; // R32_FLOAT and D32_FLOAT share a GX2 storage format
Surface* add(const SurfaceDesc& d, bool depth) {
    auto* s = S.byAddr.emplace(d.addr, std::make_unique<Surface>())->second.get();
    s->addr = d.addr;
    s->width = d.width;
    s->height = d.height;
    s->pitch = d.pitch;
    s->slices = d.slices;
    s->dim = d.dim;
    s->tileMode = d.tileMode;
    s->swizzle = d.swizzle;
    s->mips = d.mips;
    s->mipAddr = d.mipAddr;
    s->isDepth = depth;
    s->gpuWritten = true;
    s->format = d.format;
    s->addrWrites = &S.addrWrites[s->addr];
    return s;
}
}

int main() {
    // A chain and an unrelated render target can have the same cache key.
    // Attaching the high-resolution base must invalidate the partial match.
    SurfaceDesc full;
    full.width = full.height = full.pitch = 128;
    full.format = 0x31;
    full.addr = full.mipAddr = 0x10700000;
    full.mips = 8;
    Surface* partial = add(full, false);
    partial->addr = 0;
    partial->gpuWritten = false;
    SurfaceDesc streamed = full;
    streamed.addr = 0;
    if (find_or_create_surface(streamed, false) != partial) return 13;
    if (find_or_create_surface(streamed, true) || find_or_create_surface(full, true)) return 14;
    Surface* target = add(full, false);
    if (find_or_create_surface(full, true) != target || find_or_create_surface(streamed, false) != partial) return 15;
    streamed.addr = 0x20000000;
    if (find_or_create_surface(streamed, false)) return 16;
    for (bool reverse : {false, true}) {
        S = {};
        SurfaceDesc d;
        d.addr = 0x10000000;
        d.width = d.height = d.pitch = 1024;
        d.format = float32;
        Surface* first = add(d, reverse);
        Surface* second = add(d, !reverse);
        Surface* color = reverse ? second : first;
        Surface* depth = reverse ? first : second;
        SurfaceDesc z = d;
        z.isDepth = true;
        for (int pass = 0; pass < 8; ++pass) {
            auto* writer = pass % 2 ? depth : color;
            note_write(writer);
            if (find_or_create_surface(d, false) != writer) return 1;
            if (find_or_create_surface(d, true) != color) return 2;
            if (find_or_create_surface(z, true) != depth) return 3;
            if (selectionsLogged != ((reverse || pass > 0) ? 1 : 0)) return 10;
        }
        // A differently shaped or differently encoded depth buffer at the
        // same address must not override a valid color image.
        depth->width /= 2;
        if (find_or_create_surface(d, false) != color) return 4;
        depth->width = d.width;
        depth->slices = 2;
        if (find_or_create_surface(d, false) != color) return 5;
        depth->slices = 1;
        depth->mips = 2;
        if (find_or_create_surface(d, false) != color) return 12;
        depth->mips = 1;
        depth->format = 0x11;
        if (find_or_create_surface(d, false) != color) return 6;
        depth->format = d.format;
        depth->gpuWritten = false;
        if (find_or_create_surface(d, false) != color) return 7;
        depth->gpuWritten = true;
        color->gpuWritten = false;
        if (find_or_create_surface(d, false) != depth) return 8;
        note_write(color); // fresh CPU upload
        if (find_or_create_surface(d, false) != color) return 9;
        if (selectionsLogged != 1) return 11;
    }
}
