// Pre-game only. The first draw of the guest starts with its normal frame count.
namespace boot {
extern "C" {
extern const uint8_t coffee_files_start[];
extern const uint8_t coffee_files_end[];
}
::PadState controller{};
bool spanish=false, skip=false;
uint64_t lastPaint=0, shaderWork=0;
constexpr uint64_t PerShader=512u<<10;
coffee_files::Plan plan;
const char* tr(const char* en,const char* es) { return spanish?es:en; }

struct Hash {
    Sha256Context sha;
    Hash() { sha256ContextCreate(&sha); }
    void update(const uint8_t* p,size_t n) { sha256ContextUpdate(&sha,p,n); }
    bool matches(const uint8_t* expected) {
        uint8_t out[32];
        sha256ContextGetHash(&sha,out);
        return !std::memcmp(expected,out,32);
    }
};

void buttons() {
    if (!appletMainLoop()) {
        log_flush();
        std::fprintf(stderr, "[exit] reason=applet-stop phase=boot host_code=0\n");
        std::fflush(stderr);
        coffee_metrics::finish();
        std::_Exit(0);
    }
    padUpdate(&controller);
    if (padGetButtonsDown(&controller)&HidNpadButton_B) {
#ifdef NEXO_GENERIC
        if (!skip) {
            LOG("[boot] preparation skip requested by input");
            log_flush();
        }
#endif
        skip=true;
    }
}

constexpr const char* kStamp="coffee-inventory.bin";
constexpr const char* kUsage="coffee-usage.bin";
void finish_usage() {
    static std::atomic_flag saved=ATOMIC_FLAG_INIT;
    if (!saved.test_and_set() && coffee_files::usage.save(kUsage))
        LOG("[preload] saved usage for next launch");
}
bool known(const uint8_t* id) {
    FILE* file=std::fopen(kStamp,"rb");
    if (!file) return false;
    uint8_t record[36];
    bool good=std::fread(record,1,sizeof record,file)==sizeof record &&
        !std::memcmp(record,"CFI1",4) && !std::memcmp(record+4,id,32);
    std::fclose(file);
    return good;
}

void remember(const uint8_t* id) {
    const char* temp="coffee-inventory.bin.tmp";
    FILE* f=std::fopen(temp,"wb");
    if (!f) return;
    bool ok=std::fwrite("CFI1",1,4,f)==4 && std::fwrite(id,1,32,f)==32;
    if (std::fclose(f)) ok=false;
    if (ok) {
        std::remove(kStamp);
        if (!std::rename(temp,kStamp)) return;
    }
    std::remove(temp);
}

size_t available_heap(){
    const auto end=uintptr_t(fake_heap_end),top=uintptr_t(sbrk(0));
    return top && top<end ? end-top : 0;
}

void start() {
    padInitializeDefault(&controller);
    padUpdate(&controller);
    u64 code=0;
    SetLanguage lang{};
    if (R_SUCCEEDED(setInitialize())) {
        if (R_SUCCEEDED(setGetSystemLanguage(&code)) && R_SUCCEEDED(setMakeLanguage(code,&lang)))
            spanish=lang==SetLanguage_ES || lang==SetLanguage_ES419;
        setExit();
    }
    const size_t n=uintptr_t(coffee_files_end)-uintptr_t(coffee_files_start);
    if (n<48 || n>coffee_files::MaxIndex) { LOG("[files] no embedded inventory"); return; }
    Hash hash;
    hash.update(coffee_files_start,16);
    hash.update(coffee_files_start+48,n-48);
    const bool maximum=coffee_launch::maximum(coffee_launch::cfg);
    size_t budget=maximum?coffee_files::maximum_budget(available_heap()):coffee_files::ram_budget(available_heap());
    bool cold=(padGetButtons(&controller)&HidNpadButton_X) || !known(coffee_files_start+16);
    budget=coffee_launch::limit(budget);
    if(coffee_launch::cfg.prefetch)budget=std::min(budget,size_t(128)*coffee_files::MiB);
    cold=cold||coffee_launch::cfg.mode==4;
    if (!hash.matches(coffee_files_start+16) ||
        !coffee_files::parse(plan,coffee_files_start,n,cold,budget,&coffee_files::usage,config::game_dir,kUsage,maximum))
        LOG("[files] invalid inventory ignored");
    else {
        std::atexit(finish_usage);
        LOG("[preload] budget=%zu selected=%zu previous=%d",budget,plan.ram,int(coffee_files::usage.learned));
    }
}

bool due(bool force=false) {
    if (!force && lastPaint && now_ns()-lastPaint<66'000'000ull) return false;
    buttons();
    return !skip;
}

void paint(uint32_t units,const std::string& line) {
    // One white bar on black. Same proportions at every output resolution.
    check_queue("preparing graphics",0);
    int slot=dkQueueAcquireImage(R.queue,g_swapchain);
    if (slot<0 || slot>=int(kSwapImages)) fatal("[prep] swapchain unavailable");
    frame_begin(0);
    DkImageView view;
    dkImageViewDefaults(&view,&g_swapImages[slot]);
    const DkImageView* views[]={&view};
    dkCmdBufBindRenderTargets(R.cmd,views,1,nullptr);
    auto fill=[](uint32_t x,uint32_t y,uint32_t w,uint32_t h,float luma) {
        if (!w || !h) return;
        set_view(x,y,w,h);
        dkCmdBufClearColorFloat(R.cmd,0,DkColorMask_RGBA,luma,luma,luma,1.f);
    };
    const uint32_t width=g_winW*5/8,height=std::max(2u,uint32_t(g_winH*32/720));
    const uint32_t left=(g_winW-width)/2,top=(g_winH-height)/2;
    fill(0,0,g_winW,g_winH,0.f);
    fill(left,top,width,height,.2f);
    fill(left,top,uint32_t(uint64_t(width)*std::min(10000u,units)/10000),height,.9f);
    if (!line.empty()) {
        constexpr float ink[]={.72f,.72f,.72f,1.f},black[]={0,0,0,1};
        int size=std::max(1,int(std::min(g_winW/384,g_winH/216)));
        int pixels=(int(line.size())*4+1)*size;
        draw_text(std::max(0,(int(g_winW)-pixels)/2),int(top+height)+size*5,size,{line},ink,black);
    }
    frame_end();
    stream_copies_finish();
    dkQueueSubmitCommands(R.queue,dkCmdBufFinishList(R.cmd));
    dkQueuePresentImage(R.queue,g_swapchain,slot);
    dkQueueWaitIdle(R.queue);
    lastPaint=now_ns();
}

void cache_progress(size_t done,size_t total) {
    if (!due()) return;
    const auto n=std::max<size_t>(1,total);
    paint(uint32_t(std::min(done,n)*500/n),tr("SHADER CACHE","CACHE DE SHADERS"));
}

uint32_t fraction(uint64_t done) {
    // Cache, then shader jobs and streamed bytes. No artificial timers.
    const uint64_t total=shaderWork+plan.work;
    if (!total) return 10000;
    return 500u+uint32_t(9500.0*(double(std::min(done,total))/double(total)));
}

bool poll(const ShaderPrep& p) {
    shaderWork=PerShader*p.total;
    if (due(p.prompt || p.done==p.total))
        paint(fraction(PerShader*p.done),"SHADERS   "+std::to_string(p.done)+" / "+std::to_string(p.total));
    return !skip;
}

coffee_prefetch::Job prefetch;
Thread reader{};
bool overlap=false;
uint64_t readerStart=0;
void start_prefetch(){
    if(skip||!coffee_prefetch::eligible(plan,available_heap(),coffee_launch::cfg.prefetch!=0))return;
    readerStart=now_ns();
    auto task=[](void*){prefetch.run<Hash>(plan,config::game_dir);};
    auto rc=threadCreate(&reader,task,nullptr,nullptr,0x20000,0x30,-2);
    if(R_SUCCEEDED(rc)){
        rc=threadStart(&reader);
        if(R_SUCCEEDED(rc))overlap=true;
        else threadClose(&reader);
    }
    LOG("[preload] file overlap active=%d rc=0x%x",int(overlap),unsigned(rc));
}

void files() {
    uint64_t start=now_ns();
    auto tick=[](const std::string& path,uint64_t done,size_t index,const coffee_files::Plan& work) {
        if (due(!done)) {
            std::string label=path.substr(path.rfind('/')+1);
            if (label.size()>40) label="..."+label.substr(label.size()-37);
            for (char& c:label) {
                if (c>='a' && c<='z') c-=32;
                if (c=='_' || c<32 || c>126) c=' ';
            }
            paint(fraction(shaderWork+done),std::to_string(index+1)+" / "+std::to_string(work.count)+"   "+label);
        }
        return !skip;
    };
    size_t errors=0;
    auto bad=[&](size_t i,const std::string&,bool missing) {
        if (++errors<=8) LOG("[files] entry %zu %s",i,missing?"unreadable":"changed or incomplete");
    };
    coffee_files::Result result;
    if(overlap){
        start=readerStart;
        while(!prefetch.complete.load(std::memory_order_acquire)){
            const size_t i=prefetch.index.load(std::memory_order_acquire);
            if(!skip&&i<plan.list.size())tick(plan.list[i].name,prefetch.bytes.load(),i,plan);
            if(skip)prefetch.stop.store(true,std::memory_order_relaxed);
            svcSleepThread(4'000'000);
        }
        threadWaitForExit(&reader);
        threadClose(&reader);
        overlap=false;
        if(skip)prefetch.stop.store(true);
        const bool kept=prefetch.publish(coffee_files::cache,available_heap());
        result=prefetch.result;
        if(skip)result.skipped=true;
        for(size_t i=0;i<prefetch.errors;++i)bad(prefetch.issues[i].first,{},prefetch.issues[i].second);
        LOG("[preload] file overlap finished published=%d",int(kept));
    }else if(!skip){
        // Shader preparation can grow the heap after inventory selection.
        const auto heap=available_heap();
        const bool maximum=coffee_launch::maximum(coffee_launch::cfg);
        const auto budget=maximum?coffee_files::maximum_budget(heap):coffee_files::ram_budget(heap);
        const auto proposed=plan.ram;
        coffee_files::reserve(plan,coffee_files::cache,budget,std::malloc);
        if(maximum || proposed!=plan.ram)
            LOG("[preload] heap=%zu after_shaders=%zu requested=%zu reserved=%zu",heap,budget,proposed,plan.ram);
        result=coffee_files::load<Hash>(plan,config::game_dir,coffee_files::cache,tick,bad);
        if(result.skipped || (coffee_files::cache.data && available_heap()<size_t(2048)*coffee_files::MiB))
            coffee_files::cache=coffee_files::Cache{};
    }else result.skipped=true;
    if (!result.skipped && plan.count && result.finished==plan.count) {
        if (!result.errors && plan.cold) remember(plan.id);
        else if (result.errors) std::remove(kStamp);
        if (due(true)) paint(10000,std::to_string(result.finished)+" / "+std::to_string(plan.count)+
                (result.errors?tr("   CHECK FILES","   REVISAR ARCHIVOS"):""));
    }
    LOG("[files] mode=%s read=%zu planned=%zu bytes=%llu kept=%zu ram=%zu errors=%zu skipped=%d elapsed_ms=%.0f",
        plan.cold?"full":"warm",result.finished,plan.count,(unsigned long long)result.bytes,
        coffee_files::cache.files.size(),coffee_files::cache.used,result.errors,int(result.skipped),
        double(now_ns()-start)/1e6);
    log_flush();
    plan=coffee_files::Plan{};
}

void release() {
    const uint64_t start=now_ns();
    while ((padGetButtons(&controller)&(HidNpadButton_B|HidNpadButton_X)) &&
            now_ns()-start<500'000'000ull) {
        svcSleepThread(10'000'000);
        buttons();
    }
}
} // namespace boot
