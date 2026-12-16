// SPDX-License-Identifier: MPL-2.0
// Included by fs.cpp in the generic engine. The callback data, paths
// and mode can all be on a temporary guest stack. Snapshot them at submit.
extern "C" void imp_coreinit_OSSendMessage(Cpu*);

namespace {
enum class AsyncOp { Open, Close, Stat, StatPath, Read, ReadAt, GetPos, SetPos };
constexpr uint32_t async_result_offset = 0x96C;
constexpr uint32_t async_message_offset = async_result_offset + 0x0C;

int32_t file_position(uint32_t handle, uint32_t out) {
    if (!cafe_sync::mapped(out, 4)) return FS_ACCESS_ERROR;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    auto it = g_files.find(handle);
    if (it == g_files.end()) return FS_ACCESS_ERROR;
    const int64_t pos = it->second.tell();
    if (pos < 0 || pos > UINT32_MAX) return FS_ACCESS_ERROR;
    st32(out, uint32_t(pos));
    return FS_OK;
}

// Bound strings by their Cafe field lengths and stop at unmapped memory.
bool snapshot_string(uint32_t address, uint32_t limit, std::string& text) {
    for (uint32_t i = 0; i < limit; ++i) {
        if (!cafe_sync::mapped(address + i, 1)) return false;
        const char ch = char(ld8(address + i));
        if (!ch) return true;
        text.push_back(ch);
    }
    return false;
}

struct FsJob {
    AsyncOp op;
    uint32_t client, block, callback, context, queue, core;
    uint32_t handle = 0, output = 0, size = 0, count = 0, pos = 0;
    std::string path, mode;
    bool cancelled = false;

    int32_t execute(Cpu* cpu) const {
        if (cancelled) return -1;  // FS_STATUS_CANCELLED
        switch (op) {
            case AsyncOp::Open: return open_file(path, mode, output);
            case AsyncOp::StatPath: return stat_path(path, output);
            case AsyncOp::GetPos: return file_position(handle, output);
            // Resolve the current cursor on the worker, after earlier seeks
            // and reads have completed. A submit-time snapshot would be stale.
            case AsyncOp::Read: return read_file(handle, output, size, count);
            case AsyncOp::ReadAt: return read_file(handle, output, size, count, pos);
            case AsyncOp::Close:
            case AsyncOp::SetPos:
            case AsyncOp::Stat:
                // Use the same handle table and staged save commit as the sync API.
                cpu->r[3] = client;
                cpu->r[4] = block;
                cpu->r[5] = handle;
                cpu->r[6] = op == AsyncOp::SetPos ? pos : output;
                if (op == AsyncOp::Close) hle_impl_coreinit_FSCloseFile(cpu);
                else if (op == AsyncOp::SetPos) hle_impl_coreinit_FSSetPosFile(cpu);
                else hle_impl_coreinit_FSGetStatFile(cpu);
                return int32_t(cpu->r[3]);
        }
        return FS_ACCESS_ERROR;
    }

    void publish(int32_t status) const {
        // The synchronous entry points already recorded their own results.
        if (cancelled || (op != AsyncOp::Close && op != AsyncOp::Stat && op != AsyncOp::SetPos))
            fs_errors::record(client, block, status);
        // FSAsyncResult is embedded in the 64-byte aligned FSCmdBlockBody.
        // Its lifetime extends past the queue send, until the block is reused.
        const uint32_t result = fs_errors::body(block) + async_result_offset;
        const uint32_t message = result + 0x0C;
        st32(result, callback);
        st32(result + 4, context);
        st32(result + 8, queue);
        st32(message, result);
        st32(message + 4, 0);
        st32(message + 8, 0);
        st32(message + 12, 8);  // OSFunctionType::FsCmdAsync
        st32(result + 0x1C, client);
        st32(result + 0x20, block);
        st32(result + 0x24, uint32_t(status));
    }

    void deliver(Cpu* cpu, int32_t status) const {
        if (callback) {
            guest_call(cpu, callback, {client, block, uint32_t(status), context});
        } else {
            cpu->r[3] = queue;
            cpu->r[4] = fs_errors::body(block) + async_message_offset;
            cpu->r[5] = 1;  // blocking delivery, never discard a completion
            imp_coreinit_OSSendMessage(cpu);
        }
    }
};

struct FsQueue {
    std::mutex lock;
    std::condition_variable wake, drained;
    std::deque<FsJob> pending;
    bool started = false;
    uint32_t active = 0;
    // Keep the client active until its callback returns, even though the
    // completed block can already be reused by that callback.
    uint32_t active_body = 0;

