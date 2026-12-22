#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace gfxdk {
namespace stream_layout {

// Match only the declarations emitted by the Latte translator. Do not treat
// arbitrary GLSL, comments, macro parameters or input locations as outputs.
struct Cursor {
    std::string_view text;
    void trim() {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t' ||
                                 text.front() == '\n' || text.front() == '\r'))
            text.remove_prefix(1);
    }
    bool take(std::string_view token) {
        trim();
        if (text.substr(0, token.size()) != token) return false;
        text.remove_prefix(token.size());
        return true;
    }
    bool number(unsigned& n) {
        trim();
        size_t digits = 0;
        n = 0;
        while (!text.empty() && text.front() >= '0' && text.front() <= '9') {
            if (++digits > 4 || (digits > 1 && n == 0)) return false;
            n = n * 10 + unsigned(text.front() - '0');
            text.remove_prefix(1);
        }
        return digits != 0;
    }
    bool equal(unsigned expected) {
        unsigned n;
        return number(n) && n == expected;
    }
};

struct Block {
    size_t position, length;
    unsigned base, count;
};
inline uint32_t mask(unsigned count) {
    return UINT32_MAX >> (32 - count);
}
} // namespace stream_layout

// Vulkan shares the 32 generic output slots between raster varyings and
// transform feedback. A scalar array consumes one location per element.
// Keep the fragment interface and every byte offset/stride unchanged.
inline bool separate_stream_outputs(std::string& glsl) {
    using namespace stream_layout;
    if (glsl.find(") out XfbBlock") == std::string::npos) return false;
    std::array<Block, 4> blocks{};
    unsigned count = 0, buffers = 0;
    uint32_t raster = 0, feedback = 0;
    std::string_view rest(glsl);
    while (!rest.empty()) {
        auto end = rest.find('\n');
        Cursor line{rest.substr(0, end)};
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        if (line.take("XFB_BLOCK_LAYOUT(")) {
            unsigned id, stride, base, size;
            if (count == blocks.size() || !line.number(id) || id >= 4 || (buffers & (1u << id)) ||
                !line.take(",") || !line.number(stride) || !line.take(",")) return false;
            line.trim();
            const auto* start = line.text.data();
            if (!line.number(base) || base >= 32) return false;
            const size_t len = size_t(line.text.data() - start);
            if (!line.take(")") || !line.take("out XfbBlock") || !line.equal(id)) return false;
            line.trim();
            if (!line.text.empty()) return false;
            Cursor body{rest};
            if (!body.take("{") || !body.take("layout(xfb_buffer =") || !body.equal(id) ||
                !body.take(",") || !body.take("xfb_offset =") || !body.equal(0) ||
                !body.take(")") || !body.take("int sb") || !body.equal(id) ||
                !body.take("[") || !body.number(size) || !body.take("];") || !body.take("};") ||
                !size || size > 32 - base || size * 4 != stride) return false;
            rest = body.text;
            uint32_t range = mask(size) << base;
            if (feedback & range) return false;
            feedback |= range;
            buffers |= 1u << id;
            blocks[count++] = {size_t(start - glsl.data()), len, base, size};
        } else if (line.take("layout(location =")) {
            unsigned slot, semantic;
            if (!line.number(slot) || !line.take(")")) return false;
            if (line.take("in ")) continue;
            line.take("centroid ");
            line.take("noperspective ");
            line.take("flat ");
            if (!line.take("out vec4 passParameterSem") || !line.number(semantic) ||
                !line.take(";") || slot >= 32 || (raster & (1u << slot))) return false;
            line.trim();
            if (!line.text.empty()) return false;
            raster |= 1u << slot;
        } else if (line.text.find("out XfbBlock") != std::string_view::npos ||
                   (line.text.find("location") != std::string_view::npos &&
                    line.text.find(" out ") != std::string_view::npos)) {
            return false;
        }
    }
    if (!(feedback & raster)) return false;

    // Plan the entire edit before changing any text. The common case is a
    // dense set of varyings at zero. Also allow holes in sparse interfaces.
    for (unsigned i = 0; i < count; ++i) {
        auto& b = blocks[i];
        const auto range = mask(b.count);
        b.base = 0;
        while (b.base <= 32 - b.count && (raster & (range << b.base))) ++b.base;
        if (b.base > 32 - b.count) return false;
        raster |= range << b.base;
    }
    while (count) {
        const auto& b = blocks[--count];
        glsl.replace(b.position, b.length, std::to_string(b.base));
    }
    return true;
}
} // namespace gfxdk
