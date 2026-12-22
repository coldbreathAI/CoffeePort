// SPDX-License-Identifier: MPL-2.0
// Decaf gx2_cbpool.cpp / Cemu GX2_Event.cpp: the payload is two big-endian
// 32-bit words, low word first. This is a guest-supplied value, independent
// of the renderer's internal submission and retirement ticket sequence.
namespace gx2::user_stamp {
static bool valid(uint32_t dst, uint32_t event) {
    return event <= 2 && !(dst & 7) && resources::valid(dst, 8) &&
        (dst < mem::kHostStart || dst >= mem::kRuntimeEnd);
}

static void execute(const uint32_t* p, uint32_t n) {
    if (n != 5 || !valid(p[0], p[3])) return;
    if (p[3] == 2) render::guest_flush();
    if (p[3]) draw_done(false, true);
    const uint64_t words = uint64_t(__builtin_bswap32(p[1])) |
        (uint64_t(__builtin_bswap32(p[2])) << 32);
    __atomic_store_n(reinterpret_cast<uint64_t*>(mem::ptr(p[0])), words, __ATOMIC_RELEASE);
    // Publish the interrupt only after both words are visible. Never enter
    // guest code from a renderer thread.
    if (p[4] && !display::pending_pipe_events.push(p[3] != 0)) {
        static bool warned = false;
        if (!warned) LOG("[gx2] timestamp interrupt queue full");
        warned = true;
    }
}
} // namespace gx2::user_stamp

HLE(gx2, GX2SubmitUserTimeStamp) {
    // PPC SysV aligns the 64-bit second argument to the r5/r6 pair.
    const auto dst = arg(c, 0), event = arg(c, 4);
    if (!gx2::user_stamp::valid(dst, event)) return;
    gx2::emit(gx2::OP_USER_STAMP, {dst, arg(c, 3), arg(c, 2), event, arg(c, 5)});
}
