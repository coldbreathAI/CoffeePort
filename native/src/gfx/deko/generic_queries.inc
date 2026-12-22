// The renderer records counters. A guest waiting for a GPU timestamp may
// retire them before the next swap. Guard the ring with the same lock as
// the timestamp queue so completion and guest visibility are indivisible.
namespace gx2::extra {
namespace {
constexpr uint32_t first = gfxdk::GpuPasses::kSlots;
constexpr uint32_t capacity = gfxdk::kQuerySize / 16 - first;
static_assert(capacity >= 2);
struct Report {
    uint32_t destination;
    bool samples_end;
    uint64_t software;
};
Report reports[capacity]{};
uint64_t retired_reports = 0, recorded_reports = 0;
uint64_t submitted_reports = 0;
std::atomic_bool watching{false};
// Only spans asynchronous CPU-issued begins that have not yet reached the
// renderer. Display-list begins are instead applied where they execute.
std::unordered_map<uint32_t, uint32_t> queued_begins;
struct OcclusionStats {
    uint64_t visible = 0, zero = 0, by_stamp = 0, waits = 0;
    uint64_t host = 0, cancelled = 0;
};
OcclusionStats stats;

void clear_locked(uint32_t ptr) {
    for (uint64_t j = retired_reports; j < recorded_reports; ++j) {
        auto& dst = reports[j % capacity].destination;
        if (dst && dst >= ptr && dst - ptr < 64) {
            dst = 0;
            ++stats.cancelled;
        }
    }
    clear_query(mem::ptr(ptr));
}

void retire_locked(uint64_t until, bool by_stamp) {
    // Explicit reads and capacity drains can overtake an older timestamp.
    // A monotonically increasing index keeps its callback away from reused slots.
    if (retired_reports >= until) return;
    const auto memblock = gfxdk::query_memory();
    while (retired_reports < until) {
        const uint32_t pos = retired_reports++ % capacity;
        const auto& job = reports[pos];
        if (!job.destination) continue;
        uint64_t count;
        memcpy(&count, memblock.cpu + (first + pos) * 16, sizeof(count));
        auto* dst = mem::ptr(job.destination);
        publish(dst, count + job.software);
        if (job.samples_end) {
            uint64_t delta = 0;
            if (samples(dst - 8, delta)) {
                if (delta) ++stats.visible;
                else ++stats.zero;
                if (by_stamp) ++stats.by_stamp;
            }
        }
    }
    if (retired_reports >= submitted_reports) watching.store(false, std::memory_order_release);
}
} // namespace

uint64_t query_watermark() {
    submitted_reports = recorded_reports;
    if (submitted_reports > retired_reports) watching.store(true, std::memory_order_release);
    return submitted_reports;
}
void query_retire(uint64_t until) { retire_locked(until, true); }

void query_poll_ready() {
    if (!watching.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> lock(display::marker_mutex, std::try_to_lock);
    if (!lock || retired_reports >= submitted_reports) return;
    const uint64_t before = stats.by_stamp;
    display::poll(); // dkFenceWait with a zero timeout, never a queue drain
    stats.host += stats.by_stamp - before;
}

void query_collect(bool wait) {
    std::unique_lock<std::mutex> lock(display::marker_mutex);
    if (retired_reports != recorded_reports) display::poll();
    if (!wait) {
        static uint64_t logged = 0, last_frame = 0;
        const uint64_t total = stats.visible + stats.zero;
        if (total != logged && (!logged || gfxdk::R.frame - last_frame >= 150)) {
            logged = total;
            last_frame = gfxdk::R.frame;
            const auto snapshot = stats;
            const auto pending = recorded_reports - retired_reports;
            lock.unlock();
            LOG("[gx2] occlusion queries=%llu visible=%llu zero=%llu pending=%llu via_stamp=%llu waits=%llu",
                (unsigned long long)total, (unsigned long long)snapshot.visible, (unsigned long long)snapshot.zero,
                (unsigned long long)pending, (unsigned long long)snapshot.by_stamp, (unsigned long long)snapshot.waits);
            const auto visible = query_reads.visible.load(std::memory_order_relaxed);
            const auto zero = query_reads.zero.load(std::memory_order_relaxed);
            LOG("[gx2] query reads=%llu visible=%llu zero=%llu deferred=%llu unresolved=%llu invalid=%llu host=%llu cancelled=%llu",
                (unsigned long long)(visible + zero), (unsigned long long)visible, (unsigned long long)zero,
                (unsigned long long)query_reads.deferred.load(std::memory_order_relaxed),
                (unsigned long long)query_reads.unresolved.load(std::memory_order_relaxed),
                (unsigned long long)query_reads.invalid.load(std::memory_order_relaxed),
                (unsigned long long)snapshot.host, (unsigned long long)snapshot.cancelled);
        }
        return;
    }
    if (retired_reports == recorded_reports) return;
    // Only on explicit CPU reads, DrawDone or a full report ring. Do not
    // stall other guest threads polling earlier fences during this wait.
    ++stats.waits;
    lock.unlock();
    gfxdk::submit_commands("GX2 query");
    dkQueueWaitIdle(gfxdk::R.queue);
    lock.lock();
    retire_locked(recorded_reports, false);
}

void query_prepare(uint32_t ptr) {
    std::lock_guard<std::mutex> lock(display::marker_mutex);
    clear_locked(ptr);
    ++queued_begins[ptr];
}

void query_mark(uint32_t ptr, uint32_t kind, bool end, bool prepared = false) {
    gfxdk::begin_commands();
    std::unique_lock<std::mutex> lock(display::marker_mutex);
    const uint32_t needed = kind & 1 ? 2 : 1;
    if (recorded_reports - retired_reports + needed > capacity) {
        lock.unlock();
        query_collect(true);
        lock.lock();
    }
    // Test after any wait: the guest may have begun another generation
    // while commands were submitted. Never write the superseded pair.
    if (auto it = queued_begins.find(ptr); it != queued_begins.end()) {
        if (!prepared || --it->second != 0) {
            stats.cancelled += needed;
            return;
        }
        queued_begins.erase(it);
    }
    if (!end && !prepared) clear_locked(ptr);
    const auto write = [](uint32_t address, DkCounter counter, bool samples_end = false) {
        const uint32_t pos = recorded_reports++ % capacity;
        reports[pos] = {address, samples_end,
            counter == DkCounter_TransformFeedbackPrimitivesWritten ? software_primitives_written : 0};
        const auto gpu = gfxdk::query_memory().gpu + 16 * DkGpuAddr(first + pos);
        dkCmdBufReportCounter(gfxdk::R.cmd, counter, gpu);
        ++gfxdk::counterWrites;
    };
    if (kind & 1) {
        const uint32_t pair = ptr + (end ? 16 : 0);
        write(pair, DkCounter_PrimitivesGenerated);
        write(pair + 8, DkCounter_TransformFeedbackPrimitivesWritten);
    } else {
        write(ptr + (end ? 8 : 0), DkCounter_SamplesPassed, end);
    }
}
} // namespace gx2::extra
