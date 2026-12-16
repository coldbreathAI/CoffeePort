#include "coffee_files.h"
#include <cassert>
#include <fstream>
#include <iterator>

// A fixture digest to test the streaming contract. Production uses libounce SHA-256.
struct Hash {
    uint8_t sum=0;
    void update(const uint8_t* p,size_t n) { while(n--) sum+=*p++; }
    bool matches(const uint8_t* sha) const { return sum==*sha; }
};
int main(){
    using namespace coffee_files;
    std::ifstream in("coffee.files",std::ios::binary);
    std::vector<uint8_t> v((std::istreambuf_iterator<char>(in)),{});
    assert(!v.empty());
    Plan a;
    assert(!parse(a,v.data(),v.size()-1,true,MaxRam));
    assert(!valid("content/../save/test") && !valid("sdmc:/game/content/test"));
    Plan fits;
    assert(parse(fits,v.data(),v.size(),true,MaxRam));
    assert(fits.ram==5+1024*1024+1);
    assert(parse(a,v.data(),v.size(),true,MaxSmall));
    assert(a.count==4 && a.ram==5);
    auto bad=[](size_t,const std::string&,bool){ assert(false); };
    uint64_t previous=0;
    auto tick=[&](const std::string&,uint64_t done,size_t n,const Plan& plan) {
        assert(done>=previous && done<plan.work && n<plan.count);
        previous=done;
        return true;
    };
    Cache cache;
    auto r=load<Hash>(a,"game",cache,tick,bad);
    assert(r.finished==4 && !r.errors && !r.skipped && r.bytes==a.bytes);
    assert(cache.used==5 && cache.files.size()==1);
    auto file=cache.find("game/content/tiny.dat");
    assert(file && !cache.find("game/code/game.rpx") && !cache.find("game/content/movie.bin"));
    uint8_t dst[6]={};
    assert(file->read(dst,0,6)==5 && dst[0]==1 && dst[1]==0 && dst[4]==4);
    assert(file->read(dst,3,6)==2 && dst[0]==3 && dst[1]==4);
    assert(!file->read(dst,5,1) && !file->read(dst,UINT64_MAX,6));

    Plan warm;
    assert(parse(warm,v.data(),v.size(),false,MaxSmall) && warm.count==1 && warm.work==5);
    Cache c;
    previous=0;
    auto result=load<Hash>(warm,"game",c,tick,bad);
    assert(result.finished==1 && !result.skipped && result.bytes==5);
    // The guest already has its code. Only content competes for the preload budget.
    assert(!ram_budget(2048*MiB));
    assert(ram_budget(2072*MiB)==24*MiB);
    assert(ram_budget(4096ull*MiB)==1024*MiB);
    assert(ram_budget(8192ull*MiB)==MaxRam);
    constexpr size_t large=MiB+1;
    Usage history;
    Plan all;
    assert(parse(all,v.data(),v.size(),false,large+5,&history,"game","usage.bin"));
    assert(all.count==2 && all.ram==large+5 && !history.learned);
    assert(!history.lookup("game/code/game.rpx") && !history.lookup("save/tiny.dat"));
    auto* movie=history.lookup("game/content/movie.bin");
    assert(movie);
    history.note(movie,16,false);
    assert(!history.save("usage.bin"));
    history.note(movie,large-16,false);
    history.note(history.lookup("game/content/tiny.dat"),1,true);
    assert(history.hits==1 && history.disk==large && history.save("usage.bin"));
    Usage next;
    Plan selected;
    assert(parse(selected,v.data(),v.size(),false,large,&next,"game","usage.bin"));
    assert(next.learned && selected.count==1 && selected.ram==large);
    Cache hot;
    previous=0;
    auto loaded=load<Hash>(selected,"game",hot,tick,bad);
    assert(!loaded.errors && hot.used==large && hot.find("game/content/movie.bin"));
    // A changed game inventory, a truncated hint file and an unavailable heap
    // must not select stale files or bypass the integrity check.
    v.at(16)^=1;
    assert(parse(selected,v.data(),v.size(),false,large,&next,"game","usage.bin"));
    assert(!next.learned && selected.ram==5);
    v.at(16)^=1;
    std::ofstream("usage.bin",std::ios::binary).write("CFU1",4);
    assert(parse(selected,v.data(),v.size(),false,0,&next,"game","usage.bin"));
    assert(!next.learned && !selected.ram && !selected.count);
    Plan low;
    assert(parse(low,v.data(),v.size(),true,0) && !low.ram);
    Cache off;
    auto cancel=[](const std::string&,uint64_t done,size_t,const Plan&){return done<Chunk;};
    auto partial=load<Hash>(low,"game",off,cancel,bad);
    assert(partial.skipped && partial.finished<4 && !off.used && partial.bytes<a.bytes);
    // Changed length and changed content are both rejected. Neither is cached.
    std::ofstream("game/content/tiny.dat",std::ios::binary).write("wrong",5);
    std::ofstream("game/content/movie.bin",std::ios::binary).write("x",1);
    std::remove("game/code/game.rpx");
    previous=0;
    size_t errors=0,absent=0;
    auto issue=[&](size_t,const std::string&,bool missing){ errors++;absent+=missing; };
    Cache retry;
    r=load<Hash>(a,"game",retry,tick,issue);
    assert(r.errors==3 && r.finished==4 && errors==3 && absent==1 && !retry.used);
}
