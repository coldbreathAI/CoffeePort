#pragma once

#include <zlib.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <list>
#include <mutex>
#include <new>
#include <vector>

namespace gfxdk::shader_cache {

// WGS1 type 1, shared by the cache writer and the speculative source lister.
inline bool pack_source(std::vector<uint8_t>& record, uint64_t hash, bool vertex,
                        const uint8_t* source, size_t size) {
    if (!hash || !size || size > (8u << 20)) return false;  // same limit as the reader
    uLongf packed = compressBound(size);
    try {
        record.resize(18 + packed);
    } catch (const std::bad_alloc&) {
        return false;
    }
    if (compress2(record.data() + 18, &packed, source, size, 6) != Z_OK) return false;
    const uint32_t sizes[2] = {uint32_t(packed), uint32_t(size)};
    record[0] = 1;
    record[1] = vertex;
    memcpy(record.data() + 2, &hash, 8);
    memcpy(record.data() + 10, sizes, 8);
    record.resize(18 + packed);
    return true;
}

struct File {
    const char* path;
    FILE* f = nullptr;
    uint64_t written = 0;
    bool failed = false, dirty = false;
    char buffer[32 << 10]{};

    // Only the writer touches the stream. A partial write leaves a tail that the
    // reader can trim on next start. Never append more records behind that tail.
    void append(const std::vector<uint8_t>& bytes) {
        if (failed) return;
        if (!written) setvbuf(f, buffer, _IOFBF, sizeof buffer);
        const size_t n = fwrite(bytes.data(), 1, bytes.size(), f);
        written += n;
        failed = n != bytes.size();
        dirty = true;
    }

    void flush() {
        if (dirty && fflush(f) != 0) failed = true;
        dirty = false;
    }
};

class Writer {
    struct Record {
        File* file;
        uint64_t hash;  // zero means the record was already encoded
        bool vertex;
        std::vector<uint8_t> bytes;
    };
    std::list<Record> pending;
    std::mutex mutex;
    std::condition_variable cv;
    bool urgent = false, closing = false, done = false;
    size_t bytes = 0, count = 0;

public:
    // Bound payloads *including* the batch being written and cap node overhead
    // separately. Reserve space for DKSH and translations during a source burst.
    static constexpr size_t maxBytes = 12u << 20, sourceLimit = 10u << 20, maxRecords = 4096;
    size_t peakBytes = 0, dropped = 0, packFailures = 0;  // read after finish()

    bool enqueue(File& file, const void* data, size_t size, uint64_t hash = 0, bool vertex = false) {
        const auto* p = static_cast<const uint8_t*>(data);
        std::lock_guard<std::mutex> lock(mutex);
        const size_t limit = hash ? sourceLimit : maxBytes;
        if (!file.f || !size || closing || count >= maxRecords || size > limit || bytes > limit - size ||
            (hash && size > (8u << 20))) {
            ++dropped;
            return false;
        }
        try {
            pending.push_back({&file, hash, vertex, std::vector<uint8_t>(p, p + size)});
        } catch (const std::bad_alloc&) {
            ++dropped;
            return false;
        }
        bytes += size;
        ++count;
        if (bytes > peakBytes) peakBytes = bytes;
        if (pending.size() == 1) cv.notify_one();
        return true;
    }

    void request_flush() {
        std::lock_guard<std::mutex> lock(mutex);
        urgent = true;
        cv.notify_one();
    }

    void run() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            cv.wait(lock, [&]{ return closing || !pending.empty(); });
            if (pending.empty()) break;
            cv.wait_for(lock, std::chrono::milliseconds(200), [&]{ return urgent || closing; });
            urgent = false;
            std::list<Record> batch;
            batch.swap(pending);
            lock.unlock();
            size_t consumed = 0;
            for (auto& r : batch) {
                consumed += r.bytes.size();
                if (!r.hash) {
                    r.file->append(r.bytes);
                } else {
                    std::vector<uint8_t> packed;
                    if (pack_source(packed, r.hash, r.vertex, r.bytes.data(), r.bytes.size()))
                        r.file->append(packed);
                    else
                        ++packFailures;
                }
            }
            for (auto& r : batch) r.file->flush();
            const size_t records = batch.size();
            batch.clear();
            lock.lock();
            bytes -= consumed;
            count -= records;
        }
        done = true;
        cv.notify_all();
    }

    // A shutdown flush must also wait for IO already in flight.
    void finish() {
        std::unique_lock<std::mutex> lock(mutex);
        closing = true;
        cv.notify_all();
        cv.wait(lock, [&]{ return done; });
    }
};

}  // namespace gfxdk::shader_cache
