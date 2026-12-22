// Render-stream operations. Only the consumer may touch renderer cache state.
namespace dma {
static void invalidate_writes() {
    for (auto r : queue().take_dirty()) {
        while (r.size) {
            const uint32_t step = std::min(r.size, 0x08000000u);
            render::invalidate(7, r.addr, step);
            r.addr += step;
            r.size -= step;
        }
    }
}

static void wait_for_signal(uint32_t addr) {
    if (!queue().gpu_wait(addr, display::wait_budget_ms()))
        LOG("[gx2] semaphore wait timed out address=%08X", addr);
    invalidate_writes();
}

// In single-threaded renderer diagnostics, defer an unready wait to the
// next GPU operation so the issuing guest can submit the matching DMA.
static uint32_t inline_wait = 0;
static void execute_semaphore(uint32_t addr, uint32_t action) {
    if (!semaphore_valid(addr, action)) return; // validate again on list replay
    if (action) {
        draw_done(false, true); // publish earlier GPU writes before releasing DMA
        queue().gpu_signal(addr);
    } else if (!queue().gpu_wait(addr, 0)) {
        render::guest_flush();
        if (g_render_thread) wait_for_signal(addr);
        else inline_wait = addr;
        return;
    }
    invalidate_writes();
}

static void before_inline_command(Op op) {
    if (!inline_wait || op == OP_DMA_DIRTY) return;
    const uint32_t addr = inline_wait;
    inline_wait = 0;
    wait_for_signal(addr);
}
} // namespace dma
