// Included in execute_op. Runs in stream order, including display-list replay.
case OP_CONDITIONAL:
    predicate::execute(p, n);
    break;
case OP_USER_STAMP:
    user_stamp::execute(p, n);
    break;
case OP_DRAW_STREAM:
    if (predicate::draw_enabled) {
        const uint32_t count = streamout::draw_count(p, n, apply_regs);
        if (count) {
            render::draw(g_regs, p[0], count, 0, 0, 0, 1);
            capture_exports(p[0], count, 0, 1);
        }
    }
    break;
case OP_STREAM_CONTEXT:
    streamout::execute(p, n, g_regs, apply_regs);
    break;
case OP_SEMAPHORE: {
    if (n == 2) dma::execute_semaphore(p[0], p[1]);
    break;
}
case OP_DMA_DIRTY: {
    dma::invalidate_writes();
    break;
}
case OP_DRAW_IMMEDIATE: {
    if (!predicate::draw_enabled) break;
    if (n <= 5 || n - 5 > extra::max_inline / 4) break;
    const uint32_t width = p[2] == 0 || p[2] == 4 ? 2 : p[2] == 1 || p[2] == 9 ? 4 : 0;
    if (!width || uint64_t(p[1]) * width > (n - 5) * 4) break;
    // The Deko backend consumes the indices during draw and caches by guest
    // address. Invalidate this scratch slot every time it is recycled.
    static uint32_t scratch = mem::host_alloc(extra::max_inline, 256);
    memcpy(mem::ptr(scratch), p + 5, (n - 5) * 4);
    render::invalidate(1, scratch, (n - 5) * 4);
    render::draw(g_regs, p[0], p[1], p[2], scratch, p[3], p[4]);
    // Immediate indices are renderer-owned scratch, not a guest buffer.
    // Do not hand its address to the guest stream exporter.
    break;
}
case OP_COPY_REGION: {
    if (n != 2 * (kSurfaceWords + 2) + 6) break;
    const uint32_t src = unpack_struct(p, kSurfaceWords, 0);
    const auto* q = p + kSurfaceWords;
    const uint32_t dst = unpack_struct(q + 2, kSurfaceWords, 1);
    const auto* r = q + 2 + kSurfaceWords;
#ifdef __SWITCH__
    extra::copy_region(src, q[0], q[1], dst, r[0], r[1], {r[2], r[3], r[4], r[5], r[6], r[7]});
#else
    (void)src; (void)dst; (void)r;
    static bool warned = false;
    if (!warned) { LOG("[gx2] partial blit needs the Deko renderer"); warned = true; }
#endif
    break;
}
case OP_QUERY_MARK: {
    if (n != 3 || !resources::valid(p[0], 64) || (p[0] & 7) || p[1] > 3 || p[2] > 2) break;
#ifdef __SWITCH__
    extra::query_mark(p[0], p[1], p[2] == 1, p[2] == 2);
#else
    // A headless test backend does not rasterize any samples.
    if (p[2] != 1) extra::clear_query(mem::ptr(p[0]));
    const auto words = (p[1] & 1) ? 2u : 1u;
    auto* first = mem::ptr(p[0]) + (p[2] == 1 ? words * 8 : 0);
    for (unsigned i = 0; i < words; ++i) extra::publish(first + i * 8, 0);
#endif
    break;
}
case OP_QUERY_READ: {
#ifdef __SWITCH__
    extra::query_collect(true);
#endif
    break;
}
case OP_GPU_FENCE: {
    if (n != 4 || (p[0] & 3) || !resources::valid(p[0], 4)) break;
    // The producer can update this word only once it has queued the next
    // frame. Blocking a synchronous producer here would deadlock that frame.
    auto ready = [&] {
        auto word = __atomic_load_n(reinterpret_cast<const uint32_t*>(mem::ptr(p[0])), __ATOMIC_ACQUIRE);
        return extra::compare(__builtin_bswap32(word), p[1], p[2], p[3]);
    };
    if (ready()) break;
    render::guest_flush();
    if (!g_render_thread) break;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(display::wait_budget_ms());
    while (!ready()) {
        if (display::stop_waiting()) break;
        {
            std::lock_guard<std::mutex> guard(g_q_mutex);
            // The producer is waiting for us to consume this very queue.
            if (g_fence_issued > g_fence_done) break;
        }
        if (std::chrono::steady_clock::now() >= end) {
            display::misc[0] = 1;
            LOG("[gx2] GPU fence timed out at %08X mask=%08X op=%u reference=%08X", p[0], p[1], p[2], p[3]);
            break;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(80));
    }
    break;
}
