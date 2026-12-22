#include "shader_cache_writer.h"

#include <cassert>
#include <string>
#include <thread>

using gfxdk::shader_cache::File;
using gfxdk::shader_cache::Writer;

static void check_source(FILE* stream, const std::string& expected, uint64_t hash, bool vertex) {
    uint8_t header[18];
    assert(fread(header, 1, sizeof header, stream) == sizeof header);
    uint64_t storedHash;
    uint32_t sizes[2];
    memcpy(&storedHash, header + 2, 8);
    memcpy(sizes, header + 10, 8);
    assert(header[0] == 1 && header[1] == vertex && storedHash == hash);
    assert(sizes[0] && sizes[1] == expected.size());
    std::vector<uint8_t> packed(sizes[0]);
    assert(fread(packed.data(), 1, packed.size(), stream) == packed.size());
    std::string plain(sizes[1], '\0');
    uLongf length = plain.size();
    assert(uncompress(reinterpret_cast<Bytef*>(plain.data()), &length, packed.data(), packed.size()) == Z_OK);
    assert(length == expected.size() && plain == expected);
}

static void format_and_order() {
    Writer writer;
    File gl{"gl", tmpfile()}, local{"local", tmpfile()};
    assert(gl.f && local.f);
    const std::string expected = "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n";
    std::string source = expected;
    constexpr uint64_t hash = 0x123456789abcdef0ull;
    const uint8_t translation[] = {3, 1, 0, 0, 0, 42};
    assert(writer.enqueue(gl, source.data(), source.size(), hash, true));
    assert(writer.enqueue(local, "WDK1", 4));
    assert(writer.enqueue(gl, translation, sizeof translation));
    assert(writer.enqueue(gl, source.data(), source.size(), hash + 1, false));
    source.assign("reused");
    assert(!gl.written);
    std::thread worker([&] { writer.run(); });
    writer.finish();
    worker.join();
    assert(!writer.dropped && !writer.packFailures && !gl.failed && !local.failed);
    rewind(gl.f);
    check_source(gl.f, expected, hash, true);
    uint8_t record[sizeof translation];
    assert(fread(record, 1, sizeof record, gl.f) == sizeof record);
    assert(!memcmp(record, translation, sizeof record));
    check_source(gl.f, expected, hash + 1, false);
    assert(fgetc(gl.f) == EOF && local.written == 4);
    assert(!writer.enqueue(local, "X", 1));
    fclose(gl.f);
    fclose(local.f);
}

static void limits() {
    File file{"cache", tmpfile()};
    assert(file.f);
    Writer writer;
    std::string chunk(2u << 20, 's');
    for (size_t i = 0; i < Writer::sourceLimit / chunk.size(); ++i)
        assert(writer.enqueue(file, chunk.data(), chunk.size(), i + 1));
    assert(!writer.enqueue(file, "s", 1, 99));
    assert(writer.enqueue(file, chunk.data(), chunk.size()));
    assert(!writer.enqueue(file, "D", 1));
    assert(!writer.enqueue(file, "X", SIZE_MAX));
    assert(writer.peakBytes == Writer::maxBytes && writer.dropped == 3);
    std::thread worker([&] { writer.run(); });
    writer.finish();
    worker.join();
    assert(!file.failed && !writer.packFailures);
    fclose(file.f);

    Writer small;
    File other{"cache", tmpfile()};
    assert(other.f);
    for (size_t i = 0; i < Writer::maxRecords; ++i) assert(small.enqueue(other, "x", 1));
    assert(!small.enqueue(other, "x", 1));
    std::thread drain([&] { small.run(); });
    small.finish();
    drain.join();
    assert(other.written == Writer::maxRecords);
    fclose(other.f);
}

#ifdef __GLIBC__
// Stall the device after the writer takes a full batch. A producer must return
// without waiting for IO or claiming a second full queue worth of memory.
struct Device {
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false, proceed = false;
    static ssize_t write(void* ctx, const char*, size_t size) {
        auto& self = *static_cast<Device*>(ctx);
        std::unique_lock lock(self.mutex);
        self.entered = true;
        self.cv.notify_all();
        self.cv.wait(lock, [&]{ return self.proceed; });
        return ssize_t(size);
    }
};

static void slow_device() {
    Device device;
    cookie_io_functions_t callbacks{};
    callbacks.write = Device::write;
    File file{"slow", fopencookie(&device, "w", callbacks)};
    assert(file.f);
    Writer writer;
    std::string batch(Writer::maxBytes, 's');
    assert(writer.enqueue(file, batch.data(), batch.size()));
    std::thread worker([&] { writer.run(); });
    writer.request_flush();
    {
        std::unique_lock lock(device.mutex);
        device.cv.wait(lock, [&]{ return device.entered; });
        assert(!writer.enqueue(file, "x", 1));
        device.proceed = true;
        device.cv.notify_all();
    }
    writer.finish();
    worker.join();
    assert(!file.failed && file.written == batch.size() && writer.dropped == 1);
    fclose(file.f);
}

static void failed_device() {
    File full{"full", fopen("/dev/full", "wb")}, ok{"ok", tmpfile()};
    assert(full.f && ok.f);
    Writer writer;
    assert(writer.enqueue(full, "broken", 6));
    assert(writer.enqueue(ok, "ok", 2));
    std::thread worker([&] { writer.run(); });
    writer.finish();
    worker.join();
    assert(full.failed && !ok.failed && ok.written == 2);
    fclose(full.f);
    fclose(ok.f);
}
#endif

int main() {
    format_and_order();
    limits();
#ifdef __GLIBC__
    slow_device();
    failed_device();
#endif
}
