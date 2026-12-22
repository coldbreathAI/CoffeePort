// Production queue state and methods are included by test_shader_usage.py.
// No SDK, real cache writes, worker threads or game files are required.
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../src/gfx/deko/shader_safety.h"
namespace shader_safety = gfxdk::shader_safety;

struct ConvertedBindings {};
struct DkShader {};
#include "queue_types.inc"
enum class ShaderStatus { Pending, Ready, Failed };
struct Shader {
    uint64_t glslHash;
    bool vertex;
    ShaderCode* code = nullptr;
    ShaderStatus status = ShaderStatus::Pending;
    std::string error;
    bool pending() const { return status == ShaderStatus::Pending; }
    bool ready() const { return status == ShaderStatus::Ready; }
};
struct {
    unsigned memoryHits{}, cacheHits{}, offlineHits{}, localHits{}, queued{}, compiled{}, failed{};
    uint64_t compileNs{}, loadNs{};
} g_total;
struct { struct { unsigned dkshLoads{}; } perf; } R;

constexpr int DK_SHADER_CODE_ALIGNMENT = 256, kLoggedFailures = 32;
uint64_t g_failuresLogged = 0, g_codeBytes = 0;
std::unordered_map<uint64_t, ShaderCode> codes;
std::mutex workerMutex;
std::vector<JobResult> results;
std::vector<Job> jobs;
unsigned saved = 0;
bool mappingMatches = true;
void set_bindings(Shader* sh, const ShaderCode&) {
    sh->status = mappingMatches ? ShaderStatus::Ready : ShaderStatus::Failed;
}
void queue_job(Job&& job) { jobs.push_back(std::move(job)); }
bool draws_wait() { return true; }
uint64_t now_ns() { return 200; }
const char* stage_name(bool vertex) { return vertex ? "VS" : "PS"; }
void LOG(const char*, ...) {}
bool code_load(DkShader&, const uint8_t* bytes, uint32_t, const char*) { return bytes[0] == 1; }
void cache_dksh(uint64_t, bool, const ConvertedBindings&, const std::vector<uint8_t>&) { ++saved; }
#include "queue_methods.inc"

ShaderCode& prepare(uint64_t hash, bool vertex) {
    auto& code = codes[hash];
    code.hash = hash;
    code.vertex = vertex;
    code.prepared = code.fromList = true;
    return code;
}

void finish(uint64_t hash, bool reachedCompiler, std::vector<uint8_t> bytes) {
    auto& r = results.emplace_back();
    r.hash = hash;
    r.ranCompiler = reachedCompiler;
    r.dksh = std::move(bytes);
    assert(load_results(1) == 1);
}

int main() {
    // A cached match with invalid bindings must not be reported or mask a later valid one.
    auto& cached = prepare(1, false);
    cached.origin = ShaderCode::Local;
    cached.state = ShaderCode::Ready;
    Shader ps{1, false};
    ps.code = code_for(&ps, {});
    mappingMatches = false;
    refresh(&ps);
    assert(!ps.ready() && prepPixelUses == 0);
    mappingMatches = true;
    for (int i = 0; i < 2; ++i) {
        Shader draw{1, false, &cached};
        refresh(&draw);
        assert(draw.ready());
    }
    assert(prepPixelUses == 1 && prepNewPixelUses == 0);

    // A new startup shader is counted only on its first successful demand.
    auto& fresh = prepare(2, true);
    finish(2, true, {1});
    assert(saved == 1 && compilerCalls == 1 && prepVertexUses == 0);
    Shader vs{2, true};
    vs.code = code_for(&vs, "vs");
    refresh(&vs);
    assert(vs.ready() && fresh.used && prepVertexUses == 1 && prepNewVertexUses == 1);

    // Failure before a draw: one retry with real source. A second failure is terminal.
    auto& rejected = prepare(3, false);
    finish(3, false, {});
    assert(saved == 1 && compilerCalls == 1);
    Shader late{3, false};
    late.code = code_for(&late, "live");
    assert(late.code == &rejected && jobs.size() == 1 && jobs.back().glsl == "live");
    finish(3, true, {0});
    code_for(&late, "again");
    refresh(&late);
    assert(jobs.size() == 1 && late.status == ShaderStatus::Failed && saved == 1);

    // A draw caught an unfinished list entry after startup cancellation.
    auto& waiting = prepare(4, true);
    Shader early{4, true};
    early.code = code_for(&early, "live after cancellation");
    assert(waiting.pendingLive && jobs.size() == 1);
    finish(4, true, {});
    assert(waiting.state == ShaderCode::Queued && !waiting.pendingLive && !waiting.prepared);
    assert(jobs.size() == 2 && jobs.back().glsl == "live after cancellation" && !jobs.back().background);
    finish(4, true, {1});
    refresh(&early);
    assert(early.ready() && saved == 2 && compilerCalls == 4 && prepNewVertexUses == 1);
}
