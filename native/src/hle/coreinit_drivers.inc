// SPDX-License-Identifier: MPL-2.0
// Guest driver registration follows Decaf's coreinit_driver interface.
// Driver transfer buffers live only for this process and are never file saves.
namespace cafe_drivers {
constexpr uint32_t missing=0xbad70002, invalid=0xbad70003, full=0xbad70004, duplicate=0xbad70005;
constexpr size_t budget=1u<<20;
struct Driver {
    std::string name;
    uint32_t module, id, order, done;
    std::vector<uint8_t> data;
};
static std::mutex gate;
static std::vector<Driver> drivers;
static bool closing=false;
static bool callback_stack(Cpu* c) {
    uint32_t low=0, high=0;
    return threads::current_stack_bounds(c,low,high) && c->r[1]<=high &&
        uint64_t(low)+0x80<=c->r[1] && cafe_sync::mapped(c->r[1]-0x80,0x80);
}
static uint32_t add(Cpu* c) {
    const auto module=arg(c,0), order=arg(c,1), table=arg(c,2), id=arg(c,3);
    const auto self=arg(c,4), owner=arg(c,5), initialized=arg(c,6);
    if ((table&3) || !cafe_sync::mapped(table,20) || !callback_stack(c)) return invalid;
    for (auto out:{self,owner,initialized}) if (out && ((out&3) || !cafe_sync::mapped(out,4))) return invalid;
    const auto get_name=ld32(table), done=ld32(table+16);
    if (!get_name) return invalid;
    for (unsigned i=0;i<5;++i) {
        const auto fn=ld32(table+i*4);
        if (fn && ((fn&3) || !dispatch::lookup(fn))) return invalid;
    }
    // A name callback may make another registration. Never hold gate while
    // entering guest code or retain references into a caller-owned table.
    const auto p=guest_call(c,get_name,{id});
    std::string name;
    for (unsigned i=0;i<64;++i) {
        if (!cafe_sync::mapped(p,i+1)) return invalid;
        auto ch=ld8(p+i);
        if (!ch) break;
        if (ch>='A' && ch<='Z') ch+='a'-'A';
        name.push_back(char(ch));
    }
    if (name.empty() || name.size()>=64) return invalid;
    std::lock_guard<std::mutex> hold(gate);
    if (closing) return invalid;
    for (auto& driver:drivers) if (driver.id==id || driver.name==name) return duplicate;
    if (drivers.size()>=64) return full;
    drivers.push_back({std::move(name),module,id,order,done,{}});
    // The title runs as the foreground application (UPID 15). OS startup
    // completed before title entry, so the caller owns any late initialization.
    if (self) st32(self,15);
    if (owner) st32(owner,15);
    if (initialized) st32(initialized,1);
    return 0;
}
static uint32_t transfer(Cpu* c,bool store) {
    const auto id=arg(c,0), p=arg(c,1), size=arg(c,2);
    if (!size || !cafe_sync::mapped(p,size)) return invalid;
    std::lock_guard<std::mutex> hold(gate);
    auto it=std::find_if(drivers.begin(),drivers.end(),[&](const auto& d){ return d.id==id; });
    if (it==drivers.end()) return missing;
    if (store) {
        size_t used=0;
        for (auto& d:drivers) if (d.id!=id) used+=d.data.size();
        if (size>budget-used) return full;
        std::vector<uint8_t> copy(mem::ptr(p),mem::ptr(p)+size);
        it->data.swap(copy);
    } else {
        if (size>it->data.size()) return invalid;
        std::memcpy(mem::ptr(p),it->data.data(),size);
    }
    return 0;
}
static void finish(Cpu* c) {
    if (!callback_stack(c)) return;
    struct Pending { uint32_t id, order, fn; };
    std::vector<Pending> pending;
    {
        std::lock_guard<std::mutex> hold(gate);
        if (closing) return;
        closing=true;
        for (auto& d:drivers) if (d.done) pending.push_back({d.id,d.order,d.done});
    }
    std::stable_sort(pending.begin(),pending.end(),[](auto a,auto b){return a.order>b.order;});
    for (auto item:pending) {
        {
            std::lock_guard<std::mutex> hold(gate);
            if (std::none_of(drivers.begin(),drivers.end(),[&](auto& d){return d.id==item.id;})) continue;
        }
        if (dispatch::lookup(item.fn)) guest_call(c,item.fn,{item.id});
    }
}
}
HLE(coreinit, OSDriver_Register) { ret(c,cafe_drivers::add(c)); }
HLE(coreinit, OSDriver_CopyToSaveArea) { ret(c,cafe_drivers::transfer(c,true)); }
HLE(coreinit, OSDriver_CopyFromSaveArea) { ret(c,cafe_drivers::transfer(c,false)); }
HLE(coreinit, OSDriver_Deregister) {
    using namespace cafe_drivers;
    std::lock_guard<std::mutex> hold(gate);
    for (auto it=drivers.begin();it!=drivers.end();++it) {
        if (it->id!=arg(c,1) || it->module!=arg(c,0)) continue;
        drivers.erase(it);
        return ret(c,0);
    }
    ret(c,missing);
}
