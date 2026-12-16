// Command-list recorder for the production Deko barrier and submission paths.
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

enum DkBarrier { DkBarrier_None, DkBarrier_Fragments, DkBarrier_Full };
enum { DkInvalidateFlags_Image = 1, DkTiledCacheOp_Flush = 2 };
struct {
    uint64_t frame = 17, drawCount = 0;
    int cmd = 1, queue = 2;
    struct { uint64_t clears = 0, copies = 0, scans = 0; } counts;
    struct {
        uint64_t uploads = 0, feedbackCopies = 0, writebacks = 0;
        uint64_t flushes = 0, midFrameSubmits = 0, flushNs = 0;
    } perf;
} R;
struct { uint64_t barriers[16]{}, tiledFlushes = 0; } g_count;
uint64_t counterWrites = 0, g_epoch = 1, g_fullEpoch = 1;
bool g_pendingUploads = false, g_traceFrame = false;
bool recording = true, insideOperation = false;
unsigned pending = 0, submitted = 0, phase = 0;
bool frame_open() { return recording; }
bool sync_lazy_barriers() { return true; }
bool sync_upload_batch() { return true; }
bool sync_tiled_cache() { return false; }
uint64_t now_ns() { return 0; }
struct Stage { explicit Stage(const char*) {} };
void trace_event(const char*, const char*) { assert(false); }
void dkCmdBufTiledCacheOp(int, int) { assert(false); }
void dkCmdBufBarrier(int cmd, DkBarrier mode, uint32_t) {
    assert(cmd == 1 && phase == 0);
    if (mode == DkBarrier_Full) ++pending;
}
void check_queue(const char*, uint64_t frame) {
    assert(!insideOperation && frame == 18 && phase == 0);
    phase = 1;
}
void stream_copies_finish() { assert(phase == 1); phase = 2; }
int dkCmdBufFinishList(int cmd) { assert(cmd == 1 && phase == 2); phase = 3; return 3; }
void dkQueueSubmitCommands(int queue, int list) {
    assert(queue == 2 && list == 3 && phase == 3);
    phase = 4;
}
void dkQueueFlush(int queue) {
    assert(queue == 2 && phase == 4);
    phase = 0;
    pending = 0;
    ++submitted;
}

#include "queue_methods.inc"

int main() {
    // Sampled targets need only fragment barriers. No new submissions here.
    for (unsigned i = 0; i < 8192; ++i) {
        begin_commands();
        sync_barrier(DkBarrier_Fragments, DkInvalidateFlags_Image, SyncWhy::ReadAfterWrite);
    }
    assert(!sync_submit_due() && submitted == 0 && g_epoch == 8193);
    // More than a channel's worth of transfers without a single draw.
    // Leave the coarse work counters constant to exercise duplicate suppression.
    for (unsigned i = 0; i < 4096; ++i) {
        begin_commands();
        insideOperation = true;
        sync_transfer_begin(true);
        sync_transfer_end();
        insideOperation = false;
        assert(pending <= 256 && submitted == i / 128);
    }
    assert(sync_submit_due() && pending == 256);
    // A pressure submit must not clear a deferred upload hazard or alter the frame.
    g_pendingUploads = true;
    const auto epoch = sync_epoch();
    begin_commands();
    assert(submitted == 32 && !pending && !sync_submit_due());
    assert(g_pendingUploads && sync_epoch() == epoch && g_fullEpoch == epoch);
    assert(R.frame == 17 && !R.drawCount && R.perf.flushes == submitted && !phase);
    submit_commands("GX2Flush");
    assert(submitted == 32);
    sync_flush_pending();
    assert(!g_pendingUploads && pending == 1 && sync_epoch() == epoch + 1);
    // An ordinary submit also drains the pending barrier count.
    for (int i = 0; i < 254; ++i) sync_transfer_end();
    assert(!sync_submit_due() && pending == 255);
    ++R.counts.copies;
    submit_commands("GX2DrawDone");
    sync_transfer_end();
    assert(submitted == 33 && pending == 1 && !sync_submit_due());
    recording = false;
    ++R.counts.copies;
    submit_commands("closed frame");
    assert(submitted == 33 && pending == 1);
}
