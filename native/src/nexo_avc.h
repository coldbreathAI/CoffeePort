// PPC H.264 import adapter for Cisco OpenH264. See native/H264.md.
#pragma once
#include "runtime.h"
#include <wels/codec_api.h>
#include <algorithm>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace nexo_avc {
constexpr uint32_t invalid = 0x01010000, unavailable = 0x01000000, out_of_memory = 0x01020000;
constexpr uint32_t bad_profile = 0x01080000, bad_sps = 26, bad_slice = 61;
constexpr uint32_t picture = 0x80 | 100, work_size = 0x1000;
constexpr uint32_t max_packet = 16u << 20;
struct Size { uint32_t width = 0, height = 0; };
inline bool dimensions(uint32_t w, uint32_t h) {
    return w && h && !(w & 1) && !(h & 1) && w <= 2800 && h <= 1408;
}
inline bool valid(uint32_t a, uint32_t n) {
    const uint64_t end = uint64_t(a) + n;
    return n && ((a >= mem::kMem2Start && end <= mem::kMem2End) ||
                 (a >= mem::kRuntimeStart && end <= mem::kRuntimeEnd) ||
                 (a >= mem::kMem1 && end <= mem::kMem1 + mem::kMem1Size) ||
                 (a >= mem::kFgBucket && end <= mem::kFgBucket + mem::kFgBucketSize) ||
                 (a >= 0x10000 && end <= 0x4000000));
}

