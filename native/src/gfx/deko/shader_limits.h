#pragma once

#include <cstddef>
#include <cstdint>

namespace gfxdk::shader_limits {

// UAM2 expresses scratch per warp of 32 threads. One dynamically indexed
// bank of 128 vec4 registers needs 2 KiB per thread. On a 12-SM T239 this
// reserves 36 MiB for the queue (48 warps per SM), shared by all programs.
constexpr uint32_t kQueueScratchBytes = 64u << 10;

struct Inspection {
    const char* error = nullptr;
    uint32_t scratch = 0;
    bool vertex = false;
};

// Check the single-program graphics modules emitted by uam2_build_dksh.
// The release driver trusts the offsets in the file and dkShaderIsValid
// only checks the magic it wrote itself. Inspect the original bytes before
// copying them into GPU memory, including those read from old cache files.
inline Inspection inspect(const void* data, std::size_t size, bool geometry = false) {
    constexpr uint32_t control = 256, program = 24;
    if (!data || size < control + 256 || size % 256) return {"bad module length"};
    const auto* bytes = static_cast<const uint8_t*>(data);
    const auto word = [bytes](uint32_t off) {
        return uint32_t(bytes[off]) | (uint32_t(bytes[off + 1]) << 8) |
               (uint32_t(bytes[off + 2]) << 16) | (uint32_t(bytes[off + 3]) << 24);
    };
    if (word(0) != 0x48534b44u || word(4) != program || word(8) != control ||
        word(12) != size - control || word(16) != program || word(20) != 1)
        return {"bad UAM2 module header"};
    const uint32_t type = word(program);
    if ((geometry ? type != 2 : type > 1) || word(program + 4) != 0) return {"unsupported program or entry point"};
    if (word(program + 8) < 4 || word(program + 8) > 255) return {"bad register count"};
    const uint32_t offset = word(program + 12), length = word(program + 16);
    if (length ? (offset < 256 || offset % 256 || offset > word(12) ||
                  length > word(12) - offset || length > 65536) : offset != 0)
        return {"bad constant buffer range"};
    const bool vertex = type == 0;
    if (vertex && (word(program + 24) || word(program + 28))) return {"unsupported secondary entry point"};
    if (geometry && (word(program + 24) || word(program + 28))) return {"unsupported geometry options"};
    if (!vertex && !geometry && (word(program + 24) & 0xfefefeffu)) return {"bad fragment flags"};

    // The hardware reads the shader program header (SPHv4) at the start
    // of the code. Match its stage and per-thread local memory to the DKSH
    // metadata. A stale smaller scratch field must not bypass the limit.
    const uint32_t sph = word(control);
    if ((sph & 0x3fffu) != (geometry ? 0x1081u : vertex ? 0x0481u : 0x1482u)) return {"shader stage or SPH version mismatch"};
    const uint32_t local = word(control + 4) & 0xffffffu;
    const uint32_t scratch = word(program + 20);
    if ((local & 15u) || ((word(control + 8) | word(control + 12)) & 0xffffffu) || local * 32 != scratch)
        return {"inconsistent shader local memory", scratch, vertex};
    if (scratch > kQueueScratchBytes) return {"queue scratch limit exceeded", scratch, vertex};
    return {nullptr, scratch, vertex};
}

}  // namespace gfxdk::shader_limits
