// Read the subset of Gfx2 7.1 that carries a VS, PS and tagged attributes.
// GSH metadata is big-endian. The contained Latte program bytes are opaque.
#pragma once

#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "gx2/fetch_attributes.h"

namespace vertex {
using Bytes = std::span<const uint8_t>;

uint32_t be32(Bytes data, size_t offset) {
    if (offset > data.size() || data.size() - offset < 4)
        throw std::invalid_argument("Incomplete GSH word");
    uint32_t value;
    std::memcpy(&value, data.data() + offset, 4);
    return __builtin_bswap32(value);
}

struct Attribute {
    std::string_view name;
    uint32_t components = 0;
    bool active = false;
};

struct State {
    std::array<uint32_t, 52> words{};
    std::array<Attribute, 32> attributes{};
    Bytes vertex, pixel;

    void bind(uint32_t* regs) const {
        regs[mmSQ_PGM_START_VS + 1] = uint32_t(vertex.size() / 8);
        regs[mmSQ_PGM_RESOURCES_VS] = words[0];
        regs[mmVGT_PRIMITIVEID_EN] = words[1];
        regs[mmSPI_VS_OUT_CONFIG] = words[2];
        regs[mmPA_CL_VS_OUT_CNTL] = words[14];
        std::copy_n(words.begin() + 4, words[3], regs + mmSPI_VS_OUT_ID_0);
        regs[mmSQ_VTX_SEMANTIC_CLEAR] = words[16] < 32 ? 0xFFFFFFFFu << words[16] : 0;
        std::copy_n(words.begin() + 17, words[16], regs + mmSQ_VTX_SEMANTIC_0);
    }
};

// The final relocation header delimits the structure, strings and fixups.
// We inspect tagged offsets only. Nothing here is relocated in host memory.
bool string_bounds(Bytes block, uint32_t minimum, uint32_t& begin, uint32_t& end) {
    if (block.size() < minimum + 40 || block.size() > 0x100000) return false;
    const auto tail = block.last(40);
    end = be32(tail, 12);
    const auto string_table = be32(tail, 24);
    begin = string_table & 0xFFFFF;
    return be32(tail, 0) == 0x7d424c4b && be32(tail, 4) == 40 &&
           be32(tail, 16) == 0xd0600000 && (string_table >> 20) == 0xd06 &&
           minimum <= begin && begin <= end && end <= block.size() - 40 &&
           be32(tail, 20) == end - begin && be32(tail, 36) == (0xd0600000 | end) &&
           be32(tail, 32) <= (block.size() - 40 - end) / 4;
}

bool parse(Bytes blob, State& state, std::array<uint32_t, 43>& ps) {
    if (blob.size() < 32 || be32(blob, 0) != 0x47667832 || be32(blob, 4) != 32 ||
        be32(blob, 8) != 7 || be32(blob, 12) != 1 || be32(blob, 16) != 2)
        return false;
    blob = blob.subspan(32);
    constexpr uint32_t order[] = {3, 5, 6, 7, 1};
    std::array<Bytes, 5> blocks;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (blob.size() < 32 || be32(blob, 0) != 0x424c4b7b || be32(blob, 4) != 32 ||
            be32(blob, 8) != 1 || be32(blob, 12) != 0 || be32(blob, 16) != order[i])
            return false;
        const auto length = be32(blob, 20);
        blob = blob.subspan(32);
        if (length > blob.size()) return false;
        blocks[i] = blob.first(length);
        blob = blob.subspan(length);
    }
    if (!blob.empty() || !blocks[4].empty()) return false;
    const auto vs = blocks[0], pixel = blocks[2];
    state.vertex = blocks[1];
    state.pixel = blocks[3];
    for (auto code : {state.vertex, state.pixel}) {
        if (code.empty() || code.size() > 0x40000 || code.size() % 8) return false;
    }
    uint32_t strings, end;
    if (!string_bounds(pixel, 0xe8, strings, end) || !string_bounds(vs, 0x134, strings, end) ||
        be32(vs, 0xd0) != state.vertex.size() || be32(pixel, 0xa4) != state.pixel.size() ||
        be32(vs, 0xd8) != 0 || be32(pixel, 0xac) != 0)
        return false;

