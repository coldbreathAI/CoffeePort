// Fast path for the verified, read-only course-select CSV scans in the EUR v0 profile.
// Called at the loop header, after the first character was checked by guest code.
#pragma once
#include <stdint.h>
#include <string.h>

static inline void nexo_csv_skip(Cpu* c, unsigned length, unsigned cursor, unsigned bound) {
    const uint32_t start = c->r[cursor];
    const uint32_t cap = 0x40000u;
    if (c->r[length] != 0 || c->r[bound] != cap ||
        start < 0x10000000u || start >= 0x50000000u - cap)
        return;

    // The guest reads at most cap bytes *after* start. Keep its scalar path for
    // missing terminators and leave its last load and CR writes in place.
    const uint8_t* first = ppc_ptr(start + 1);
    const uint8_t* end = (const uint8_t*)memchr(first, 0, cap);
    if (!end) return;
    const uint32_t skip = (uint32_t)(end - first);
    c->r[cursor] = start + skip;
    c->r[length] = skip;
}