    bool busy(uint32_t block) const {
        const auto body = fs_errors::body(block);
        return active_body == body || std::any_of(pending.begin(), pending.end(),
            [body](const FsJob& job) { return fs_errors::body(job.block) == body; });
    }
};

FsQueue& fs_queue() {
    // Like the alarm service, this worker lives for the process lifetime.
    static FsQueue* q = new FsQueue;
    return *q;
}

thread_local bool fs_worker = false;
void fs_worker_main() {
    fs_worker = true;
    auto& q = fs_queue();
    Cpu* cpu = threads::make_service_cpu("FS async", 0x20000);
    host::set_thread_name("FS async");
    for (;;) {
        std::unique_lock lk(q.lock);
        q.wake.wait(lk, [&] { return !q.pending.empty(); });
        FsJob job = std::move(q.pending.front());
        q.pending.pop_front();
        q.active = job.client;
        q.active_body = fs_errors::body(job.block);
        lk.unlock();

        threads::service_begin();
        threads::set_service_core(job.core);
        const bool took = threads::ensure_core();
        const int32_t status = job.execute(cpu);
        job.publish(status);
        lk.lock();
        q.active_body = 0;
        lk.unlock();
        // Neither the file lock nor the submission lock may be held here.
        // Callbacks can immediately submit another command on this block.
        job.deliver(cpu, status);
        if (took) threads::release_core();
        threads::service_end();

        lk.lock();
        q.active = 0;
        lk.unlock();
        q.drained.notify_all();
    }
}

bool start_fs_worker() {
#ifdef __SWITCH__
    pthread_attr_t attr;
    if (pthread_attr_init(&attr)) return false;
    pthread_t thread;
    const bool ok = !pthread_attr_setstacksize(&attr, 2 << 20) &&
        !pthread_create(&thread, &attr, [](void*) -> void* {
            host::raise_thread_priority();
            fs_worker_main();
            return nullptr;
        }, nullptr);
    pthread_attr_destroy(&attr);
    if (ok) pthread_detach(thread);
    return ok;
#else
    try { std::thread(fs_worker_main).detach(); }
    catch (const std::system_error&) { return false; }
    return true;
#endif
}

void fs_cancel_pending(uint32_t client, bool drain) {
    if (!client) return;
    auto& q = fs_queue();
    std::unique_lock lk(q.lock);
    for (auto& job : q.pending)
        if (job.client == client) job.cancelled = true;
    if (!drain || fs_worker || !q.started) return;
    // A client cannot release its buffers until pending callbacks have run.
    // Release the emulated core while waiting for the worker.
    lk.unlock();
    BlockingScope wait;
    lk.lock();
    q.drained.wait(lk, [&] {
        return q.active != client &&
            std::none_of(q.pending.begin(), q.pending.end(), [client](auto& job) {
                return job.client == client;
            });
    });
    lk.unlock();
}

int32_t fs_submit(Cpu* c, AsyncOp op, uint32_t async) {
    const uint32_t client = arg(c, 0), block = arg(c, 1);
    if (!cafe_sync::mapped(client, fs_errors::client_size) ||
        !cafe_sync::mapped(block, fs_errors::block_size) || !cafe_sync::mapped(async, 12)) return FS_FATAL;
    FsJob job{op, client, block, ld32(async), ld32(async + 4), ld32(async + 8), c->core};
    if (bool(job.callback) == bool(job.queue)) return -0x400;
    switch (op) {
        case AsyncOp::Open:
        case AsyncOp::StatPath: {
            std::string name;
            if (!snapshot_string(arg(c, 2), 0x280, name)) return FS_FATAL;
            job.path = normalize(!name.empty() && name[0] == '/' ? name : cwd(client) + "/" + name);
            if (op == AsyncOp::Open) {
                if (!snapshot_string(arg(c, 3), 0x10, job.mode)) return FS_FATAL;
                job.output = arg(c, 4);
                if (!cafe_sync::mapped(job.output, 4)) return FS_FATAL;
            } else {
                job.output = arg(c, 3);
                if (!cafe_sync::mapped(job.output, 0x64)) return FS_FATAL;
            }
            break;
        }
        case AsyncOp::Close: job.handle = arg(c, 2); break;
        case AsyncOp::SetPos:
            job.handle = arg(c, 2);
            job.pos = arg(c, 3);
            break;
        case AsyncOp::GetPos:
        case AsyncOp::Stat:
            job.handle = arg(c, 2);
            job.output = arg(c, 3);
            if (!cafe_sync::mapped(job.output, op == AsyncOp::GetPos ? 4 : 0x64)) return FS_FATAL;
            break;
        case AsyncOp::Read:
        case AsyncOp::ReadAt: {
            job.output = arg(c, 2);
            job.size = arg(c, 3);
            job.count = arg(c, 4);
            const uint64_t bytes = uint64_t(job.size) * job.count;
            if (bytes > UINT32_MAX || (bytes && !cafe_sync::mapped(job.output, uint32_t(bytes))))
                return FS_FATAL;
            if (op == AsyncOp::ReadAt) job.pos = arg(c, 5);
            job.handle = arg(c, op == AsyncOp::ReadAt ? 6 : 5);
            break;
        }
    }
    auto& q = fs_queue();
    std::unique_lock lk(q.lock);
    // An aligned FSCmdBlockBody owns a single embedded FSAsyncResult.
    // Reject overlapping commands without changing the first result.
    if (q.busy(block)) return FS_FATAL;
    if (q.pending.size() >= 1024) return -3;
    if (!q.started) {
        q.started = start_fs_worker();
        if (!q.started) return -0x400;
    }
    q.pending.push_back(std::move(job));
    lk.unlock();
    q.wake.notify_one();
    return FS_OK;
}
}  // namespace

