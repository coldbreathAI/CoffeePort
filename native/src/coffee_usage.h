#pragma once
// The file inventory and the lookup table are frozen before guest startup.
// Only byte counters change while the game is running. Nothing is written
// in the read path. Hints contain inventory positions, never user paths.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace coffee_files {
constexpr size_t MiB = 1u<<20, MaxRam = 1536u*MiB, MaxTrackedFile = 64u*MiB;

// Optional maximum mode. Measure the uncommitted part of the application
// heap again after the compiler and GPU have started. Keep at least 4.5 GiB
// for scene changes on large heaps, and at least the normal 3/4 share on
// smaller heaps. Always leave 2.5 GiB, including allocation overhead.
inline size_t maximum_budget(size_t unused) {
    const uint64_t reserve=std::clamp<uint64_t>(unused-unused/4,2560ull*MiB,4608ull*MiB);
    if (unused<=reserve) return 0;
    return size_t((unused-reserve)/MiB)*MiB;
}

inline size_t ram_budget(size_t unused) {
    // Measured after guest, swapchain, shader workers and code heap setup.
    // Leave at least 2 GiB and at least 3/4 of unused heap for live gameplay.
    const size_t reserve=size_t(2048)*MiB;
    if (unused<=reserve) return 0;
    return std::min({MaxRam,unused-reserve,unused/4})/MiB*MiB;
}
struct Record {
    std::atomic<uint64_t> bytes{0};
    uint32_t size=0;
};
struct Usage {
    std::unique_ptr<Record[]> counters;
    std::unordered_map<std::string,size_t> table;
    std::vector<uint8_t> prior;
    uint8_t id[32]{};
    std::atomic<uint64_t> hits{0}, disk{0};
    bool learned=false;

    void start(const uint8_t* inventory,size_t count,const char* path) {
        table.clear();
        counters.reset(new Record[count]);
        std::memcpy(id,inventory,32);
        prior.assign(count,0);
        learned=false;
        if (!path) return;
        auto f=std::fopen(path,"rb");
        if (!f) return;
        uint8_t header[36];
        const bool ok=std::fread(header,1,36,f)==36 && !std::memcmp(header,"CFU1",4) &&
            !std::memcmp(header+4,id,32) && std::fread(prior.data(),1,count,f)==count &&
            std::fgetc(f)==EOF && !std::ferror(f);
        std::fclose(f);
        if (!ok) std::fill(prior.begin(),prior.end(),0);
        learned=std::any_of(prior.begin(),prior.end(),[](uint8_t v){return v!=0;});
    }
    void add(size_t index,const std::string& path,uint32_t bytes) {
        counters[index].size=bytes;
        table.emplace(path,index);
    }
    Record* lookup(const std::string& path) const {
        auto at=table.find(path);
        return at==table.end()?nullptr:&counters[at->second];
    }
    void note(Record* r,size_t size,bool memory) {
        if (!r || !size) return;
        r->bytes.fetch_add(size,std::memory_order_relaxed);
        (memory?hits:disk).fetch_add(size,std::memory_order_relaxed);
    }
    bool save(const char* path) const {
        if (table.empty()) return false;
        auto out=prior;
        bool useful=false;
        for (size_t i=0;i<out.size();++i) {
            const uint64_t n=counters[i].bytes.load(std::memory_order_relaxed);
            const uint64_t size=counters[i].size;
            if (!size) {out[i]=0;continue;}
            // One header read shouldn't cause a long intro movie to be loaded.
            // Decay missed entries when another level becomes active.
            const uint64_t score=std::min<uint64_t>(255,64*std::min(n,4*size)/size);
            useful|=score>=16;
            out[i]=uint8_t(std::max<uint64_t>(out[i]/2,score>=16?score:0));
        }
        if (!useful || out==prior) return false;
        const std::string tmp=std::string(path)+".tmp";
        auto f=std::fopen(tmp.c_str(),"wb");
        if (!f) return false;
        bool ok=std::fwrite("CFU1",1,4,f)==4 && std::fwrite(id,1,32,f)==32 &&
            std::fwrite(out.data(),1,out.size(),f)==out.size();
        if (std::fclose(f)) ok=false;
        if (ok) {
            std::remove(path);
            if (!std::rename(tmp.c_str(),path)) return true;
        }
        std::remove(tmp.c_str());
        return false;
    }
};
inline Usage usage;
} // namespace coffee_files
