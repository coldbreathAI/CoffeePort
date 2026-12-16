// SPDX-License-Identifier: MPL-2.0
// Local, read-only view of the bounded JSON emitted by coffee_metrics.h.
#pragma once
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

namespace coffee_reports {
struct Report {
    std::string file;
    double mean=-1,low=-1,p95=-1,p99=-1,spikes=-1,seconds=-1,peak=-1,
           sd=-1,ram=-1,compiled=-1,prepared=-1,load=-1,missing=-1;
};

namespace detail {
using View=std::string_view;
constexpr size_t maxBytes=32*1024, maxCandidates=64;
constexpr double MiB=1024.*1024.;

inline bool digit(char c) { return c>='0' && c<='9'; }
inline bool decimal(View& v,uint64_t& n) {
    if (v.empty() || !digit(v.front()) || (v[0]=='0' && v.size()>1 && digit(v[1]))) return false;
    const auto parsed=std::from_chars(v.data(),v.data()+v.size(),n);
    if (parsed.ec!=std::errc{}) return false;
    v.remove_prefix(parsed.ptr-v.data());
    return true;
}

// Match only the writer's schemas. No substring search through game names,
// recursive descent into arbitrary JSON, or reliance on field order.
struct Reader {
    View v;
    void spaces() { while (!v.empty() && View(" \t\r\n").find(v[0])!=View::npos) v.remove_prefix(1); }
    bool take(char c) {
        spaces();
        if (v.empty() || v[0]!=c) return false;
        v.remove_prefix(1);
        return true;
    }
    bool quoted(View& text) {
        if (!take('"')) return false;
        const auto start=v;
        while (!v.empty()) {
            unsigned char c=v.front();
            v.remove_prefix(1);
            if (c=='"') { text=start.substr(0,start.size()-v.size()-1); return true; }
            if (c<32) return false;
            if (c!='\\') continue;
            if (v.empty()) return false;
            char esc=v.front();
            v.remove_prefix(1);
            if (esc=='u') {
                if (v.size()<4 || v.substr(0,4).find_first_not_of("0123456789abcdefABCDEF")!=View::npos)
                    return false;
                v.remove_prefix(4);
            } else if (View("\"\\/bfnrt").find(esc)==View::npos) return false;
        }
        return false;
    }
    bool number(double& dest,double divisor=1,bool nullable=false,bool floating=false) {
        spaces();
        if (nullable && v.starts_with("null")) { v.remove_prefix(4); dest=-1; return true; }
        auto start=v;
        uint64_t n;
        if (!decimal(v,n)) return false;
        if (!floating) { dest=double(n)/divisor; return true; }
        auto digits=[&]{
            if (v.empty() || !digit(v.front())) return false;
            do v.remove_prefix(1); while (!v.empty() && digit(v.front()));
            return true;
        };
        if (v.starts_with('.')) { v.remove_prefix(1); if (!digits()) return false; }
        if (v.starts_with('e') || v.starts_with('E')) {
            v.remove_prefix(1);
            if (v.starts_with('+') || v.starts_with('-')) v.remove_prefix(1);
            if (!digits()) return false;
        }
        size_t length=start.size()-v.size();
        if (length>32) return false;
        std::string token(start.substr(0,length));
        char* end=nullptr;
        dest=std::strtod(token.c_str(),&end);
        return end==token.c_str()+length && std::isfinite(dest) && dest>0 && dest<=1e9;
    }
    template<size_t N,class Handler>
    bool object(const View (&keys)[N],uint32_t& mask,Handler field) {
        static_assert(N<32);
        if (!take('{')) return false;
        do {
            View name;
            if (!quoted(name) || !take(':')) return false;
            size_t k=0;
            while (k<N && keys[k]!=name) ++k;
            if (k==N || (mask&(1u<<k)) || !field(k)) return false;
            mask|=1u<<k;
        } while (take(','));
        return take('}');
    }
    bool examples(unsigned& count) {
        if (!take('[')) return false;
        if (take(']')) return true;
        do {
            constexpr View keys[]={"offset_ns","duration_ns","sd_bytes","ram_bytes","shader_jobs"};
            uint32_t mask=0;
            double ignored;
            if (++count>64 || !object(keys,mask,[&](size_t){return number(ignored);}) || mask!=31)
                return false;
        } while (take(','));
        return take(']');
    }
    bool lookups(Report& r) {
        constexpr View keys[]={"functions","data","record_limit"};
        double counts[3]{};
        uint32_t mask=0;
        if (!object(keys,mask,[&](size_t i){return number(counts[i]);}) || mask!=7 ||
            counts[0]+counts[1]>counts[2] || counts[2]!=128) return false;
        r.missing=counts[0];
        return true;
    }
    bool parse(Report& r) {
        constexpr View keys[]={
            "version","profile","mode","memory_bytes","frame_intervals","mean_fps",
            "low_1pct_fps_estimate","spikes_over_50ms","spikes",
            "load_ns","shaders_prepared","preload_bytes",
            "session_ns","memory_samples","memory_scope","unresolved_dynamic_lookups",
            "frame_window_ns","game_sd_bytes","game_ram_bytes","game_shader_jobs",
            "frame_p95_ns_estimate","frame_p99_ns_estimate"
        };
        uint32_t mask=0;
        unsigned count=0;
        double frames=0,ignored;
        View text;
        if (!object(keys,mask,[&](size_t k) {
            switch (k) {
                case 0: case 1: case 2: return quoted(text);
                case 3: return number(r.peak,MiB,true);
                case 4: return number(frames);
                case 5: return number(r.mean,1,true,true);
                case 6: return number(r.low,1,true,true);
                case 7: return number(r.spikes);
                case 8: return examples(count);
                case 9: return number(r.load,1e9);
                case 10: return number(r.prepared);
                case 11: case 13: case 16: return number(ignored);
                case 12: return number(r.seconds,1e9,true);
                case 14: return quoted(text) && text=="sampled_process_peak";
                case 15: return lookups(r);
                case 17: return number(r.sd,MiB,true);
                case 18: return number(r.ram,MiB,true);
                case 19: return number(r.compiled,1,true);
                case 20: return number(r.p95,1e6,true);
                case 21: return number(r.p99,1e6,true);
                default: return false;
            }
        })) return false;
        spaces();
        // The pre-launch group is absent when closing during preparation.
        // Older reports have none of the last ten fields.
        constexpr uint32_t common=(1u<<9)-1,loaded=7u<<9,modern=1023u<<12;
        return v.empty() && (mask&common)==common &&
               (!(mask&loaded) || (mask&loaded)==loaded) &&
               (!(mask&modern) || (mask&modern)==modern) &&
               ((frames>0)==(r.mean>=0)) && ((frames>0)==(r.low>=0)) &&
               r.spikes<=frames && count==(std::min)(64.,r.spikes);
    }
};

struct Candidate {
    std::string name;
    int64_t modified{};
    uint64_t begin{},index{};
    size_t bytes{};
    bool newer(const Candidate& other) const {
        if (modified!=other.modified) return modified>other.modified;
        if (begin!=other.begin) return begin>other.begin;
        return index>other.index;
    }
    bool matches(View v) {
        if (!v.starts_with("metrics-")) return false;
        v.remove_prefix(8);
        if (!decimal(v,begin) || !v.starts_with('-')) return false;
        v.remove_prefix(1);
        return decimal(v,index) && index<10000 && v==".json";
    }
};
} // namespace detail

inline Report latest(const std::string& folder) {
    using namespace detail;
    const auto root=folder+"logs/";
    DIR* dir=opendir(root.c_str());
    if (!dir) return {};
    std::vector<Candidate> files;
    files.reserve(maxCandidates+1);
    while (auto entry=readdir(dir)) {
        Candidate c;
        if (!c.matches(entry->d_name)) continue;
        c.name=entry->d_name;
        struct stat st{};
        if (stat((root+c.name).c_str(),&st) || !S_ISREG(st.st_mode) ||
            st.st_size<=0 || uint64_t(st.st_size)>maxBytes) continue;
        c.modified=st.st_mtime;
        c.bytes=size_t(st.st_size);
        const auto pos=std::lower_bound(files.begin(),files.end(),c,
            [](const Candidate& a,const Candidate& b){return a.newer(b);});
        files.insert(pos,std::move(c));
        if (files.size()>maxCandidates) files.pop_back();
    }
    closedir(dir);
    for (const auto& c:files) {
        std::string data(c.bytes,'\0');
        auto* f=std::fopen((root+c.name).c_str(),"rb");
        if (!f) continue;
        bool complete=std::fread(data.data(),1,c.bytes,f)==c.bytes && std::fgetc(f)==EOF && !std::ferror(f);
        std::fclose(f);
        Report r;
        if (!complete || !Reader{data}.parse(r)) continue;
        r.file=c.name;
        return r;
    }
    return {};
}
} // namespace coffee_reports
