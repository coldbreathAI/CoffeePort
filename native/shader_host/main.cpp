// Offline conversion of GX2 programs to the same OpenGL source the
// deko3d renderer hashes. A guessed state is only useful on an exact match.
#include <fstream>
#include <stdexcept>

#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/Renderer/OpenGL/OpenGLRenderer.h"
#include "util/helpers/StringBuf.h"
#include "vertex.h"

LatteDecompilerShader* FinishDecompiledShader(LatteDecompilerOutput_t&);
std::unique_ptr<Renderer> g_renderer = std::make_unique<OpenGLRenderer>();
void cemu_shim_log(const std::string&) {}

namespace {
static_assert(std::endian::native == std::endian::little);
using Header = std::array<uint32_t, 43>; // bytes, uniform mode, GX2PixelShader.regs
using Program = std::vector<uint32_t>;
constexpr uint32_t kUnits = Latte::GPU_LIMITS::NUM_TEXTURES_PER_STAGE;
constexpr uint32_t kMaxProgram = 0x40000;
constexpr uint32_t kMaxRecords = 65536;
constexpr uint32_t kMaxSource = 4 << 20;

// Reject invalid clause ranges before calling Latte. Unsupported variants
// leave an empty slot and can still be translated by the game at draw time.
bool valid_program(const Program& words, uint32_t size, bool vs = false, uint32_t start = 0) {
    const uint32_t end = size / 8;
    for (uint32_t i = start; i < end; ++i) {
        const auto lo = words[2 * i], hi = words[2 * i + 1];
        const auto op = (hi >> 23) & 127;
        if (op >= 64) {
            const auto addr = lo & 0x3fffffu;
            const auto count = ((hi >> 18) & 127u) + 1;
            if (addr >= end || count > end - addr) return false;
            continue;
        }
        if (op == 1) { // TEX, count is in 128-bit instructions
            const auto count = ((hi >> 10) & 7u) + ((hi >> 16) & 8u) + 1;
            if (lo >= end || count > (end - lo) / 2) return false;
            for (uint32_t t = 0; t < count; ++t) {
                const auto word = words[2 * lo + 4 * t];
                if (((word >> 8) & 255) >= kUnits) return false;
            }
        }
        if (vs && (op == 0x27 || op == 0x28)) {
            const auto kind = (lo >> 13) & 3, target = lo & 0x1fff;
            const auto last = target + ((hi >> 17) & 15);
            if (!((kind == 1 && target >= 60 && last <= 63) ||
                  (kind == 2 && last < 32)))
                return false;
        }
        // Latte parses a single level of subroutines. A return must be an
        // actual operation, not a NOP before the first instruction.
        if (op == 0x12 && (start || lo <= i || !valid_program(words, size, vs, lo))) return false;
        if (op == 0x14) return start != 0;
        if (start && i == start && (op == 0 || op == 0x13 || op == 0x0a)) return false;
        if (hi & (1u << 21)) return start == 0;
    }
    return false;
}

// Same program key as gfx/deko/shaders_dk.cpp, with a different salt per stage.
uint64_t program_key(const Program& words, uint32_t size, bool vs) {
    uint64_t hash = 0x9E3779B97F4A7C15ull;
    for (uint32_t i = 0; i < size / 4; i += 2) {
        const uint64_t word = words[i] | (uint64_t(words[i + 1]) << 32);
        hash = (hash ^ word) * 0xFF51AFD7ED558CCDull;
        hash ^= hash >> 32;
    }
    return hash ^ (hash >> 29) ^ (vs ? 0x1111 : 0x2222);
}

std::string translate(const Header& header, Program& words,
                      const vertex::State* vs = nullptr, LatteFetchShader* fetch = nullptr) {
    using namespace Latte;
    const uint32_t size = vs ? uint32_t(vs->vertex.size()) : header[0], mode = header[1] & 1;
    const uint32_t volumes = vs ? 0 : header[1] >> 1;
    if (!valid_program(words, size, vs != nullptr) || (vs && !fetch)) return {};
    const auto base = program_key(words, size, vs != nullptr);
    const auto* ps = header.data() + 2;
    std::vector<uint32_t> regs(0x10000);
    std::bitset<kUnits> cubes;
    auto run = [&]() -> std::string {
        // Latte can mutate the input registers. Rebind the complete state on retry.
        std::fill(regs.begin(), regs.end(), 0);
        if (vs) {
            vs->bind(regs.data());
            // Match GX2's default clip-space transform. A zero register requests
            // window-space positions and produces a different GLSL program.
            LATTE_PA_CL_VTE_CNTL vte{};
            vte.set_VPORT_X_OFFSET_ENA(true).set_VPORT_X_SCALE_ENA(true).set_VPORT_Y_OFFSET_ENA(true).set_VPORT_Y_SCALE_ENA(true);
            vte.set_VPORT_Z_OFFSET_ENA(true).set_VPORT_Z_SCALE_ENA(true).set_VTX_W0_FMT(true);
            regs[REGADDR::PA_CL_VTE_CNTL] = vte.getRawValue();
        }
        regs[mmSQ_PGM_START_PS + 1] = header[0] >> 3;
        regs[mmSQ_PGM_RESOURCES_PS] = ps[0];
        regs[mmSPI_PS_IN_CONTROL_0] = ps[2];
        regs[mmSPI_PS_IN_CONTROL_1] = ps[3];
        std::copy_n(ps + 5, ps[4], regs.begin() + mmSPI_PS_INPUT_CNTL_0);
        regs[mmCB_SHADER_MASK] = ps[37];
        regs[mmCB_SHADER_CONTROL] = ps[38];
        regs[mmDB_SHADER_CONTROL] = ps[39];
        regs[mmSPI_INPUT_Z] = ps[40];

        LATTE_SQ_CONFIG sq{};
        sq.set_DX9_CONSTS(mode == 0).set_ALU_INST_PREFER_VECTOR(true)
          .set_PS_PRIO(3).set_VS_PRIO(2).set_GS_PRIO(1).set_ES_PRIO(0);
        regs[REGADDR::SQ_CONFIG] = sq.getRawValue();
        regs[REGADDR::VGT_PRIMITIVE_TYPE] = uint32_t(LATTE_VGT_PRIMITIVE_TYPE::E_PRIMITIVE_TYPE::TRIANGLES);
        LATTE_CB_COLOR_CONTROL cb{};
        cb.set_SPECIAL_OP(LATTE_CB_COLOR_CONTROL::E_SPECIALOP::NORMAL)
          .set_ROP(LATTE_CB_COLOR_CONTROL::E_LOGICOP::COPY);
        regs[REGADDR::CB_COLOR_CONTROL] = cb.getRawValue();
        regs[REGADDR::CB_TARGET_MASK] = 0xf;
        regs[mmCB_COLOR0_INFO] = uint32_t(E_GX2SURFFMT::R8_G8_B8_A8_UNORM) << 2;
        for (uint32_t n = 0; n < kUnits; ++n) {
            regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + 7 * n] = uint32_t(E_DIM::DIM_2D);
            const auto start = vs ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS;
            // Same word and dimension as a live GX2 volume texture. Preserve the
            // third coordinate through Latte's own instruction translation.
            const auto dim = volumes & (1u << n) ? E_DIM::DIM_3D : E_DIM::DIM_2D;
            regs[start + 7 * n] = uint32_t(cubes.test(n) ? E_DIM::DIM_CUBEMAP : dim);
        }

        LatteShader_UpdatePSInputs(regs.data());
        LatteDecompilerOptions options;
        LatteDecompilerOutput_t output{};
        auto* program = reinterpret_cast<uint8_t*>(words.data());
        if (vs)
            LatteDecompiler_DecompileVertexShader(base, regs.data(), program, size, fetch, options, &output);
        else
            LatteDecompiler_DecompilePixelShader(base, regs.data(), program, size, options, &output);
        std::unique_ptr<LatteDecompilerShader> shader(output.shader);
        if (!shader) return {};
        std::unique_ptr<StringBuf> source(shader->strBuf_shaderSource);
        if (shader->hasError || !source) return {};
        FinishDecompiledShader(output);
        return source->c_str();
    };

