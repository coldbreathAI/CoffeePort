#pragma once
#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <locale>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace coffee_metrics {
// Called only for a new image. GX2 can retire a frame while keeping the
// previous image on screen to wait for a shader. Those frames do not count.
struct PresentationRate {
    uint64_t start{}, intervals{};
    double fps{};
    bool active{};
    bool update(uint64_t now) {
        if(!active || now<start) {
            active=true;
            start=now;
            fps=0;
            intervals=0;
            return true;
        }
        ++intervals;
        if(now-start<500'000'000ull)return false;
        fps=double(intervals)*1e9/double(now-start);
        intervals=0;
        start=now;
        return true;
    }
};
namespace detail {
using Probe = uint64_t (*)();
struct Sample { uint64_t time, sd, ram, jobs; };
struct Bucket { uint64_t count, ns; };
struct Session {
    std::string version, profile, mode;
    uint64_t begin, load, prepared, preload, intervals, elapsed, spikes;
    uint64_t gameSd, gameRam, gameJobs;
    Probe clock, memory;
    uint64_t lastProbe, peakBytes, memorySamples;
    bool active, loaded, anchored;
    Sample last;
    // One-millisecond bins up to 256 ms, then powers of two for long stalls.
    // Never allocate samples on the rendering thread.
    Bucket bins[294];
    struct Spike { uint64_t offset, ns, sd, ram, jobs; } examples[64];
};
inline Session s{};
inline std::mutex guard;
inline std::atomic<bool> collecting{false};
inline std::atomic<unsigned> probes[2]{};

inline void sample_memory(uint64_t now) {
    if (!s.memory) return;
    s.lastProbe=now;
    // The OS measures the process, including its reserved pages. This is
    // not the game's allocation total or a continuous high-water mark.
    if (const auto bytes=s.memory()) {
        s.peakBytes=(std::max)(s.peakBytes,bytes);
        ++s.memorySamples;
    }
}

inline std::string quote(const std::string& value) {
    std::string out="\"";
    for (unsigned char c:value) {
        if (c<32) {
            char escaped[8];
            std::snprintf(escaped,sizeof escaped,"\\u%04x",unsigned(c));
            out+=escaped;
        } else {
            if (c=='"' || c=='\\') out+='\\';
            out+=char(c);
        }
    }
    return out+'"';
}

inline FILE* create(char* path, size_t size) {
#ifdef _WIN32
    _mkdir("logs");
#else
    mkdir("logs",0777);
#endif
    for (unsigned i=0;i<10000;++i) {
        std::snprintf(path,size,"logs/metrics-%llu-%u.json",
                      static_cast<unsigned long long>(s.begin),i);
#ifdef _WIN32
        int fd=_open(path,_O_BINARY|_O_WRONLY|_O_CREAT|_O_EXCL,_S_IREAD|_S_IWRITE);
#else
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
#endif
        if (fd<0) {
            if (errno==EEXIST) continue;
            return nullptr;
        }
#ifdef _WIN32
        FILE* file=_fdopen(fd,"wb");
        if (!file) _close(fd);
#else
        FILE* file=fdopen(fd,"wb");
        if (!file) close(fd);
#endif
        if (!file) std::remove(path);
        return file;
    }
    return nullptr;
}

inline double low() {
    // Average the slowest ceil(1%) intervals, prorating the cutoff bin.
    const auto target=(s.intervals+99)/100;
    auto remaining=target;
    double ns=0;
    for (size_t i=sizeof(s.bins)/sizeof(*s.bins);i && remaining;) {
        const auto& b=s.bins[--i];
        if (!b.count) continue;
        auto used=(std::min)(remaining,b.count);
        ns+=double(b.ns)*used/b.count;
        remaining-=used;
    }
    return target*1e9/ns;
}

inline uint64_t percentile(unsigned percent) {
    // Nearest rank, using the mean of the bucket containing that rank.
    uint64_t rank=(s.intervals*percent+99)/100;
    for (const auto& b:s.bins) {
        if (rank<=b.count) return b.ns/b.count;
        rank-=b.count;
    }
    return 0;
}
} // namespace detail

// Called only for a newly recorded failed lookup. This is not a call to an
// unsupported function. Do not acquire another mutex under g_dyn_mutex.
inline void unresolved(bool data) {
    if (detail::collecting.load(std::memory_order_relaxed))
        detail::probes[data].fetch_add(1,std::memory_order_relaxed);
}

inline void start(const char* version,const char* profile,const char* mode,uint64_t now_ns,
                  detail::Probe clock=nullptr,detail::Probe memory=nullptr) {
    std::lock_guard lock(detail::guard);
    auto& s=detail::s;
    s={};
    s.active=true;
    s.begin=now_ns;
    s.version=version;
    s.profile=profile;
    s.mode=mode;
    s.clock=clock;
    s.memory=memory;
    for (auto& probe:detail::probes) probe.store(0,std::memory_order_relaxed);
    detail::collecting.store(true,std::memory_order_relaxed);
    detail::sample_memory(now_ns);
}

