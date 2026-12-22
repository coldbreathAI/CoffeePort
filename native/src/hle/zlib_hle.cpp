// SPDX-License-Identifier: MPL-2.0
// Adapted from nsmbu-recomp d35573d (runtime/src/hle/zlib_hle.cpp).
// Guest z_stream is 56 bytes, big-endian with 32-bit pointers. Native state
// stays on the host. A guest pointer is never used as a host allocator.
#include "../runtime.h"
#include "coreinit_generic_range.inc"

#include <mutex>
#include <unordered_map>
#include <zlib.h>

#ifdef NEXO_GENERIC
extern "C" const unsigned nexo_code_end;
#endif

namespace {

enum class Mode { inflate, deflate };

struct Stream {
    z_stream z{};
    Mode mode = Mode::inflate;
    int close() {
        return mode == Mode::inflate ? inflateEnd(&z) : deflateEnd(&z);
    }
    ~Stream() { if (z.state) close(); }
};

// zlib stores a back-pointer to the original z_stream. Map nodes keep its
// address stable across rehashes and the lock covers each complete operation.
std::mutex g_mu;
std::unordered_map<uint32_t, Stream> g_streams;
constexpr uint32_t stream_size = 0x38;

bool valid(uint32_t address, uint32_t length) {
    if (!length) length = 1;
#ifdef NEXO_GENERIC
    if (address >= 0x10000 && uint64_t(address) + length <= nexo_code_end) return true;
#endif
    return cafe_sync::mapped(address, length);
}

Stream* lookup(uint32_t g, Mode mode) {
    auto it = g_streams.find(g);
    if (it == g_streams.end() || it->second.mode != mode || !ld32(g + 28)) return nullptr;
    return &it->second;
}

void status(const Stream& s, uint32_t g) {
    st32(g + 8, uint32_t(s.z.total_in));
    st32(g + 20, uint32_t(s.z.total_out));
    st32(g + 24, 0); // never expose a host message pointer
    st32(g + 44, uint32_t(s.z.data_type));
    st32(g + 48, uint32_t(s.z.adler));
}

int init(Cpu* c, Mode mode, bool extended) {
    const uint32_t g = arg(c, 0);
    const int v = mode == Mode::inflate ? (extended ? 2 : 1) : (extended ? 6 : 2);
    if (arg(c, v + 1) != stream_size || !valid(arg(c, v), 1) || ld8(arg(c, v)) != '1')
        return Z_VERSION_ERROR;
    if (!valid(g, stream_size)) return Z_STREAM_ERROR;
    std::lock_guard<std::mutex> lk(g_mu);
    g_streams.erase(g);
    Stream& s = g_streams[g];
    s.mode = mode;
    int rc;
    if (mode == Mode::inflate) {
        rc = extended ? inflateInit2(&s.z, int(arg(c, 1))) : inflateInit(&s.z);
    } else {
        rc = extended ? deflateInit2(&s.z, int(arg(c, 1)), int(arg(c, 2)), int(arg(c, 3)),
                                    int(arg(c, 4)), int(arg(c, 5)))
                      : deflateInit(&s.z, int(arg(c, 1)));
    }
    st32(g + 28, rc == Z_OK ? 1u : 0u);
    if (rc == Z_OK) status(s, g);
    else g_streams.erase(g);
    return rc;
}

int end(uint32_t g, Mode mode) {
    std::lock_guard<std::mutex> lk(g_mu);
    Stream* s = lookup(g, mode);
    if (!s) return Z_STREAM_ERROR;
    int rc = s->close();
    g_streams.erase(g);
    st32(g + 28, 0);
    return rc;
}

template<class Action>
int update(uint32_t g, Mode mode, Action action) {
    std::lock_guard<std::mutex> lk(g_mu);
    Stream* s = lookup(g, mode);
    if (!s) return Z_STREAM_ERROR;
    int rc = action(s->z);
    status(*s, g);
    return rc;
}

template<class Action>
int transfer(uint32_t g, Mode mode, Action action, bool input_only = false) {
    return update(g, mode, [&](z_stream& z) {
        uint32_t in = ld32(g), in_len = ld32(g + 4);
        uint32_t out = ld32(g + 12), out_len = ld32(g + 16);
        if ((in_len && !valid(in, in_len)) || (!input_only && !valid(out, out_len)))
            return Z_STREAM_ERROR;
        z.next_in = in ? mem::ptr(in) : nullptr;
        z.avail_in = in_len;
        z.next_out = input_only ? nullptr : mem::ptr(out);
        z.avail_out = input_only ? 0 : out_len;
        int rc = action(z);
        st32(g, in + (in_len - z.avail_in));
        st32(g + 4, z.avail_in);
        if (!input_only) {
            st32(g + 12, out + (out_len - z.avail_out));
            st32(g + 16, z.avail_out);
        }
        return rc;
    });
}

}

HLE(zlib125, inflateInit2_) { ret(c, init(c, Mode::inflate, true)); }
HLE(zlib125, inflate) {
    ret(c, transfer(arg(c, 0), Mode::inflate, [&](z_stream& z) { return inflate(&z, int(arg(c, 1))); }));
}
HLE(zlib125, inflateEnd) { ret(c, end(arg(c, 0), Mode::inflate)); }

#include "zlib_more.inc"
#ifdef NEXO_GENERIC
#include "lzma_records.inc"
#include "lzma_buffer.inc"
#include "lzma_stream.inc"
#endif
