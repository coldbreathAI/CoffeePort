// SPDX-License-Identifier: MPL-2.0
// Cafe's 32-bit zlib 1.2.5 interface. The standard library handles the
// compressed bitstream. Only the public fields are visible to the guest.
namespace {

int buffer_call(Cpu* c, Mode mode, int level = Z_DEFAULT_COMPRESSION) {
    uint32_t dst = arg(c, 0), size = arg(c, 1), src = arg(c, 2), len = arg(c, 3);
    if (!valid(size, 4) || (len && !valid(src, len))) return Z_STREAM_ERROR;
    uLongf capacity = ld32(size);
    if (!valid(dst, uint32_t(capacity))) return Z_STREAM_ERROR;
    const Bytef* data = src ? mem::ptr(src) : nullptr;
    int rc = mode == Mode::inflate
        ? uncompress(mem::ptr(dst), &capacity, data, len)
        : compress2(mem::ptr(dst), &capacity, data, len, level);
    // 1.2.5 leaves destLen untouched on error, unlike recent versions.
    if (rc == Z_OK) st32(size, uint32_t(capacity));
    return rc;
}

int set_dictionary(Cpu* c, Mode mode) {
    uint32_t addr = arg(c, 1), len = arg(c, 2);
    if (!valid(addr, len)) return Z_STREAM_ERROR;
    return update(arg(c, 0), mode, [&](z_stream& z) {
        return mode == Mode::inflate ? inflateSetDictionary(&z, mem::ptr(addr), len)
                                     : deflateSetDictionary(&z, mem::ptr(addr), len);
    });
}

int copy_stream(uint32_t dst, uint32_t src, Mode mode) {
    if (!valid(dst, stream_size) || (dst < uint64_t(src) + stream_size &&
        src < uint64_t(dst) + stream_size)) return Z_STREAM_ERROR;
    std::lock_guard<std::mutex> lk(g_mu);
    Stream* from = lookup(src, mode);
    if (!from) return Z_STREAM_ERROR;
    g_streams.erase(dst);
    Stream& to = g_streams[dst];
    to.mode = mode;
    int rc = mode == Mode::inflate ? inflateCopy(&to.z, &from->z)
                                   : deflateCopy(&to.z, &from->z);
    if (rc == Z_OK) {
        std::memcpy(mem::ptr(dst), mem::ptr(src), stream_size);
    } else {
        // deflateCopy can leave a shallow copy on allocation failure.
        to.z.state = nullptr;
        g_streams.erase(dst);
        st32(dst + 28, 0);
    }
    return rc;
}

uint32_t checksum(Cpu* c, bool crc) {
    uint32_t seed = arg(c, 0), addr = arg(c, 1), len = arg(c, 2);
    if (addr && !valid(addr, len)) return Z_STREAM_ERROR;
    const Bytef* data = addr ? mem::ptr(addr) : nullptr;
    return uint32_t(crc ? crc32(seed, data, len) : adler32(seed, data, len));
}

}

HLE(zlib125, compress) { ret(c, buffer_call(c, Mode::deflate)); }
HLE(zlib125, compress2) { ret(c, buffer_call(c, Mode::deflate, int(arg(c, 4)))); }
HLE(zlib125, uncompress) { ret(c, buffer_call(c, Mode::inflate)); }
HLE(zlib125, compressBound) { ret(c, uint32_t(compressBound(arg(c, 0)))); }
HLE(zlib125, crc32) { ret(c, checksum(c, true)); }
HLE(zlib125, adler32) { ret(c, checksum(c, false)); }
HLE(zlib125, crc32_combine) { ret(c, uint32_t(crc32_combine(arg(c, 0), arg(c, 1), int32_t(arg(c, 2))))); }
HLE(zlib125, adler32_combine) { ret(c, uint32_t(adler32_combine(arg(c, 0), arg(c, 1), int32_t(arg(c, 2))))); }
HLE(zlib125, zlibCompileFlags) {
    // uInt, uLong, pointer and z_off_t each use 32 bits on Cafe.
    ret(c, (uint32_t(zlibCompileFlags()) & ~0xffu) | 0x55u);
}

