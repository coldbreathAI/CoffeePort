#pragma once

#include <deko3d.h>

namespace gfxdk {

inline void bind_vertex_run(DkCmdBuf cmd, uint32_t first, const DkBufExtents* buffers, uint32_t count) {
    // The pinned Switch 2 driver reserves 5*n command words but writes 6*n
    // (two headers and two 64-bit values per buffer). It refills when the
    // remaining space is <= 5*n. One slot per call therefore always has at
    // least six words, even at the end of one of memory.cpp's 64 KiB chunks.
    // Keep bind_runs' dirty mask and ordering. The GPU sees the same commands.
    for (uint32_t i = 0; i < count; ++i)
        dkCmdBufBindVtxBuffers(cmd, first + i, buffers + i, 1);
}

}  // namespace gfxdk