HLE(coreinit, FSGetAsyncResult) {
    const uint32_t message = arg(c, 0);
    const uint32_t result = cafe_sync::mapped(message, 16) ? ld32(message) : 0;
    ret(c, cafe_sync::mapped(result, 0x28) ? result : 0);
}
HLE(coreinit, FSGetFSMessage) {
    const uint32_t block = arg(c, 0);
    ret(c, cafe_sync::mapped(block, fs_errors::block_size)
        ? fs_errors::body(block) + async_message_offset : 0);
}
HLE(coreinit, FSGetClientNum) {
    std::lock_guard lk(g_cwd_mutex);
    ret(c, uint32_t(g_cwd.size()));
}
HLE(coreinit, FSCancelAllCommands) {
    fs_cancel_pending(arg(c, 0), false);
    ret(c, FS_OK);
}
HLE(coreinit, FSGetPosFile) {
    fs_result(c, file_position(arg(c, 2), arg(c, 3)));
}
HLE(coreinit, FSOpenFileAsync) { ret(c, fs_submit(c, AsyncOp::Open, arg(c, 6))); }
HLE(coreinit, FSCloseFileAsync) { ret(c, fs_submit(c, AsyncOp::Close, arg(c, 4))); }
HLE(coreinit, FSGetStatFileAsync) { ret(c, fs_submit(c, AsyncOp::Stat, arg(c, 5))); }
HLE(coreinit, FSGetStatAsync) { ret(c, fs_submit(c, AsyncOp::StatPath, arg(c, 5))); }
HLE(coreinit, FSGetPosFileAsync) { ret(c, fs_submit(c, AsyncOp::GetPos, arg(c, 5))); }
HLE(coreinit, FSSetPosFileAsync) { ret(c, fs_submit(c, AsyncOp::SetPos, arg(c, 5))); }
HLE(coreinit, FSReadFileAsync) {
    const auto sp = c->r[1];
    if (!cafe_sync::mapped(sp, 12)) { ret(c, FS_FATAL); return; }
    ret(c, fs_submit(c, AsyncOp::Read, ld32(sp + 8)));
}
HLE(coreinit, FSReadFileWithPosAsync) {
    // PPC passes arguments 9 and 10 in the caller's stack at r1+8 and r1+12.
    const auto sp = c->r[1];
    if (!cafe_sync::mapped(sp, 16)) { ret(c, FS_FATAL); return; }
    ret(c, fs_submit(c, AsyncOp::ReadAt, ld32(sp + 12)));
}