inline void ready(uint64_t now_ns,uint64_t shadersPrepared,uint64_t preloadBytes,
                  uint64_t sdBytes=0,uint64_t ramBytes=0) {
    std::lock_guard lock(detail::guard);
    auto& s=detail::s;
    if (!s.active || s.loaded || now_ns<s.begin) return;
    s.loaded=true;
    s.load=now_ns-s.begin;
    s.prepared=shadersPrepared;
    s.preload=preloadBytes;
    s.last={now_ns,sdBytes,ramBytes,shadersPrepared};
    detail::sample_memory(now_ns);
}

inline void frame(uint64_t now_ns,uint64_t sdBytes,uint64_t ramBytes,uint64_t shaderJobs) {
    std::lock_guard lock(detail::guard);
    auto& s=detail::s;
    if (!s.loaded || !s.active || now_ns<s.begin+s.load) return;
    auto prev=s.last;
    if (s.anchored && now_ns<=prev.time) return;
    if (now_ns-s.lastProbe>=1000000000) detail::sample_memory(now_ns);
    // Counter deltas include the interval from ready to the first present,
    // but that interval must never contribute to the frame rate.
    auto delta=[](uint64_t n,uint64_t p){return n>=p?n-p:n;};
    const auto sd=delta(sdBytes,prev.sd),ram=delta(ramBytes,prev.ram),jobs=delta(shaderJobs,prev.jobs);
    s.gameSd+=sd;
    s.gameRam+=ram;
    s.gameJobs+=jobs;
    s.last={now_ns,sdBytes,ramBytes,shaderJobs};
    if (!s.anchored) { s.anchored=true; return; }
    const auto ns=now_ns-prev.time;
    ++s.intervals;
    s.elapsed+=ns;
    const auto ms=ns/1000000;
    auto& b=s.bins[ms<256 ? ms : 247+std::bit_width(ms)];
    ++b.count;
    b.ns+=ns;
    if (ns>50000000 && ++s.spikes<=64) {
        s.examples[s.spikes-1]={now_ns-s.begin,ns,sd,ram,jobs};
    }
}

inline void finish() {
    if (!detail::collecting.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(detail::guard);
    auto& s=detail::s;
    if (!s.active) return;
    s.active=false;
    const auto end=s.clock?s.clock():0;
    detail::sample_memory(end);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out<<"{\"version\":"<<detail::quote(s.version)<<",\"profile\":"<<detail::quote(s.profile)
       <<",\"mode\":"<<detail::quote(s.mode)<<",\"session_ns\":";
    if (s.clock && end>=s.begin && end>=s.last.time) out<<end-s.begin;
    else out<<"null";
    out<<",\"memory_bytes\":";
    if (s.memorySamples) out<<s.peakBytes;
    else out<<"null";
    out<<",\"memory_samples\":"<<s.memorySamples
       <<",\"memory_scope\":\"sampled_process_peak\""
       <<",\"unresolved_dynamic_lookups\":{\"functions\":"<<detail::probes[0].load(std::memory_order_relaxed)
       <<",\"data\":"<<detail::probes[1].load(std::memory_order_relaxed)<<",\"record_limit\":128}";
    if (s.loaded)
        out<<",\"load_ns\":"<<s.load<<",\"shaders_prepared\":"<<s.prepared
           <<",\"preload_bytes\":"<<s.preload;
    out<<",\"frame_intervals\":"<<s.intervals<<",\"frame_window_ns\":"<<s.elapsed;
    if (s.anchored)
        out<<",\"game_sd_bytes\":"<<s.gameSd<<",\"game_ram_bytes\":"<<s.gameRam
           <<",\"game_shader_jobs\":"<<s.gameJobs;
    else out<<",\"game_sd_bytes\":null,\"game_ram_bytes\":null,\"game_shader_jobs\":null";
    if (s.intervals)
        out<<",\"mean_fps\":"<<s.intervals*1e9/s.elapsed<<",\"low_1pct_fps_estimate\":"<<detail::low()
           <<",\"frame_p95_ns_estimate\":"<<detail::percentile(95)
           <<",\"frame_p99_ns_estimate\":"<<detail::percentile(99);
    else out<<",\"mean_fps\":null,\"low_1pct_fps_estimate\":null"
              ",\"frame_p95_ns_estimate\":null,\"frame_p99_ns_estimate\":null";
    out<<",\"spikes_over_50ms\":"<<s.spikes<<",\"spikes\":[";
    for (unsigned i=0;i<s.spikes && i<64;++i) {
        auto& e=s.examples[i];
        if (i) out<<',';
        out<<"{\"offset_ns\":"<<e.offset<<",\"duration_ns\":"<<e.ns
           <<",\"sd_bytes\":"<<e.sd<<",\"ram_bytes\":"<<e.ram<<",\"shader_jobs\":"<<e.jobs<<"}";
    }
    out<<"]}\n";
    auto data=out.str();
    char path[96];
    if (auto file=detail::create(path,sizeof path)) {
        auto written=std::fwrite(data.data(),1,data.size(),file);
        if (std::fclose(file) || written!=data.size()) std::remove(path);
    }
    // A simultaneous _Exit must wait for this write to complete.
    detail::collecting.store(false,std::memory_order_relaxed);
}
} // namespace coffee_metrics
