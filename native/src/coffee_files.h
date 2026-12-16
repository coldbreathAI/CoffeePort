#pragma once

// Read-only game data. Built from the same inventory as the verified ZIP.
// The selected file contents are immutable after launching the guest.
#include "coffee_usage.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace coffee_files {
constexpr size_t MaxIndex = 32u<<20, MaxCount = 200000;
constexpr size_t MaxSmall = 128u<<10, Chunk = 512u<<10;

struct Entry {
    uint32_t bytes;
    const uint8_t* sha;
    std::string name;
    bool keep;
    uint8_t priority{};
};
struct Plan {
    std::vector<Entry> list;
    const uint8_t* id{};
    uint64_t bytes{}, work{};
    size_t ram{}, count{};
    bool cold{};
};
struct Blob {
    const uint8_t* p;
    size_t size;
    size_t read(void* output,uint64_t pos,size_t length) const {
        if (pos>=size || !length) return 0;
        size_t n=std::min(length,size-size_t(pos));
        std::memcpy(output,p+size_t(pos),n);
        return n;
    }
};
struct Free { void operator()(uint8_t* p) const { std::free(p); } };
using Storage=std::unique_ptr<uint8_t,Free>;
struct Cache {
    Storage data;
    std::unordered_map<std::string,Blob> files;
    size_t used{};
    size_t capacity{};
    const Blob* find(const std::string& path) const {
        auto it=files.find(path);
        return it==files.end()?nullptr:&it->second;
    }
};
inline Cache cache;

// Keep the most frequently consumed files first, followed by small files.
// Retain the original order in the read list. A cold scan must still verify
// every entry, even with no room to retain any content.
inline void fit(Plan& plan,size_t budget) {
    if (plan.ram>budget) {
        std::vector<size_t> candidates;
        if (budget) {
            for(size_t i=0;i<plan.list.size();++i)
                if(plan.list[i].keep && plan.list[i].bytes<=budget)candidates.push_back(i);
            std::sort(candidates.begin(),candidates.end(),[&](size_t a,size_t b){
                const auto& x=plan.list[a];
                const auto& y=plan.list[b];
                if (x.priority!=y.priority) return x.priority>y.priority;
                return x.bytes!=y.bytes ? x.bytes<y.bytes : a<b;
            });
        }
        for(auto& e:plan.list)e.keep=false;
        plan.ram=0;
        for (const size_t i:candidates) {
            auto& e=plan.list[i];
            if (e.bytes>budget-plan.ram) continue;
            plan.ram+=e.bytes;
            e.keep=true;
        }
    }
    if (!plan.cold) plan.list.erase(std::remove_if(plan.list.begin(),plan.list.end(),
        [](const Entry& e){return !e.keep;}),plan.list.end());
    plan.count=plan.list.size();
    plan.work=0;
    for (const auto& e:plan.list) plan.work+=std::max(e.bytes,1u);
}

// A large contiguous allocation can fail despite a generous heap reading.
// Retry a smaller set before doing any SD reads. Never publish partial files.
template<class Allocate>
inline void reserve(Plan& plan,Cache& storage,size_t budget,Allocate alloc) {
    storage=Cache{};
    if(plan.ram>budget)fit(plan,budget);
    while(plan.ram) {
        storage.data.reset(static_cast<uint8_t*>(alloc(plan.ram)));
        if(storage.data) { storage.capacity=plan.ram; break; }
        fit(plan,plan.ram/2);
    }
}

template<class T> inline T get(const uint8_t* p) {
    T value;
    std::memcpy(&value,p,sizeof value);
    return value;
}
inline bool valid(const std::string& path) {
    if (path.compare(0,8,"content/") && path.compare(0,5,"code/") && path.compare(0,5,"meta/")) return false;
    if (path.find_first_of("\\:\r\n")!=std::string::npos || path.find('\0')!=std::string::npos) return false;
    for (size_t i=0;;) {
        size_t j=path.find('/',i);
        if (j==std::string::npos) j=path.size();
        if (j==i || (path[i]=='.' && (j==i+1 || (j==i+2 && path[i+1]=='.')))) return false;
        if (j==path.size()) return true;
        i=j+1;
    }
}

