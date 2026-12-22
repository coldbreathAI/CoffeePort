#pragma once

#include <cstdint>

namespace gfxdk {

// The translator and the draw cache both read the full VS/PS byte range.
constexpr bool valid_shader_program(uint32_t address, uint32_t size) {
    return address && size && size <= (1u << 20) && uint64_t(address) + size <= (1ull << 32);
}

}  // namespace gfxdk