    auto glsl = run();
    // SET_CUBEMAP_INDEX refers to a variable declared only for a cube sampler.
    for (uint32_t i = 0; i < kUnits; ++i) {
        const auto name = "cubeMapArrayIndex" + std::to_string(i);
        if (glsl.find(name + " =") != std::string::npos &&
            glsl.find("float " + name + " ") == std::string::npos)
            cubes.set(i);
    }
    return cubes.any() ? run() : glsl;
}

std::array<std::string, 2> vertex_sources(vertex::Bytes bytes) {
    vertex::State vs{};
    Header header{};
    if (!vertex::parse(bytes, vs, header)) return {};
    Program pixel(vs.pixel.size() / 4 + 4), words(vs.vertex.size() / 4 + 4);
    std::memcpy(pixel.data(), vs.pixel.data(), vs.pixel.size());
    std::memcpy(words.data(), vs.vertex.data(), vs.vertex.size());
    if (!valid_program(pixel, header[0])) return {};
    std::array<std::string, 2> results;
    for (size_t layout = 0; layout < results.size(); ++layout) {
        auto fetch = vertex::layout(vs, layout != 0);
        results[layout] = translate(header, words, &vs, fetch.get());
    }
    return results;
}

void convert() {
    std::ifstream input("input.dat", std::ios::binary);
    char magic[4];
    if (!input.read(magic, 4)) throw std::runtime_error("Missing input header");
    const bool vertices = !std::memcmp(magic, "CVS1", 4);
    const bool typed = !std::memcmp(magic, "CPS2", 4);
    if (!vertices && !typed && std::memcmp(magic, "CPS1", 4)) throw std::runtime_error("Unknown shader input");
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open("output.dat.part", std::ios::binary | std::ios::trunc);
    output.write("CGL1", 4);
    uint32_t records = 0, translated = 0;
    auto write = [&](const std::string& glsl) {
        const uint32_t size = glsl.size() <= kMaxSource ? uint32_t(glsl.size()) : 0;
        output.write(reinterpret_cast<const char*>(&size), sizeof(size));
        if (size) {
            output.write(glsl.data(), size);
            ++translated;
        }
    };
    while (input.peek() != std::char_traits<char>::eof()) {
        if (++records > kMaxRecords) throw std::runtime_error("Too many shader records");
        if (vertices) {
            uint32_t length;
            if (!input.read(reinterpret_cast<char*>(&length), 4) || length > (4u << 20))
                throw std::runtime_error("Invalid CVS1 length");
            std::vector<uint8_t> bytes(length);
            if (length && !input.read(reinterpret_cast<char*>(bytes.data()), length))
                throw std::runtime_error("Truncated CVS1 record");
            std::array<std::string, 2> sources;
            try {
                sources = vertex_sources(bytes);
            } catch (const std::exception&) {
                sources = {};
            }
            for (const auto& source : sources) write(source);
            continue;
        }
        Header h{};
        if (!input.read(reinterpret_cast<char*>(h.data()), sizeof(h)) ||
            !h[0] || h[0] > kMaxProgram || h[0] % 8 || (h[1] >> (typed ? kUnits + 1 : 1)) ||
            h[6] > 32 || (h[4] & 63) > 32)
            throw std::runtime_error("Invalid pixel record");
        // Preserve natural alignment and pad the final ALU literal group.
        Program words(h[0] / 4 + 4);
        if (!input.read(reinterpret_cast<char*>(words.data()), h[0]))
            throw std::runtime_error("Truncated pixel program");
        std::string glsl;
        try {
            glsl = translate(h, words);
        } catch (const std::exception&) {
            glsl.clear();
        }
        write(glsl);
    }
    if (!input.eof() || input.bad()) throw std::runtime_error("Shader input read failed");
    output.close();
    if (!MoveFileExW(L"output.dat.part", L"output.dat", MOVEFILE_REPLACE_EXISTING))
        throw std::runtime_error("Cannot commit CGL1 output");
    std::printf("Translated %u of %u %s variants\n", translated, records * (vertices ? 2 : 1),
                vertices ? "vertex" : "pixel");
}
} // namespace

int main() {
    try {
        convert();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
