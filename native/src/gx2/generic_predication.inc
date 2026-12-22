// SPDX-License-Identifier: MPL-2.0
// Decaf gx2_query.h and Cemu GX2_Query.cpp. Evaluate the query when the
// renderer reaches the command, including when a display list is replayed.
namespace gx2::predicate {
// Only accessed in the serialized renderer command stream.
static bool draw_enabled = true;

// Latte SET_PREDICATION: ZPASS selects visible pixels, PRIMCOUNT selects
// no overflow. The inverted case draws on zero samples or overflow.
// See Mesa si_query.c (PREDICATION_OP_PRIMCOUNT) and Cemu GX2_Query.cpp.
static bool result(uint32_t type, uint8_t* data, bool& visible) {
    uint64_t generated = 0, written = 0;
    if (type & 1) {
        if (!extra::primitives(data, generated, written)) return false;
        visible = generated == written;
    } else {
        if (!extra::samples(data, generated)) return false;
        visible = generated != 0;
    }
    return true;
}

static void execute(const uint32_t* p, uint32_t n) {
    draw_enabled = true;
    if (n != 4 || p[0] > 3 || (p[1] & 7) || !resources::valid(p[1], 64)) return;
    auto* data = mem::ptr(p[1]);
    bool visible = false;
    if (!result(p[0], data, visible)) {
#ifdef __SWITCH__
        extra::query_collect(!p[2]);
#endif
        // An unavailable no-wait report must not cull visible geometry.
        if (!result(p[0], data, visible)) return;
    }
    draw_enabled = visible == bool(p[3]);
}
} // namespace gx2::predicate

HLE(gx2, GX2QueryBeginConditionalRender) {
    gx2::emit(gx2::OP_CONDITIONAL, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3)});
}
HLE(gx2, GX2QueryEndConditionalRender) { gx2::emit(gx2::OP_CONDITIONAL, {}); }