inline bool parse(Plan& plan,const uint8_t* p,size_t size,bool cold,size_t budget,
                  Usage* usageLog=nullptr,const std::string& root={},const char* history=nullptr,
                  bool maximum=false) {
    if (size<48 || size>MaxIndex || std::memcmp(p,"CFI1",4)) return false;
    const size_t count=get<uint32_t>(p+4);
    if (!count || count>MaxCount || count>(size-48)/39) return false;
    const uint64_t bytes=get<uint64_t>(p+8);
    Plan next;
    next.cold=cold;
    next.id=p+16;
    next.list.reserve(count);
    if(!maximum)budget=std::min(budget,MaxRam);
    size_t at=48;
    uint64_t content=0;
    for (size_t i=0;i<count;++i) {
        if (size-at<38) return false;
        const auto n=get<uint32_t>(p+at);
        const auto len=get<uint16_t>(p+at+4);
        const auto sha=p+at+6;
        at+=38;
        if (!len || len>1023 || len>size-at) return false;
        std::string path(reinterpret_cast<const char*>(p+at),len);
        at+=len;
        if (!valid(path)) return false;
        next.bytes+=n;
        if (!path.compare(0,8,"content/")) content+=n;
        next.list.push_back({n,sha,std::move(path),false});
    }
    if (at!=size || bytes!=next.bytes) return false;
    if (usageLog) usageLog->start(next.id,count,history);
    const bool full=content<=budget;
    const bool learned=usageLog && usageLog->learned;
    const size_t initial=budget>=256*MiB && !learned?MiB:MaxSmall;
    for (size_t i=0;i<count;++i) {
        auto& e=next.list[i];
        if (!e.bytes || e.name.compare(0,8,"content/")) continue;
        if (usageLog) usageLog->add(i,root+"/"+e.name,e.bytes);
        if(learned)e.priority=usageLog->prior[i];
        if (!maximum && !full && e.bytes>initial && !(e.priority>=16 && e.bytes<=MaxTrackedFile))continue;
        next.ram+=e.bytes;
        e.keep=true;
    }
    fit(next,budget);
    plan=std::move(next);
    return true;
}

struct Result {
    uint64_t bytes{};
    size_t finished{}, errors{};
    bool skipped{};
};
template<class Hash,class Poll,class Problem>
Result load(const Plan& plan,const std::string& root, Cache& storage, Poll poll,Problem problem) {
    Result r;
    if (!plan.count) return r;
    Storage buffer(static_cast<uint8_t*>(std::malloc(Chunk)));
    if (!buffer) { r.skipped=true; return r; }
    if (storage.used || !storage.files.empty() || storage.capacity!=plan.ram) {
        storage=Cache{};
        if (plan.ram) storage.data.reset(static_cast<uint8_t*>(std::malloc(plan.ram)));
        if(storage.data)storage.capacity=plan.ram;
    }
    uint64_t done=0;
    for (const Entry& entry:plan.list) {
        if (!poll(entry.name,done,r.finished,plan)) { r.skipped=true; break; }
        std::string path=root+"/"+entry.name;
        std::unique_ptr<FILE,decltype(&std::fclose)> f(std::fopen(path.c_str(),"rb"),&std::fclose);
        uint8_t* dest=entry.keep && storage.data && entry.bytes<=storage.capacity-storage.used ?
            storage.data.get()+storage.used : nullptr;
        bool ok=bool(f);
        Hash hash;
        uint64_t pos=0;
        while (ok && pos<entry.bytes) {
            size_t ask=std::min<uint64_t>(Chunk,entry.bytes-pos);
            auto* p=dest?dest+pos:buffer.get();
            size_t got=std::fread(p,1,ask,f.get());
            if (got) hash.update(p,got);
            pos+=got;
            r.bytes+=got;
            if (got!=ask) { ok=false; break; }
            if (pos<entry.bytes && !poll(entry.name,done+pos,r.finished,plan)) {
                r.skipped=true;
                return r;
            }
        }
        if (ok) ok=std::fgetc(f.get())==EOF && !std::ferror(f.get()) && hash.matches(entry.sha);
        if (!ok) {
            ++r.errors;
            problem(r.finished+1,entry.name,!f);
        } else if (dest) {
            storage.files.emplace(path,Blob{dest,entry.bytes});
            storage.used+=entry.bytes;
        }
        ++r.finished;
        done+=std::max(entry.bytes,1u);
    }
    return r;
}
} // namespace coffee_files
