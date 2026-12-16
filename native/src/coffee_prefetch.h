// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "coffee_files.h"
#include <atomic>
#include <array>
#include <utility>
namespace coffee_prefetch {
// Only overlap a bounded, previously verified working set with shader preparation.
// Cold inventory checks stay on the original path. No access to guest state or GPU.
inline bool eligible(const coffee_files::Plan& p,size_t unused,bool requested){
    return requested && !p.cold && p.count && p.ram && p.ram<=128*coffee_files::MiB &&
        p.ram<=coffee_files::ram_budget(unused) && unused>=p.ram+size_t(2560)*coffee_files::MiB;
}
struct Job {
    std::atomic<bool> stop{false},complete{false};
    std::atomic<size_t> index{0};
    std::atomic<uint64_t> bytes{0};
    std::array<std::pair<size_t,bool>,8> issues{};
    size_t errors=0;
    coffee_files::Cache staged;
    coffee_files::Result result{};
    template<class Hash> void run(const coffee_files::Plan& p,const std::string& root){
        auto report=[this](const std::string&,uint64_t total,size_t i,const auto&){
            bytes.store(total,std::memory_order_relaxed);
            index.store(i,std::memory_order_release);
            return !stop.load(std::memory_order_relaxed);
        };
        auto problem=[this](size_t i,const std::string&,bool missing){
            if(errors<issues.size())issues[errors++]={i,missing};
        };
        result=coffee_files::load<Hash>(p,root,staged,report,problem);
        complete.store(true,std::memory_order_release);
    }
    // Called after the worker has exited. Every staged entry has passed its SHA check.
    bool publish(coffee_files::Cache& out,size_t unused){
        if(!complete.load(std::memory_order_acquire))return false;
        if(!stop.load()&&!result.skipped&&unused>=size_t(2048)*coffee_files::MiB){
            out=std::move(staged);
            return true;
        }
        staged=coffee_files::Cache{};
        return false;
    }
};
}
