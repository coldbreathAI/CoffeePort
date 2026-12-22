// SPDX-License-Identifier: MPL-2.0
// The public FSABlockInfo and FSAFileSystemInfo layouts are opaque. The
// virtual filesystem has no physical block map to expose.
namespace fsa {
int32_t unavailable(Cpu* c, uint32_t output_size = 0) {
    Request request(arg(c, 0));
    if (request.error) return request.error;
    std::string path;
    if (auto error = request.path(arg(c, 1), path)) return error;
    if (output_size && !cafe_sync::mapped(arg(c, 2), output_size)) return invalid_buffer;
    return unsupported;
}
}

// Preserve output buffers on all unsupported queries.
HLE(coreinit, FSAGetBadBlockInfo) { ret(c, fsa::unavailable(c, 0x14)); }
HLE(coreinit, FSAGetFragmentBlockInfo) { ret(c, fsa::unavailable(c, 0x14)); }
HLE(coreinit, FSAGetFileSystemInfo) { ret(c, fsa::unavailable(c, 0x1e)); }
