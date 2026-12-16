#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include <cassert>
#include <cstring>

namespace {
using namespace Latte;
struct Surface {
    struct { bool stencil = false; } fmt;
    bool gpuWritten = false, writebackPending = false;
    uint64_t writeSeq = 0, *addrWrites = nullptr, drawFrame = 0, frameDraws = 0;
};
struct { uint64_t frame = 1, surfaceEpoch = 0, textureEpoch = 1; } R;
uint64_t next_write_seq() { static uint64_t seq = 0; return ++seq; }
bool cpu_read_surface(const Surface*) { return false; }
void queue_guest_writeback(Surface*) { assert(false); }
#ifndef LATTE_NUM_MAX_TEX_UNITS
#define LATTE_NUM_MAX_TEX_UNITS 18
#endif
#include "write.inc"

void draw(Surface* color, Surface* depth, uint32_t state) {
    static uint32_t r[0x10000]{};
    r[REGADDR::DB_DEPTH_CONTROL] = state;
    Surface* colors[8]{color};
    bool g_drawDepthWrites = false, g_drawSamplesBoundDepth = false;
#include "draw.inc"
}
}

int main() {
    uint64_t writes = 0;
    Surface depth, alias, color;
    depth.addrWrites = alias.addrWrites = &writes;
    draw(&color, &depth, 0x700732);  // LEQUAL, no depth write
    assert(!depth.gpuWritten && !depth.writeSeq && !writes);
    assert(color.gpuWritten && depth.frameDraws == 1 && R.surfaceEpoch == 1);
    draw(nullptr, &depth, 0x700736);  // prepass
    assert(depth.gpuWritten && writes == 1);
    const auto prepass = depth.writeSeq;
    draw(&alias, nullptr, 0);
    assert(alias.writeSeq > prepass && writes == 2);
    auto& unit = textureCache[1][0];
    unit.epoch = R.surfaceEpoch;
    unit.textureEpoch = R.textureEpoch;
    unit.shared = &writes;
    unit.sharedSeen = writes;
    unit.s = &alias;
    const uint32_t words[7]{}, sampler[3]{};
    auto& table = texture_table_entry(words, sampler, false);
    table = unit;
    const auto hit = [&](const TextureCacheEntry& entry) {
        return texture_entry_hit(entry, words, sampler, false);
    };
    draw(&color, &depth, 0x700732);
    assert(depth.writeSeq == prepass && writes == 2 && depth.frameDraws == 3);
    assert(alias.writeSeq > depth.writeSeq);
    assert(hit(unit) && hit(table));
    draw(&color, &depth, 0x700734);  // write bit set but depth test off
    assert(writes == 2);
    draw(&color, &depth, 0x0c70c7b3);  // stencil increment, no stencil plane
    assert(writes == 2);
    depth.fmt.stencil = true;
    draw(&color, &depth, 0x0c70c7b3);
    assert(writes == 3 && depth.writeSeq > alias.writeSeq);
    assert(unit.epoch == R.surfaceEpoch && table.textureEpoch == R.textureEpoch);
    assert(!hit(unit) && !hit(table));
    unit.sharedSeen = table.sharedSeen = writes;
    unit.s = table.s = &depth;
    draw(&alias, nullptr, 0);
    assert(writes == 4 && alias.writeSeq > depth.writeSeq);
    assert(!hit(unit) && !hit(table));
}