// Bounded Exp-Golomb reader for the dimensions query. No decoder or frame
// allocation is needed when a guest has only supplied the sequence header.
struct Header {
    uint8_t bytes[2048]{};
    unsigned bits = 0, pos = 0;
    bool ok = true;
    uint32_t get(unsigned n) {
        if (n > 32 || pos + n > bits) { ok = false; return 0; }
        uint32_t result = 0;
        while (n--) { result = (result << 1) | ((bytes[pos >> 3] >> (7 - (pos & 7))) & 1); ++pos; }
        return result;
    }
    uint32_t ue() {
        unsigned n = 0;
        while (ok && !get(1)) if (++n > 24) { ok = false; return 0; }
        return (1u << n) - 1 + get(n);
    }
    int se() { const int x = int(ue()); return x & 1 ? (x + 1) / 2 : -(x / 2); }
    Size parse(const uint8_t* src, uint32_t n) {
        unsigned zeros = 0;
        for (uint32_t i = 0; i < n && bits < sizeof(bytes) * 8; ++i) {
            if (zeros >= 2 && src[i] == 3) { zeros = 0; continue; }
            if (zeros >= 2 && src[i] == 1) break;
            bytes[bits / 8] = src[i];
            bits += 8;
            zeros = src[i] ? 0 : zeros + 1;
        }
        const unsigned profile = get(8);
        get(16);
        ue();
        if (profile == 100) {
            if (ue() != 1 || ue() != 0 || ue() != 0) return {};
            get(1);
            if (get(1)) for (int i = 0; i < 8; ++i) if (get(1)) {
                int next = 8;
                for (int j = 0; j < (i < 6 ? 16 : 64) && next; ++j) next = (next + se()) & 255;
            }
        } else if (profile != 66 && profile != 77) return {};
        ue();
        const uint32_t poc = ue();
        if (poc == 0) ue();
        else if (poc == 1) {
            get(1); se(); se();
            const uint32_t count = ue();
            if (count > 255) return {};
            for (uint32_t i = 0; i < count; ++i) se();
        } else if (poc != 2) return {};
        ue(); get(1);
        uint32_t w = (ue() + 1) * 16;
        uint32_t h = (ue() + 1) * 16;
        const uint32_t field = 1 - get(1);
        if (field) { get(1); h *= 2; }
        get(1);
        if (get(1)) {
            const uint32_t left = ue(), right = ue(), top = ue(), bottom = ue();
            const uint32_t dx = 2 * (left + right), dy = 2 * (1 + field) * (top + bottom);
            if (dx >= w || dy >= h) return {};
            w -= dx; h -= dy;
        }
        return ok && dimensions(w, h) ? Size{w, h} : Size{};
    }
};
static uint32_t length_be(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
static bool avcc_sample(const uint8_t* data, uint32_t n) {
    for (uint32_t p = 0; p < n;) {
        if (n - p < 5) return false;
        const uint32_t len = length_be(data + p);
        if (!len || len > n - p - 4 || !(data[p + 4] & 31) || (data[p + 4] & 128)) return false;
        p += 4 + len;
    }
    return n >= 5;
}
static Size frame_size(const uint8_t* src, uint32_t n) {
    if (avcc_sample(src, n)) {
        for (uint32_t p = 0; p < n;) {
            const uint32_t len = length_be(src + p);
            if ((src[p + 4] & 31) == 7) return Header{}.parse(src + p + 5, len - 1);
            p += 4 + len;
        }
        return {};
    }
    if (n > 1 && (src[0] & 31) == 7) return Header{}.parse(src + 1, n - 1);
    for (uint32_t i = 0; i + 4 < n; ++i)
        if (!src[i] && !src[i + 1] && src[i + 2] == 1 && (src[i + 3] & 31) == 7)
            return Header{}.parse(src + i + 4, n - i - 4);
    return {};
}

// Guest inputs can be Annex B or MP4 samples with four-byte NAL lengths.
// Always decode a private, padded copy. The guest can immediately reuse its packet.
static bool normalize(std::vector<uint8_t>& data, uint32_t n) {
    if (n < 4) return false;
    // Lengths 256..511 also begin with an Annex B prefix. Validate the whole sample first.
    if (!avcc_sample(data.data(), n))
        return !data[0] && !data[1] && (data[2] == 1 || (n > 4 && !data[2] && data[3] == 1));
    for (uint32_t p = 0; p < n;) {
        const uint32_t len = length_be(data.data() + p);
        data[p] = data[p+1] = data[p+2] = 0;
        data[p+3] = 1;
        p += 4 + len;
    }
    return true;
}
struct Frame {
    uint64_t id;
    double timestamp;
    uint32_t address;
};
struct Context {
    std::mutex lock;
    Size limit{};
    ISVCDecoder* decoder = nullptr;
    uint32_t work = 0, callback = 0, user = 0, bytes = 0;
    uint64_t sequence = 0;
    double timestamp = 0;
    bool opened = false, per_frame = false;
    std::deque<Frame> pending;
    std::vector<uint8_t> packet;
    void reset() {
        if (decoder) { decoder->Uninitialize(); WelsDestroyDecoder(decoder); decoder = nullptr; }
        pending.clear(); bytes = 0; sequence = 0;
    }
    ~Context() { reset(); }
    uint32_t begin() {
        reset();
        if (!opened) return invalid;
        if (WelsCreateDecoder(&decoder) || !decoder) return out_of_memory;
        int off = WELS_LOG_QUIET;
        decoder->SetOption(DECODER_OPTION_TRACE_LEVEL, &off);
        int workers = 0;
        decoder->SetOption(DECODER_OPTION_NUM_OF_THREADS, &workers);
        SDecodingParam options{};
        options.uiTargetDqLayer = 0xff;
        options.eEcActiveIdc = ERROR_CON_DISABLE;
        options.sVideoProperty.size = sizeof(SVideoProperty);
        options.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
        if (decoder->Initialize(&options) != 0) { reset(); return unavailable; }
        return 0;
    }
    // Output is NV12. The two planes use a common stride rounded to 256 bytes.
    uint32_t deliver(Cpu* c, std::unique_lock<std::mutex>& lk, const SBufferInfo& info, uint8_t* planes[3]) {
        if (info.iBufferStatus != 1) return 0;
        auto found = std::find_if(pending.begin(), pending.end(), [&](const Frame& f) { return f.id == info.uiOutYuvTimeStamp; });
        if (found == pending.end()) return bad_slice;
        const Frame frame = *found;
        pending.erase(found);
        const auto& image = info.UsrData.sSystemBuffer;
        const uint32_t width = image.iWidth, height = image.iHeight;
        if (!dimensions(width, height) || width > limit.width || height > limit.height || image.iFormat != videoFormatI420 ||
            image.iStride[0] < image.iWidth || image.iStride[1] < image.iWidth / 2 || !planes[0] || !planes[1] || !planes[2]) return bad_sps;
        const uint32_t pitch = (width + 255) & ~255u;
        if (!valid(frame.address, pitch * height * 3 / 2)) return invalid;
        auto* dst = mem::ptr(frame.address);
        for (uint32_t y = 0; y < height; ++y) {
            memcpy(dst, planes[0] + size_t(y) * image.iStride[0], width);
            if (pitch != width) memset(dst + width, 16, pitch - width);
            dst += pitch;
        }
        for (uint32_t y = 0; y < height / 2; ++y) {
            const auto* u = planes[1] + size_t(y) * image.iStride[1];
            const auto* v = planes[2] + size_t(y) * image.iStride[1];
            for (uint32_t x = 0; x < width / 2; ++x) { dst[2*x] = u[x]; dst[2*x+1] = v[x]; }
            if (pitch != width) memset(dst + width, 128, pitch - width);
            dst += pitch;
        }
        const uint32_t fn = callback;
        if (fn) {
            const uint32_t result = work + 0x40;
            memset(mem::ptr(result), 0, 0x78);
            st32(result, 100);
            stf64(result + 8, frame.timestamp);
            st32(result + 0x10, width);
            st32(result + 0x14, height);
            st32(result + 0x18, pitch);
            st32(result + 0x44, frame.address);
            st32(work, 1);
            st32(work + 4, work + 0x20);
            st32(work + 8, user);
            st32(work + 0x20, result);
            // The callback may itself close or reconfigure this decoder.
            lk.unlock();
            guest_call(c, fn, {work});
            lk.lock();
        }
        return picture;
    }
    uint32_t run(Cpu* c, std::unique_lock<std::mutex>& lk, uint32_t output) {
        if (!decoder || !bytes || !valid(output, 1)) return invalid;
        const uint32_t size = bytes;
        bytes = 0;
        if (pending.size() >= 32) return bad_slice;
        uint8_t* planes[3]{};
        SBufferInfo info{};
        info.uiInBsTimeStamp = ++sequence;
        const auto error = decoder->DecodeFrameNoDelay(packet.data(), int(size), planes, &info);
        if (error & ~int(dsFramePending)) {
            LOG("[h264] decoder rejected access unit, code %x", unsigned(error));
            return bad_slice;
        }
        pending.push_back({sequence, timestamp, output});
        if (per_frame && info.iBufferStatus == 0) {
            int buffered = 0;
            decoder->GetOption(DECODER_OPTION_NUM_OF_FRAMES_REMAINING_IN_BUFFER, &buffered);
            if (buffered > 0) decoder->FlushFrame(planes, &info);
        }
        return deliver(c, lk, info, planes);
    }
    uint32_t finish(Cpu* c, std::unique_lock<std::mutex>& lk) {
        if (!decoder) return invalid;
        int eos = 1;
        decoder->SetOption(DECODER_OPTION_END_OF_STREAM, &eos);
        for (unsigned i = 0; decoder && i < 32; ++i) {
            int left = 0;
            decoder->GetOption(DECODER_OPTION_NUM_OF_FRAMES_REMAINING_IN_BUFFER, &left);
            if (!left) break;
            uint8_t* planes[3]{};
            SBufferInfo info{};
            if (decoder->FlushFrame(planes, &info) != dsErrorFree || deliver(c, lk, info, planes) != picture) return bad_slice;
        }
        pending.clear();
        return 0;
    }
};

static std::mutex contexts_mutex;
static std::unordered_map<uint32_t, std::shared_ptr<Context>> contexts;
static thread_local Size requested{2800, 1408};
template<class F> void update(Cpu* c, F task) {
    std::shared_ptr<Context> ctx;
    {
        std::lock_guard<std::mutex> lk(contexts_mutex);
        if (auto i = contexts.find(arg(c, 0)); i != contexts.end()) ctx = i->second;
    }
    if (!ctx) { ret(c, invalid); return; }
    std::unique_lock<std::mutex> lk(ctx->lock);
    ret(c, task(*ctx, lk));
}
} // namespace nexo_avc