HLE(zlib125, inflateInit_) { ret(c, init(c, Mode::inflate, false)); }
HLE(zlib125, inflateReset) {
    ret(c, update(arg(c, 0), Mode::inflate, [](z_stream& z) { return inflateReset(&z); }));
}
HLE(zlib125, inflateReset2) {
    ret(c, update(arg(c, 0), Mode::inflate, [&](z_stream& z) { return inflateReset2(&z, int(arg(c, 1))); }));
}
HLE(zlib125, inflateSetDictionary) { ret(c, set_dictionary(c, Mode::inflate)); }
HLE(zlib125, inflateCopy) { ret(c, copy_stream(arg(c, 0), arg(c, 1), Mode::inflate)); }
HLE(zlib125, inflateSync) {
    ret(c, transfer(arg(c, 0), Mode::inflate, [](z_stream& z) { return inflateSync(&z); }, true));
}
HLE(zlib125, inflateSyncPoint) {
    ret(c, update(arg(c, 0), Mode::inflate, [](z_stream& z) { return inflateSyncPoint(&z); }));
}
HLE(zlib125, inflatePrime) {
    ret(c, update(arg(c, 0), Mode::inflate, [&](z_stream& z) {
        return inflatePrime(&z, int(arg(c, 1)), int(arg(c, 2)));
    }));
}
HLE(zlib125, inflateMark) {
    std::lock_guard<std::mutex> lk(g_mu);
    Stream* s = lookup(arg(c, 0), Mode::inflate);
    ret(c, uint32_t(inflateMark(s ? &s->z : nullptr)));
}

HLE(zlib125, deflateInit_) { ret(c, init(c, Mode::deflate, false)); }
HLE(zlib125, deflateInit2_) { ret(c, init(c, Mode::deflate, true)); }
HLE(zlib125, deflate) {
    ret(c, transfer(arg(c, 0), Mode::deflate, [&](z_stream& z) { return deflate(&z, int(arg(c, 1))); }));
}
HLE(zlib125, deflateEnd) { ret(c, end(arg(c, 0), Mode::deflate)); }
HLE(zlib125, deflateReset) {
    ret(c, update(arg(c, 0), Mode::deflate, [](z_stream& z) { return deflateReset(&z); }));
}
HLE(zlib125, deflateBound) {
    std::lock_guard<std::mutex> lk(g_mu);
    Stream* s = lookup(arg(c, 0), Mode::deflate);
    ret(c, uint32_t(deflateBound(s ? &s->z : nullptr, arg(c, 1))));
}
HLE(zlib125, deflateSetDictionary) { ret(c, set_dictionary(c, Mode::deflate)); }
HLE(zlib125, deflateCopy) { ret(c, copy_stream(arg(c, 0), arg(c, 1), Mode::deflate)); }
HLE(zlib125, deflatePrime) {
    if (arg(c, 1) > 16) { ret(c, Z_STREAM_ERROR); return; }
    ret(c, update(arg(c, 0), Mode::deflate, [&](z_stream& z) {
        return deflatePrime(&z, int(arg(c, 1)), int(arg(c, 2)));
    }));
}
HLE(zlib125, deflateParams) {
    ret(c, transfer(arg(c, 0), Mode::deflate, [&](z_stream& z) {
        return deflateParams(&z, int(arg(c, 1)), int(arg(c, 2)));
    }));
}
HLE(zlib125, deflateTune) {
    ret(c, update(arg(c, 0), Mode::deflate, [&](z_stream& z) {
        return deflateTune(&z, int(arg(c, 1)), int(arg(c, 2)), int(arg(c, 3)), int(arg(c, 4)));
    }));
}
