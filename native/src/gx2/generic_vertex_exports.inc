// SPDX-License-Identifier: MPL-2.0
// Software path for direct Latte vertex exports. See Cemu LatteInstructions.h,
// LatteDecompiler.cpp and LatteDecompilerEmitGLSL.cpp for instruction fields,
// semantic-to-GPR mapping and component selection. We evaluate a strict subset
// of vertex programs, never guess output data for an unrecognised program.
namespace gx2::streamout {
struct Lane {
    uint32_t first{}, step{}, constant{}, divisor{}, span{};
    bool swap{}, byte{}, integer{}, signedByte{};
    uint32_t load(uint32_t vertex, uint32_t instance) const {
        if (!first) return constant;
        const auto* src = mem::ptr(first + (divisor ? instance / divisor : vertex) * step);
        uint32_t word;
        if (!byte) {
            std::memcpy(&word, src, 4);
            return swap ? __builtin_bswap32(word) : word;
        }
        const uint8_t raw = *static_cast<const uint8_t*>(src);
        const int value = signedByte && raw >= 128 ? int(raw) - 256 : int(raw);
        if (integer) return uint32_t(value);
        const float converted = signedByte ? std::max(-1.f, value / 127.f) : value / 255.f;
        std::memcpy(&word, &converted, 4);
        return word;
    }
};
struct Target {
    uint32_t address, offset, stride, capacity;
    uint32_t mask;
    Lane lanes[32];
};

static bool fetch_lane(const uint32_t* regs, uint32_t fs, uint32_t attrs, uint32_t gpr,
                       uint32_t component, uint32_t first, uint32_t count, uint32_t instanceBase,
                       uint32_t instances, Lane& lane) {
    if (!gpr || gpr > 32) return false;
    const auto semantic = regs[mmSQ_VTX_SEMANTIC_0 + gpr - 1];
    if (semantic > 255) return false;
    for (uint32_t i = 0; i + 1 < gpr; ++i)
        if (regs[mmSQ_VTX_SEMANTIC_0 + i] == semantic) return false;
    uint32_t entry = 0;
    for (uint32_t i = 0; i < attrs; ++i) {
        const auto candidate = fs + 16 * (i + 1);
        if ((ld32(candidate) & 255) == semantic) {
            if (entry) return false;
            entry = candidate;
        }
    }
    if (!entry) return false;
    const auto info = ld32(entry);
    const auto slot = (info >> 8) & 255;
    const auto endian = info >> 24;
    const uint32_t indexType = (info >> 16) & 255;
    if (slot >= 16 || indexType > 1 || (endian != 0 && endian != 2 && endian != 3)) return false;
    const auto formatWord = ld32(entry + 8), fmt = formatWord & 0xffff;
    uint32_t width = fmt == 0x806 ? 1 : fmt == 0x80d ? 2 : fmt == 0x811 ? 3 : fmt == 0x813 ? 4 : 0;
    if (!width && !(fmt & ~0x3ffu)) {
        // GX2AttribFormat 8-bit components. The default fetch order is
        // native byte order, unlike the default word swap for floats.
        const uint32_t type = fmt & 255;
        width = type == 0 ? 1 : type == 4 ? 2 : type == 10 ? 4 : 0;
        lane.byte = true;
        lane.integer = (fmt & 0x100) != 0;
        lane.signedByte = (fmt & 0x200) != 0;
        if (endian == 2 && width != 4) return false;
    }
    if (!width) return false;
    auto selector = (ld32(entry + 12) >> (24 - component * 8)) & 255;
    if (selector == 4 || selector == 5) {
        lane.constant = selector == 4 ? 0u : lane.integer ? 1u : 0x3f800000u;
        return true;
    }
    if (selector >= width) return false;
    if (lane.byte && endian == 2) selector = 3 - selector;
    if (indexType) {
        lane.divisor = std::max(1u, formatWord >> 16);
        first = instanceBase;
        count = (instances - 1) / lane.divisor + 1;
    }
    const auto* binding = regs + mmSQ_VTX_ATTRIBUTE_BLOCK_START + 7 * slot;
    const uint64_t bytes = uint64_t(binding[1]) + 1;
    const uint32_t step = (binding[2] >> 11) & 0xffff;
    const uint32_t size = lane.byte ? 1 : 4;
    const uint64_t begin = uint64_t(ld32(entry + 4)) + uint64_t(first) * step + selector * size;
    const uint64_t span = uint64_t(count - 1) * step + size;
    if (!step || bytes > UINT32_MAX || begin + span > bytes ||
        !writable(binding[0], uint32_t(bytes))) return false;
    lane.first = binding[0] + uint32_t(begin);
    lane.step = step;
    lane.span = uint32_t(span);
    lane.swap = endian != 0;
    return true;
}

static bool overlaps(uint32_t a, uint32_t bytes, uint32_t b, uint32_t length) {
    return uint64_t(a) < uint64_t(b) + length && uint64_t(b) < uint64_t(a) + bytes;
}

// Point, line and triangle lists without geometry, ALU or branching.
// Validate every participating input and output before publishing a byte.
// A full stream drops whole primitives.
static bool capture(const uint32_t* regs, uint32_t primitive, uint32_t count, uint32_t first,
                    uint32_t instances, void (*apply)(uint32_t,const uint32_t*,uint32_t),
                    void (*dirty)(uint32_t,uint32_t), uint32_t& written,
                    uint32_t index_address = 0, uint32_t index_type = 0, uint32_t instanceBase = 0) {
    written = 0;
    const auto group = primitive == 1 ? 1u : primitive == 2 ? 2u : primitive == 4 ? 3u : 0u;
    if (!group || !count || !instances || uint64_t(count) * instances > 0x10000 || (regs[0xa290] & 3) ||
        regs[mmSQ_PGM_START_VS] > 0xffffff || regs[mmSQ_PGM_START_FS] > 0xffffff) return false;
    count -= count % group;
    if (!count) return false;
    const auto vs = regs[mmSQ_PGM_START_VS] << 8, fs = regs[mmSQ_PGM_START_FS] << 8;
    const auto length = regs[mmSQ_PGM_START_VS + 1], fetch = regs[mmSQ_PGM_START_FS + 1];
    if (!length || length > 256 || !resources::valid(vs, length * 8) ||
        fetch < 4 || fetch > 130 || !resources::valid(fs, fetch * 8) || ld32(fs) != 0x57574653) return false;
    const auto attrs = ld32(fs + 4);
    if (!attrs || attrs > 64 || 2 + attrs * 2 != fetch) return false;
    // Index layouts agree with the backend's read_index. Snapshot indices
    // before reading attributes so later writes cannot change a validated
    // offset. Reject primitive restart instead of emitting a marker vertex.
    uint32_t range = count;
    std::vector<uint32_t> indices;
    if (index_address) {
        const uint32_t bytes = index_type == 0 || index_type == 4 ? 2 :
                               index_type == 1 || index_type == 9 ? 4 : 0;
        if (!bytes || (regs[mmVGT_MULTI_PRIM_IB_RESET_EN] & 1) ||
            !writable(index_address, bytes * count)) return false;
        indices.resize(count);
        range = 0;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t word = 0;
            std::memcpy(&word, mem::ptr(index_address + i * bytes), bytes);
            if (index_type == 4) word = __builtin_bswap16(uint16_t(word));
            if (index_type == 9) word = __builtin_bswap32(word);
            if (word == UINT32_MAX) return false;
            range = std::max(range, word + 1);
            indices[i] = word;
        }
    }
    Target targets[4]{};
    bool imported = false, ended = false, exporting = false;
    uint32_t vertices = count * instances;
    for (uint32_t i = 0; i < length && !ended; ++i) {
        // Latte shader words are little endian, unlike the Cafe descriptors.
        const auto low = __builtin_bswap32(ld32(vs + i * 8));
        const auto high = __builtin_bswap32(ld32(vs + i * 8 + 4));
        const auto opcode = (high >> 23) & 127;
        ended = high & (1u << 21);
        if (opcode == 0 || opcode == 0x13) {
            if (high & 0x307) return false; // conditional or stack-modifying instruction
            if (opcode == 0x13) imported = true;
            continue;
        }
        if (opcode == 0x27 || opcode == 0x28) continue; // ordinary raster export
        if (!imported || opcode < 0x20 || opcode > 0x23 || (high & 0xf0000) ||
            (low & ((3u << 13) | (1u << 22)))) return false;
        const auto slot = opcode - 0x20;
        auto& sink = targets[slot];
        const auto* stream = regs + mmVGT_STRMOUT_BUFFER_SIZE_0 + 4 * slot;
        if (!sink.stride) {
            if (!stream[1] || stream[1] > 32 || stream[2] > 0xffffff ||
                stream[0] > UINT32_MAX / 4 || (stream[3] & 3)) return false;
            sink.address = stream[2] << 8;
            sink.stride = stream[1] * 4;
            sink.capacity = stream[0] * 4;
            sink.offset = stream[3];
            if (sink.offset > sink.capacity || !writable(sink.address, sink.capacity)) return false;
            vertices = std::min(vertices, (sink.capacity - sink.offset) / sink.stride);
        }
        const uint32_t base = low & 0x1fff, gpr = (low >> 15) & 127;
        const uint32_t width = (high & 0xfff) + 1, mask = (high >> 12) & 15;
        if (width > 4 || !mask || (mask >> width)) return false;
        for (unsigned j = 0; j < width; ++j) {
            if (!(mask & (1u << j))) continue;
            const auto lane = base + j;
            if (lane >= stream[1] || (sink.mask & (1u << lane)) ||
                !fetch_lane(regs, fs, attrs, gpr, j, first, range, instanceBase, instances, sink.lanes[lane])) return false;
            sink.mask |= 1u << lane;
            exporting = true;
        }
    }
    if (!ended || !exporting) return false;
    vertices -= vertices % group;
    if (!vertices) return true;
    for (const auto& t : targets) {
        if (!t.stride) continue;
        const uint32_t dest = t.address + t.offset, length = vertices * t.stride;
        if (overlaps(dest, length, vs, regs[mmSQ_PGM_START_VS + 1] * 8) ||
            overlaps(dest, length, fs, fetch * 8)) return false;
        for (const auto& other : targets) {
            if (!other.stride) continue;
            if (&other != &t && overlaps(dest, length, other.address + other.offset, vertices * other.stride))
                return false;
            for (const auto& lane : other.lanes)
                if (lane.first && overlaps(dest, length, lane.first, lane.span)) return false;
        }
    }
    for (uint32_t slot = 0; slot < 4; ++slot) {
        const auto& t = targets[slot];
        if (!t.stride) continue;
        const auto start = t.address + t.offset;
        for (uint32_t j = 0; j < t.stride / 4; ++j) {
            if (!(t.mask & (1u << j))) continue;
            const auto& lane = t.lanes[j];
            for (uint32_t k = 0; k < vertices; ++k) {
                const uint32_t input = k % count;
                const uint32_t word = lane.load(indices.empty() ? input : indices[input], k / count);
                std::memcpy(mem::ptr(start + k * t.stride + j * 4), &word, 4);
            }
        }
        dirty(start, vertices * t.stride);
        const uint32_t end = t.offset + vertices * t.stride;
        apply(mmVGT_STRMOUT_BUFFER_OFFSET_0 + slot * 4, &end, 1);
    }
    written = vertices / group;
    return true;
}
} // namespace gx2::streamout