    ps[0] = uint32_t(state.pixel.size());
    ps[1] = 0;
    for (uint32_t i = 0; i < 41; ++i) ps[i + 2] = be32(pixel, i * 4);
    for (uint32_t i = 0; i < 52; ++i) state.words[i] = be32(vs, i * 4);
    const auto& w = state.words;
    if (w[3] > 10 || !w[16] || w[16] > 32 || ps[6] > 32 || (ps[4] & 63) > 32)
        return false;
    const auto count = be32(vs, 0x104), table = be32(vs, 0x108);
    const auto offset = table & 0xfffff;
    if (!count || count > 32 || (table >> 20) != 0xd06 || offset % 4 ||
        offset < 0x134 || offset > strings || count > (strings - offset) / 16)
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto record = vs.subspan(offset + 16 * i, 16);
        const auto ref = be32(record, 0), type = be32(record, 4), loc = be32(record, 12);
        const auto pos = ref & 0xfffff;
        if ((ref >> 20) != 0xca7 || pos < strings || pos >= end || type < 9 || type > 11 ||
            be32(record, 8) || loc >= 32 || state.attributes[loc].components)
            return false;
        const auto* name = reinterpret_cast<const char*>(vs.data() + pos);
        const auto* nul = static_cast<const char*>(std::memchr(name, 0, std::min(end - pos, 256u)));
        if (!nul || name == nul || !std::all_of(name, nul, [](uint8_t c) { return c >= 32 && c < 127; }))
            return false;
        state.attributes[loc] = {std::string_view(name, size_t(nul - name)), type - 7, false};
    }
    for (uint32_t i = 0; i < w[16]; ++i) {
        const auto loc = w[17 + i];
        if (loc >= 32 || !state.attributes[loc].components || state.attributes[loc].active)
            return false;
        state.attributes[loc].active = true;
    }
    return true;
}

// The compact builder allocates one contiguous array for the whole fetch.
// These layouts use one interleaved buffer with at least one active semantic.
struct FreeFetch {
    void operator()(LatteFetchShader* fetch) const {
        if (!fetch->bufferGroups.empty()) delete[] fetch->bufferGroups.front().attrib;
        delete fetch;
    }
};
using Fetch = std::unique_ptr<LatteFetchShader, FreeFetch>;

Fetch layout(const State& state, bool packed) {
    std::array<uint32_t, 4 + 4 * 32> data{};
    size_t index = 0;
    auto put = [&](uint32_t word) { data[index++] = __builtin_bswap32(word); };
    put(0x57574653); // WWFS
    put(state.words[16]);
    put(0);
    put(0);
    uint32_t offset = 0;
    for (uint32_t loc = 0; loc < state.attributes.size(); ++loc) {
        const auto& attr = state.attributes[loc];
        if (!attr.active) continue;
        const auto dim = attr.components;
        uint32_t format = dim == 2 ? 0x80D : dim == 3 ? 0x811 : 0x813;
        uint32_t width = dim * 4;
        if (packed) {
            if (attr.name == "a_COLOR") {
                format = 0x00A; // RGBA8 UNORM
                width = 4;
            } else if (attr.name.starts_with("a_NORMAL") || attr.name.starts_with("a_TANGENT")) {
                format = 0x20A; // RGBA8 SNORM
                width = 4;
            } else if (attr.name.starts_with("a_TEXCOORD") && dim == 2) {
                format = 0x808; // half2
                width = 4;
            }
        }
        put((3u << 24) | loc);
        put(offset);
        put(format);
        put(dim == 2 ? 0x00010405 : dim == 3 ? 0x00010205 : 0x00010203);
        offset += width;
    }
    return Fetch(gx2::build_fetch_shader_bytes(
        Bytes(reinterpret_cast<const uint8_t*>(data.data()), index * 4), 0));
}
} // namespace vertex
