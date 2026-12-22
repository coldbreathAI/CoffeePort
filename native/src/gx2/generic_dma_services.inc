// DMAE runs independently of display-list recording. Queue the coherency
// notification on the renderer, never commands that repeat a CPU transfer.
namespace gx2::dma {
static std::atomic<uint32_t> timeout{gx2::display::default_timeout_ms};
static void publish_writes() {
    if (queue().request_flush()) {
        emit_host(OP_DMA_DIRTY, {0});
        if (g_render_thread) publish_staged();
    }
}

static uint64_t submit(Command cmd) {
    const uint64_t stamp = queue().submit(cmd, timebase::guest_now());
    if (!stamp) LOG("[dmae] transfer queue full, waiting for a semaphore");
    publish_writes();
    return stamp;
}

static uint64_t transfer(Cpu* c, Kind kind) {
    const uint32_t dst = arg(c, 0), src = arg(c, 1), count = arg(c, 2);
    const uint32_t swap = kind == Kind::Copy ? arg(c, 3) : 0;
    const uint32_t bytes = count * 4u;
    if (count > UINT32_MAX / 4 || swap > 3 || (swap == 3 && (count & 1)) ||
        (bytes && (!resources::valid(dst, bytes) || (kind == Kind::Copy && !resources::valid(src, bytes))))) {
        LOG("[dmae] invalid transfer dst=%08X words=%u swap=%u", dst, count, swap);
        return 0;
    }
    return submit({kind, dst, src, bytes, swap});
}
} // namespace gx2::dma

HLE(dmae, DMAECopyMem) { ret64(c, dma::transfer(c, dma::Kind::Copy)); }
HLE(dmae, DMAEFillMem) { ret64(c, dma::transfer(c, dma::Kind::Fill)); }
// The runtime DMA engine addresses guest RAM directly. Never interpret a
// physical address outside those ranges as a host pointer.
HLE(dmae, DMAEFillMemPhys) { ret64(c, dma::transfer(c, dma::Kind::Fill)); }
HLE(dmae, DMAESetTimeout) { dma::timeout.store(arg(c, 0), std::memory_order_relaxed); }
HLE(dmae, DMAEGetTimeout) { ret(c, dma::timeout.load(std::memory_order_relaxed)); }
HLE(dmae, DMAESemaphore) {
    const uint32_t addr = arg(c, 0), action = arg(c, 1);
    if (!dma::semaphore_valid(addr, action)) {
        LOG("[dmae] invalid semaphore address=%08X action=%u", addr, action);
        return;
    }
    dma::submit({action ? dma::Kind::Signal : dma::Kind::Wait, addr});
}
HLE(dmae, DMAEGetLastSubmittedTimeStamp) { ret64(c, dma::queue().submitted()); }
HLE(dmae, DMAEGetRetiredTimeStamp) {
    ret64(c, dma::queue().retired());
    dma::publish_writes();
}
HLE(dmae, DMAEWaitDone) {
    const uint64_t stamp = arg64(c, 3);
    bool ok = dma::queue().retired() >= stamp;
    if (!ok) {
        if (g_render_thread) publish_staged();
        BlockingScope scope;
        ok = dma::queue().wait_done(stamp, dma::timeout.load(std::memory_order_relaxed));
        if (!ok) LOG("[dmae] unavailable or timed out timestamp=%llu", (unsigned long long)stamp);
    }
    dma::publish_writes();
    ret(c, ok);
}
HLE(gx2, GX2SetSemaphore) {
    const uint32_t addr = arg(c, 0), action = arg(c, 1);
    if (!dma::semaphore_valid(addr, action)) {
        LOG("[gx2] invalid semaphore address=%08X action=%u", addr, action);
        return;
    }
    emit(OP_SEMAPHORE, {addr, action});
    if (g_render_thread && !recording_display_list()) publish_staged();
}
