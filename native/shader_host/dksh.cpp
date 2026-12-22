// Offline T239 worker. Only bounded WGS1 source batches from CoffeePort are accepted.
// The conversion, SPIR-V frontend, NAK backend and cache schema match the runtime.
#include "uam_api.h"
#include "shader_files.h"
#include "shader_limits.h"
#include "stream_outputs.h"
#include <cstdio>
#include <cstring>
#include <fstream>

namespace {
uint32_t word(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

bool bounded(const std::vector<uint8_t>& b) {
    if (b.size() < 4 || memcmp(b.data(), "WGS1", 4)) return false;
    size_t i = 4, raw = 0, count = 0;
    while (i < b.size()) {
        if (b.size() - i < 18 || b[i] != 1 || b[i+1] > 1 || ++count > 128) return false;
        size_t packed = word(&b[i+10]), n = word(&b[i+14]);
        if (!packed || !n || packed > b.size() - i - 18 || n > (2<<20) || (raw += n) > (16<<20))
            return false;
        i += packed + 18;
    }
    return count != 0;
}

// Keep this in sync with gfxdk::hash_bytes. glslHash, not just the program
// address, determines which translated variant gets used on the console.
uint64_t key(const gfxdk::Wgs1Source& s) {
    uint64_t h = s.vertex ? 0x1111 : 0x2222;
    const auto* p = reinterpret_cast<const uint8_t*>(s.glsl.data());
    size_t i = 0;
    for (; i+8 <= s.glsl.size(); i+=8) {
        uint64_t v;
        memcpy(&v, p+i, 8);
        h = (h ^ v) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    for (; i < s.glsl.size(); ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h ^ (h >> 29);
}
}

int main() {
    using namespace gfxdk;
    std::ifstream in("input.wgs", std::ios::binary | std::ios::ate);
    if (!in || in.tellg() <= 4 || in.tellg() > (16<<20)) return 2;
    std::vector<uint8_t> data(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(data.data()), data.size()) || !bounded(data)) return 3;
    std::vector<Wgs1Source> sources;
    std::string err;
    if (!read_wgs1(data, &sources, &err)) return 4;
    auto cache = wdk1_header(dksh_uam_id());
    uam::init(false);
    for (const auto& s : sources) {
        if (s.hash != key(s) || s.glsl.find('\0') != std::string::npos) continue;
        ConvertedBindings b;
        auto glsl = glsl_to_deko(s.glsl, s.vertex, &b, DekoGlsl::Vulkan);
        if (s.vertex) separate_stream_outputs(glsl);
        if (glsl.empty()) continue;
        const auto stage = s.vertex ? uam::Stage::Vertex : uam::Stage::Fragment;
        auto r = uam::compile(stage, glsl.c_str());
        if (!r.ok) continue;
        const auto check = shader_limits::inspect(r.dksh.data(), r.dksh.size());
        if (check.error || check.vertex != s.vertex || cache.size()+145+r.dksh.size() > (8<<20)) continue;
        DkshRecord entry;
        entry.glslHash = s.hash;
        entry.stage = uint8_t(stage);
        entry.set_bindings(b);
        entry.dksh = std::move(r.dksh);
        append_wdk1_record(&cache, entry);
    }
    uam::shutdown();
    std::ofstream out("output.wdk", std::ios::binary);
    out.write(reinterpret_cast<const char*>(cache.data()), cache.size());
    out.close();
    return out ? 0 : 5;
}