HLE(h264, H264DECMemoryRequirement) {
    using namespace nexo_avc;
    const uint32_t profile = arg(c, 0), w = arg(c, 2), h = arg(c, 3), out = arg(c, 4);
    if (!valid(out, 4)) { ret(c, invalid); return; }
    st32(out, 0);
    if (profile != 66 && profile != 77 && profile != 100) { ret(c, bad_profile); return; }
    if (!dimensions(w, h)) { ret(c, invalid); return; }
    requested = {w, h};
    // Picture buffers belong to the native library, only the ABI block lives in MEM2.
    st32(out, work_size);
    ret(c, 0);
}
HLE(h264, H264DECCheckMemSegmentation) { ret(c, nexo_avc::valid(arg(c, 0), arg(c, 1)) ? 0 : nexo_avc::invalid); }
HLE(h264, H264DECInitParam) {
    using namespace nexo_avc;
    const uint32_t work = arg(c, 1), size = arg(c, 0);
    if (size < work_size) { ret(c, out_of_memory); return; }
    if (!valid(work, size)) { ret(c, invalid); return; }
    auto ctx = std::make_shared<Context>();
    ctx->work = work;
    ctx->limit = requested;
    std::lock_guard<std::mutex> lk(contexts_mutex);
    contexts[work] = ctx;
    ret(c, 0);
}
HLE(h264, H264DECSetParam_FPTR_OUTPUT) {
    nexo_avc::update(c, [c](auto& ctx, auto&) { ctx.callback = arg(c, 1); return 0u; });
}
HLE(h264, H264DECSetParam_OUTPUT_PER_FRAME) {
    nexo_avc::update(c, [c](auto& ctx, auto&) { ctx.per_frame = arg(c, 1) != 0; return 0u; });
}
HLE(h264, H264DECSetParam_USER_MEMORY) {
    nexo_avc::update(c, [c](auto& ctx, auto&) {
        if (!nexo_avc::valid(arg(c, 1), 4)) return nexo_avc::invalid;
        ctx.user = ld32(arg(c, 1)); return 0u;
    });
}
HLE(h264, H264DECSetParam) {
    nexo_avc::update(c, [c](auto& ctx, auto&) {
        const auto value = arg(c, 2);
        switch (arg(c, 1)) {
        case 1: ctx.callback = value; break;
        case 0x70000001: ctx.user = value; break;
        case 0x20000002:
            if (!nexo_avc::valid(value, 1)) return nexo_avc::invalid;
            ctx.per_frame = ld8(value) != 0; break;
        default: return nexo_avc::invalid;
        }
        return 0u;
    });
}
HLE(h264, H264DECOpen) {
    nexo_avc::update(c, [](auto& ctx, auto&) { ctx.opened = true; return 0u; });
}
HLE(h264, H264DECBegin) {
    nexo_avc::update(c, [](auto& ctx, auto&) { return ctx.begin(); });
}
HLE(h264, H264DECSetBitstream) {
    nexo_avc::update(c, [c](auto& ctx, auto&) {
        const uint32_t src = arg(c, 1), n = arg(c, 2);
        ctx.bytes = 0;
        if (!ctx.decoder || n > nexo_avc::max_packet || !nexo_avc::valid(src, n)) return nexo_avc::invalid;
        ctx.packet.resize(n + 64);
        memcpy(ctx.packet.data(), mem::ptr(src), n);
        memset(ctx.packet.data() + n, 0, 64);
        if (!nexo_avc::normalize(ctx.packet, n)) return nexo_avc::bad_slice;
        ctx.bytes = n;
        ctx.timestamp = c->f[1].ps0;
        return 0u;
    });
}
HLE(h264, H264DECExecute) {
    nexo_avc::update(c, [c](auto& ctx, auto& lk) { return ctx.run(c, lk, arg(c, 1)); });
}
HLE(h264, H264DECFlush) {
    nexo_avc::update(c, [c](auto& ctx, auto& lk) { return ctx.finish(c, lk); });
}
HLE(h264, H264DECEnd) {
    nexo_avc::update(c, [c](auto& ctx, auto& lk) { const auto result = ctx.finish(c, lk); ctx.reset(); return result; });
}
HLE(h264, H264DECClose) {
    std::lock_guard<std::mutex> lk(nexo_avc::contexts_mutex);
    nexo_avc::contexts.erase(arg(c, 0));
    ret(c, 0);
}
HLE(h264, H264DECGetImageSize) {
    using namespace nexo_avc;
    const uint32_t src = arg(c, 0), n = arg(c, 1), off = arg(c, 2), w = arg(c, 3), h = arg(c, 4);
    if (n > max_packet || off >= n || !valid(src, n) || !valid(w, 4) || !valid(h, 4)) { ret(c, invalid); return; }
    const auto dims = frame_size(mem::ptr(src + off), n - off);
    st32(w, dims.width);
    st32(h, dims.height);
    ret(c, dims.width ? 0 : bad_sps);
}
